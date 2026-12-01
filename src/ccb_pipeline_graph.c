// ccb_pipeline_graph implementation. See ccb_pipeline_graph.h.
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_config.h"
#include "ccb_diag.h"
#include "ccb_graph.h"
#include "ccb_pipeline_graph.h"
#include "ccb_pipeline_internal.h"

// ---------- thin wrappers over the existing step functions ----------

// Run one step, marking the task skipped when the step's cache hit
// bumped the pipe's skip counter, and recording the reason the step
// itself logged (stage 6 (c)). The read happens here, on the
// executor thread, right after the step returns: the step ran
// alone (non-module tasks never overlap), so no concurrent task
// can have overwritten the stash in between.
static ccb_status ccb_run_step(void *ctx, ccb_task *t,
    ccb_status (*fn)(ccb_pipe *)) {
  ccb_pipe *p = ctx;
  int before = p->steps_skipped;
  ccb_status rc = fn(p);
  if (rc == CCB_OK && p->steps_skipped > before) {
    t->skipped = 1;
    t->skip_reason = p->log.last_cache_reason;
  }
  return rc;
}

// deps takes an extra out-param the driver never reads; normalize it.
static ccb_status ccb_step_deps_only(ccb_pipe *p) {
  int ran = 0;
  return ccb_step_deps(p, &ran);
}

// Stage id -> step function, for every stage task whose run is just
// "run this step". ccb_task_step looks the step up by task id, so
// adding a stage means adding one table row and one builder call —
// no new wrapper. Module tasks are not here: they need the module
// name from the task id (ccb_task_module below).
static const struct {
  const char *id;
  ccb_status (*step)(ccb_pipe *);
} ccb_stage_steps[] = {
  { "deps", ccb_step_deps_only },
  { "libraries", ccb_step_libraries },
  { "library", ccb_step_library },
  { "merge-manifest", ccb_step_merge_manifest },
  { "compile-res", ccb_step_compile_res },
  { "link", ccb_step_link },
  { "compile-code", ccb_step_code },
  { "dex", ccb_step_dex },
  { "dexcheck", ccb_step_dexcheck },
  { "native", ccb_step_native },
  { "package", ccb_step_package },
  { "package-aab", ccb_step_package_aab },
  { "align", ccb_step_align },
  { "sign", ccb_step_sign },
  { "verify", ccb_step_verify },
};

static ccb_status ccb_task_merge_manifest(void *ctx, ccb_task *t);

static ccb_status ccb_task_step(void *ctx, ccb_task *t) {
  // merge-manifest is the fan-in join: drain pending module results
  // before the merge step reads the AAR lists.
  if (strcmp(t->id, "merge-manifest") == 0) {
    return ccb_task_merge_manifest(ctx, t);
  }
  for (size_t i = 0; i < sizeof(ccb_stage_steps) /
      sizeof(*ccb_stage_steps); i++) {
    if (strcmp(ccb_stage_steps[i].id, t->id) == 0) {
      return ccb_run_step(ctx, t, ccb_stage_steps[i].step);
    }
  }
  return CCB_ERR_CONFIG;
}

// One module's graph task ("module-<name>"): build exactly that
// module. The task ID names the module, so no extra context is
// needed; the module is looked up in the config, which the graph
// was built from (a missing module cannot happen — the builder
// creates one task per configured module). The step returns its
// task-owned artifact and cache delta; the driver holds them in the
// pending list until the join (merge-manifest) merges them, so the
// task body never touches the shared cache or AAR lists. The
// result goes into the module's reserved pending slot (stage 6):
// the task never appends to the shared list, so two module tasks
// finishing at once cannot race on its grow — and the drain still
// merges in config order. Run/skip comes from the task's own
// report, not from a shared counter delta (stage 6 (c)).
static ccb_status ccb_task_module(void *ctx, ccb_task *t) {
  ccb_pipe *p = ctx;
  const char *name = t->id + strlen("module-");
  ccb_module *m = ccb_pipe_module(p, name);
  if (m == NULL) {
    return CCB_ERR_CONFIG;
  }
  ccb_str key;
  ccb_str_init(&key);
  ccb_str_appendf(&key, "module-%s", m->name);
  ccb_mod_artifact artifact;
  ccb_cache_delta delta;
  memset(&artifact, 0, sizeof(artifact));
  memset(&delta, 0, sizeof(delta));
  ccb_mod_result res;
  memset(&res, 0, sizeof(res));
  ccb_status rc = ccb_build_module_at(p, m, p->modules_dir, NULL,
    key.buf, "module", 1, &artifact, &delta, &res);
  ccb_str_free(&key);
  if (rc == CCB_OK) {
    ccb_mod_pending_set(p, m, &artifact, &delta, 1);
    t->skipped = res.ran ? 0 : 1;
    t->skip_reason = res.skip_reason;
  } else {
    ccb_mod_artifact_free(&artifact);
    ccb_cache_delta_free(&delta);
  }
  return rc;
}

// merge-manifest is the fan-in join: every module task completed
// before it runs, so the driver merges their task-owned deltas and
// artifacts here, in topological order, before the merge step reads
// the AAR lists. A failed module task cancels the join, so its
// pending results never register — the driver drains deltas on the
// failure path instead (ccb_pipeline_build), so a retry still
// resumes completed modules.
static ccb_status ccb_task_merge_manifest(void *ctx, ccb_task *t) {
  ccb_pipe *p = ctx;
  ccb_mod_drain_pending(p, 1);
  return ccb_run_step(ctx, t, ccb_step_merge_manifest);
}

// ---------- builder ----------

typedef struct {
  ccb_graph *g;
  ccb_diag_list *diags;
  const char *prev; // previous task ID in the linear chain
  int failed;
} ccb_graph_builder;

// The two GENERATED inputs every task consumes: the project model
// (stage 0's config) and the resolved toolchain (stage 0 resolves
// the SDK — aapt2, d8/R8, kotlinc, java, zipalign, apksigner,
// cmake/NDK — and every step invokes at least one of those tools,
// so a toolchain change invalidates the whole graph in
// affected-task terms, exactly like a config change).
static void ccb_gb_model_inputs(ccb_task *t) {
  ccb_task_add_input(t, "project-model",
    CCB_TASK_INPUT_GENERATED);
  ccb_task_add_input(t, "toolchain", CCB_TASK_INPUT_GENERATED);
}

// Add a task chained after the previous one, consuming the
// project model. Returns NULL (and marks the builder failed) when
// the task cannot be added.
static ccb_task *ccb_gb_add(ccb_graph_builder *b, const char *id,
    const char *type, ccb_task_cache cache, ccb_task_run_fn run) {
  ccb_task *t = ccb_graph_add_task(b->g, id, type, cache, run,
    b->diags);
  if (t == NULL) {
    b->failed = 1;
    return NULL;
  }
  ccb_gb_model_inputs(t);
  if (b->prev != NULL) {
    ccb_task_add_dep(t, b->prev);
  }
  b->prev = t->id;
  return t;
}

// Declare a named input once. Config lists may repeat a name (the
// same AAR twice, a java_extra dir equal to the java dir); the graph
// engine rejects duplicate declarations, so the builder declares
// each input once.
static void ccb_gb_input_once(ccb_task *t, const char *name,
    ccb_task_input_kind kind) {
  if (t == NULL || name == NULL) {
    return;
  }
  for (size_t i = 0; i < t->inputs_count; i++) {
    if (strcmp(t->inputs[i].name, name) == 0) {
      return;
    }
  }
  ccb_task_add_input(t, name, kind);
}

static void ccb_gb_source(ccb_task *t, const char *path) {
  ccb_gb_input_once(t, path, CCB_TASK_INPUT_SOURCE);
}

static void ccb_gb_gen(ccb_task *t, const char *name) {
  if (t != NULL) {
    ccb_task_add_input(t, name, CCB_TASK_INPUT_GENERATED);
  }
}

// Declare an environment variable by name. The value is never
// recorded; only the name enters the graph, so password variables
// stay secret while still invalidating the task when they change.
static void ccb_gb_env(ccb_task *t, const char *name) {
  ccb_gb_input_once(t, name, CCB_TASK_INPUT_ENV);
}

static void ccb_gb_out(ccb_task *t, const char *name) {
  if (t != NULL) {
    ccb_task_add_output(t, name);
  }
}

// Add a dependency edge unless the task already has it (the chain
// dep from ccb_gb_add may already name this task).
static void ccb_gb_dep_once(ccb_task *t, const char *dep_id) {
  if (t == NULL) {
    return;
  }
  for (size_t i = 0; i < t->deps_count; i++) {
    if (strcmp(t->deps[i], dep_id) == 0) {
      return;
    }
  }
  ccb_task_add_dep(t, dep_id);
}

// The per-module output name for module <name>.
static void ccb_gb_module_out(ccb_str *s, const char *name) {
  ccb_str_appendf(s, "module-aar-%s", name);
}

// Declare every module AAR as a GENERATED input of t.
static void ccb_gb_module_aars(ccb_task *t, const ccb_config *cfg) {
  if (t == NULL) {
    return;
  }
  for (size_t i = 0; i < cfg->modules_count; i++) {
    ccb_str out;
    ccb_str_init(&out);
    ccb_gb_module_out(&out, cfg->modules[i].name);
    ccb_task_add_input(t, out.buf, CCB_TASK_INPUT_GENERATED);
    ccb_str_free(&out);
  }
}

// Depend on every module task (the join: merge-manifest consumes
// every module AAR, so it must depend on every producer, not just
// the last one the chain names — independent modules are not
// transitive dependencies of each other). Downstream tasks ride
// the chain through merge-manifest, so only it needs the fan-in.
// Module task IDs are "module-<name>"; the graph itself is the
// source of truth for which exist.
static void ccb_gb_dep_modules(ccb_graph_builder *b, ccb_task *t) {
  if (t == NULL) {
    return;
  }
  for (size_t i = 0; i < b->g->count; i++) {
    ccb_task *m = b->g->tasks[i];
    if (strncmp(m->id, "module-", 7) == 0) {
      ccb_gb_dep_once(t, m->id);
    }
  }
}

static ccb_task *ccb_gb_deps(ccb_graph_builder *b,
    const ccb_resolved *resolved) {
  ccb_task *t = ccb_gb_add(b, "deps", "aar",
    CCB_TASK_CACHE_FINGERPRINT, ccb_task_step);
  for (size_t i = 0; i < resolved->aars_count; i++) {
    ccb_gb_source(t, resolved->aars[i]);
  }
  ccb_gb_out(t, "aar-extracted");
  return t;
}

// One module task ("module-<name>", output "module-aar-<name>").
// Modules are siblings, not a chain: each depends on deps +
// libraries (its classpath needs the declared and library AAR
// classes) and on its own upstream modules, so independent modules
// fan out and a module rebuilds only when its own inputs or an
// upstream module changes. The chain continues from the last module
// task (or "libraries" when there are none), so downstream tasks
// still follow in plan order; merge-manifest additionally depends
// on every module task (ccb_gb_dep_modules), the fan-in join.
static ccb_task *ccb_gb_module(ccb_graph_builder *b,
    ccb_module *m) {
  ccb_str id;
  ccb_str_init(&id);
  ccb_str_appendf(&id, "module-%s", m->name);
  ccb_task *t = ccb_graph_add_task(b->g, id.buf, "module",
    CCB_TASK_CACHE_FINGERPRINT, ccb_task_module, b->diags);
  ccb_str_free(&id);
  if (t == NULL) {
    b->failed = 1;
    return NULL;
  }
  ccb_gb_model_inputs(t);
  ccb_task_add_dep(t, "deps");
  ccb_task_add_dep(t, "libraries");
  for (size_t j = 0; j < m->depends_count; j++) {
    ccb_str dep;
    ccb_str_init(&dep);
    ccb_str_appendf(&dep, "module-%s", m->depends[j]);
    ccb_task_add_dep(t, dep.buf);
    ccb_str_free(&dep);
  }
  ccb_gb_source(t, m->dir);
  ccb_str out;
  ccb_str_init(&out);
  ccb_gb_module_out(&out, m->name);
  ccb_gb_out(t, out.buf);
  ccb_str_free(&out);
  b->prev = t->id;
  return t;
}

static void ccb_gb_app(ccb_graph_builder *b, const ccb_config *cfg,
    const ccb_resolved *resolved, int aab) {
  ccb_gb_deps(b, resolved);
  ccb_task *t = ccb_gb_add(b, "libraries", "library",
    CCB_TASK_CACHE_FINGERPRINT, ccb_task_step);
  for (size_t i = 0; i < cfg->libraries_count; i++) {
    ccb_gb_source(t, cfg->libraries[i].dir);
  }
  ccb_gb_out(t, "library-aars");
  for (size_t i = 0; i < cfg->modules_count; i++) {
    if (ccb_gb_module(b, &cfg->modules[i]) == NULL) {
      return;
    }
  }
  t = ccb_gb_add(b, "merge-manifest", "manifest",
    CCB_TASK_CACHE_FINGERPRINT, ccb_task_step);
  ccb_gb_source(t, cfg->manifest);
  ccb_gb_gen(t, "aar-extracted");
  ccb_gb_gen(t, "library-aars");
  ccb_gb_module_aars(t, cfg);
  ccb_gb_dep_modules(b, t);
  ccb_gb_out(t, "merged-manifest");
  t = ccb_gb_add(b, "compile-res", "aapt2",
    CCB_TASK_CACHE_FINGERPRINT, ccb_task_step);
  ccb_gb_source(t, cfg->res);
  ccb_gb_gen(t, "aar-extracted");
  ccb_gb_gen(t, "library-aars");
  ccb_gb_module_aars(t, cfg);
  ccb_gb_out(t, "compiled-res");
  t = ccb_gb_add(b, "link", "aapt2",
    CCB_TASK_CACHE_FINGERPRINT, ccb_task_step);
  ccb_gb_gen(t, "compiled-res");
  ccb_gb_gen(t, "merged-manifest");
  ccb_gb_out(t, "linked-apk");
  ccb_gb_out(t, "r-java");
  t = ccb_gb_add(b, "compile-code", "kotlin",
    CCB_TASK_CACHE_FINGERPRINT, ccb_task_step);
  ccb_gb_gen(t, "r-java");
  ccb_gb_source(t, cfg->kotlin_dir);
  ccb_gb_source(t, cfg->java_dir);
  for (size_t i = 0; i < cfg->java_extra_dirs_count; i++) {
    ccb_gb_source(t, cfg->java_extra_dirs[i]);
  }
  // Classpath jars and compiler plugin jars are read by kotlinc
  // (fingerprint and -classpath/-Xplugin): a changed jar must
  // re-run compilation, so they are declared inputs, not just
  // project-model values.
  for (size_t i = 0; i < resolved->jars_count; i++) {
    ccb_gb_source(t, resolved->jars[i]);
  }
  for (size_t i = 0; i < resolved->plugin_jars_count; i++) {
    ccb_gb_source(t, resolved->plugin_jars[i]);
  }
  ccb_gb_gen(t, "aar-extracted");
  ccb_gb_module_aars(t, cfg);
  ccb_gb_out(t, "classes");
  t = ccb_gb_add(b, "dex", "dex",
    CCB_TASK_CACHE_FINGERPRINT, ccb_task_step);
  ccb_gb_gen(t, "classes");
  ccb_gb_gen(t, "aar-extracted");
  ccb_gb_module_aars(t, cfg);
  // Dex reads the same classpath jars, and the ProGuard rules file
  // when release minification is on (the rules text is fingerprinted
  // and passed to R8).
  for (size_t i = 0; i < resolved->jars_count; i++) {
    ccb_gb_source(t, resolved->jars[i]);
  }
  if (cfg->minify && cfg->proguard_rules != NULL) {
    ccb_gb_source(t, cfg->proguard_rules);
  }
  ccb_gb_out(t, "dex");
  t = ccb_gb_add(b, "dexcheck", "dexcheck",
    CCB_TASK_CACHE_ALWAYS_RUN, ccb_task_step);
  ccb_gb_gen(t, "dex");
  t = ccb_gb_add(b, "native", "native",
    CCB_TASK_CACHE_FINGERPRINT, ccb_task_step);
  // The step returns at once without reading anything when there
  // is no [ndk] section, and reads CMakeLists.txt only for a
  // [cmake] build: declare each file only when the step reads it.
  if (cfg->has_ndk) {
    for (size_t i = 0; i < cfg->ndk_sources_count; i++) {
      ccb_gb_source(t, cfg->ndk_sources[i]);
    }
  }
  if (cfg->has_cmake) {
    ccb_gb_source(t, cfg->cmake_lists);
  }
  ccb_gb_out(t, "native-libs");
  if (aab) {
    t = ccb_gb_add(b, "package-aab", "package",
      CCB_TASK_CACHE_FINGERPRINT, ccb_task_step);
  } else {
    t = ccb_gb_add(b, "package", "package",
      CCB_TASK_CACHE_FINGERPRINT, ccb_task_step);
  }
  ccb_gb_gen(t, "linked-apk");
  ccb_gb_gen(t, "dex");
  ccb_gb_gen(t, "native-libs");
  ccb_gb_source(t, cfg->assets);
  ccb_gb_out(t, "unsigned-artifact");
  if (!aab) {
    t = ccb_gb_add(b, "align", "zipalign",
      CCB_TASK_CACHE_FINGERPRINT, ccb_task_step);
    ccb_gb_gen(t, "unsigned-artifact");
    ccb_gb_out(t, "aligned-artifact");
  }
  t = ccb_gb_add(b, "sign", "apksigner",
    CCB_TASK_CACHE_FINGERPRINT, ccb_task_step);
  ccb_gb_gen(t, aab ? "unsigned-artifact" : "aligned-artifact");
  // Signing reads the keystore file (its hash is fingerprinted)
  // and, for release builds, the two password variables by name.
  // The default debug keystore (~/.android/debug.keystore) is
  // generated by the step when absent, so it stays undeclared: it
  // is an output of the step as much as an input.
  if (cfg->variant != NULL && strcmp(cfg->variant, "release") == 0 &&
      cfg->has_release_signing) {
    ccb_gb_source(t, cfg->release_store);
    ccb_gb_env(t, cfg->release_store_pw_env);
    ccb_gb_env(t, cfg->release_key_pw_env);
  } else {
    ccb_gb_source(t, cfg->debug_store);
  }
  ccb_gb_out(t, "signed-artifact");
  t = ccb_gb_add(b, "verify", "verify",
    CCB_TASK_CACHE_FINGERPRINT, ccb_task_step);
  ccb_gb_gen(t, "signed-artifact");
}

static void ccb_gb_library(ccb_graph_builder *b,
    const ccb_resolved *resolved) {
  ccb_gb_deps(b, resolved);
  ccb_task *t = ccb_gb_add(b, "library", "library",
    CCB_TASK_CACHE_FINGERPRINT, ccb_task_step);
  ccb_gb_gen(t, "aar-extracted");
  ccb_gb_out(t, "library-aar");
}

ccb_graph *ccb_pipeline_graph_build_resolved(const ccb_config *cfg,
    const ccb_resolved *resolved, int aab, ccb_diag_list *diags) {
  ccb_graph *g = ccb_graph_create();
  ccb_graph_builder b;
  memset(&b, 0, sizeof(b));
  b.g = g;
  b.diags = diags;
  ccb_task *config = ccb_graph_add_task(g, "config", "config",
    CCB_TASK_CACHE_FINGERPRINT, NULL, diags);
  if (config == NULL) {
    ccb_graph_free(g);
    return NULL;
  }
  // The config task stands for stage 0, which reads the config
  // file itself (at its real discovered path, not the literal
  // "ccb.toml") and the manifest (stage 0 verifies the manifest
  // package matches project.package). Its outputs are the project
  // model every task consumes and the resolved toolchain every
  // task invokes.
  ccb_task_add_input(config,
    cfg->config_path != NULL ? cfg->config_path : "ccb.toml",
    CCB_TASK_INPUT_SOURCE);
  if (cfg->manifest != NULL) {
    ccb_task_add_input(config, cfg->manifest,
      CCB_TASK_INPUT_SOURCE);
  }
  ccb_task_add_output(config, "project-model");
  ccb_task_add_output(config, "toolchain");
  b.prev = "config";
  if (cfg->is_library) {
    ccb_gb_library(&b, resolved);
  } else {
    ccb_gb_app(&b, cfg, resolved, aab);
  }
  if (b.failed) {
    ccb_graph_free(g);
    return NULL;
  }
  if (ccb_graph_validate(g, diags) != CCB_OK) {
    ccb_graph_free(g);
    return NULL;
  }
  return g;
}

ccb_graph *ccb_pipeline_graph_build(const ccb_config *cfg, int aab,
    ccb_diag_list *diags) {
  // No resolution ran: declare the config's own lists. Task inputs
  // are copied into the graph, so the resolved struct is freed
  // here.
  ccb_resolved resolved;
  ccb_resolved_from_config(&resolved, cfg);
  ccb_graph *g = ccb_pipeline_graph_build_resolved(cfg, &resolved,
    aab, diags);
  ccb_resolved_free(&resolved);
  return g;
}

void ccb_pipeline_graph_config_done(ccb_graph *g, long duration_ms) {
  ccb_task *t = ccb_graph_find(g, "config");
  if (t == NULL) {
    return;
  }
  t->state = CCB_TASK_DONE;
  t->duration_ms = duration_ms;
}
