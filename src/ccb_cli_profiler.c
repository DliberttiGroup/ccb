// ccb_cli_profiler: `ccb explain`, `ccb cache explain`, `ccb bench`.
// Phase E: build profiler + explainer. All three commands are thin
// over the profiler module, the task graph, and the cache manifest;
// none runs a build, none touches the network.
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_hash.h"
#include "ccb_json.h"
#include "ccb_net.h"
#include "ccb_maven.h"
#include "ccb_diag.h"
#include "ccb_log.h"
#include "ccb_proc.h"
#include "ccb_config.h"
#include "ccb_daemon.h"
#include "ccb_sdk.h"
#include "ccb_pipeline.h"
#include "ccb_graph.h"
#include "ccb_pipeline_graph.h"
#include "ccb_cache.h"
#include "ccb_profiler.h"
#include "ccb_zip.h"
#include "ccb_cli.h"
#include <unistd.h>
#include <sys/stat.h>
#include "ccb_cli_internal.h"

// ---------- shared helpers ----------

static ccb_config *load_cfg(ccb_args *a, ccb_diag_list *diags) {
  ccb_config *cfg = ccb_load_config_or_die(a, diags);
  if (cfg == NULL) {
    ccb_print_diags(a, diags);
  }
  return cfg;
}

static ccb_graph *build_graph(ccb_args *a, const ccb_config *cfg,
    int aab, ccb_diag_list *diags) {
  ccb_graph *g = ccb_pipeline_graph_build(cfg, aab, diags);
  if (g == NULL) {
    ccb_print_diags(a, diags);
  }
  return g;
}

// One JSON array of strings: ["a","b"].
static void json_str_list(ccb_str *out, char **items, size_t count) {
  ccb_str_append(out, "[");
  for (size_t i = 0; i < count; i++) {
    if (i > 0) {
      ccb_str_append(out, ",");
    }
    ccb_json_escape(out, items[i]);
  }
  ccb_str_append(out, "]");
}

static void short_fp(const char *fp, char *buf, size_t n) {
  snprintf(buf, n, "%.12s", fp);
}

// Why a task has no single cache step, or NULL when it has one.
static const char *no_key_reason(const char *task_id) {
  static const struct {
    const char *id;
    const char *reason;
  } table[] = {
    { "config", "stage 0 runs on every build" },
    { "dexcheck", "always runs by design" },
    { "libraries", "one fingerprint per library (library-<name>)" },
    { "native", "one fingerprint per ABI (native-<abi>)" },
  };
  for (size_t i = 0; i < sizeof(table) / sizeof(*table); i++) {
    if (strcmp(task_id, table[i].id) == 0) {
      return table[i].reason;
    }
  }
  return NULL;
}

// ---------- `ccb explain <task>` ----------

static int explain_task(ccb_args *a, const char *task_id) {
  ccb_diag_list diags;
  ccb_diag_list_init(&diags);
  ccb_config *cfg = load_cfg(a, &diags);
  if (cfg == NULL) {
    ccb_diag_list_free(&diags);
    return 2;
  }
  char *lb_path = ccb_path_join(cfg->build_dir, "ccb-last-build.json");
  ccb_last_build *last = NULL;
  if (ccb_last_build_load(lb_path, &last) != CCB_OK) {
    fprintf(stderr,
      "error: no build recorded yet (run `ccb build` first)\n");
    free(lb_path);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 1;
  }
  free(lb_path);
  // Match the last build's variant unless --aab was passed: the
  // task ids differ (package vs package-aab).
  ccb_graph *g = build_graph(a, cfg, a->aab || last->aab, &diags);
  if (g == NULL) {
    ccb_last_build_free(last);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 2;
  }
  ccb_task *task = ccb_graph_find(g, task_id);
  if (task == NULL) {
    fprintf(stderr,
      "error: unknown task '%s' (run `ccb graph` for the task list)\n",
      task_id);
    ccb_graph_free(g);
    ccb_last_build_free(last);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 2;
  }
  const ccb_last_task *rec = ccb_last_build_find(last, task_id);
  if (rec == NULL) {
    fprintf(stderr,
      "error: task '%s' is not in the last build record "
      "(the graph changed since that build)\n", task_id);
    ccb_graph_free(g);
    ccb_last_build_free(last);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 1;
  }
  char *cpath = ccb_path_join(cfg->build_dir, "ccb-cache.json");
  ccb_cache *cache = NULL;
  ccb_cache_load(cpath, &cache);
  free(cpath);
  char key_buf[64];
  const char *key = ccb_profiler_step_key(task_id, last->aab, key_buf,
    sizeof(key_buf));
  const char *fp =
    key == NULL ? NULL : ccb_cache_step_fp(cache, key);
  size_t n_changed = 0;
  char **changed = ccb_explain_changed_inputs(task,
    cfg->project_root, (const char **)last->changed_files,
    last->n_changed, &n_changed);
  if (a->json) {
    ccb_str s;
    ccb_str_init(&s);
    ccb_str_append_c(&s, '{');
    int first = 1;
    ccb_json_field_str(&s, &first, "event", "explain");
    ccb_json_field_str(&s, &first, "task", task_id);
    ccb_json_field_str(&s, &first, "state", rec->state);
    ccb_json_field_int(&s, &first, "duration_ms", rec->duration_ms);
    ccb_json_field_bool(&s, &first, "skipped", rec->skipped);
    ccb_json_field_str(&s, &first, "skip_reason", rec->skip_reason);
    ccb_json_comma(&s, &first);
    ccb_str_append(&s, "\"changed_inputs\":");
    json_str_list(&s, changed, n_changed);
    ccb_json_field_str(&s, &first, "step", key);
    if (fp != NULL) {
      char shortb[16];
      short_fp(fp, shortb, sizeof(shortb));
      ccb_json_field_str(&s, &first, "step_fingerprint", shortb);
    } else {
      ccb_json_field_str(&s, &first, "step_fingerprint", NULL);
    }
    ccb_str_append(&s, "}\n");
    fputs(s.buf, stdout);
    ccb_str_free(&s);
  } else {
    if (strcmp(rec->state, "done") == 0 && rec->skipped) {
      printf("%s: skipped on the last build", task_id);
      if (rec->skip_reason != NULL) {
        printf(" (%s)", rec->skip_reason);
      }
      printf("\n");
    } else if (strcmp(rec->state, "done") == 0) {
      printf("%s: ran on the last build (%ld ms)\n", task_id,
        rec->duration_ms);
    } else if (strcmp(rec->state, "failed") == 0) {
      printf("%s: failed on the last build", task_id);
      if (rec->duration_ms >= 0) {
        printf(" after %ld ms", rec->duration_ms);
      }
      printf(" (see the build diagnostics)\n");
    } else if (strcmp(rec->state, "cancelled") == 0) {
      printf("%s: cancelled on the last build "
        "(an earlier task failed)\n", task_id);
    } else {
      printf("%s: %s on the last build\n", task_id, rec->state);
    }
    if (n_changed > 0) {
      printf("  changed inputs (fingerprint mismatch):\n");
      for (size_t i = 0; i < n_changed; i++) {
        printf("    %s\n", changed[i]);
      }
    } else if (strcmp(rec->state, "done") == 0 && !rec->skipped) {
      // The task ran but none of its own inputs changed: the cause
      // is upstream, missing outputs, or the toolchain — the record
      // cannot tell which, so it says so instead of guessing.
      if (last->n_changed == 0) {
        printf("  no input changes were recorded for this build: "
          "likely a first build, missing outputs, or a toolchain "
          "change\n");
      } else {
        printf("  no changed inputs of its own: it ran because an "
          "upstream output changed, its outputs were missing or "
          "invalid, or the toolchain changed\n");
      }
    }
    const char *reason = no_key_reason(task_id);
    if (reason != NULL) {
      printf("  cache: no single fingerprint (%s)\n", reason);
    } else if (fp == NULL) {
      printf("  cache: no fingerprint recorded for step '%s' "
        "(never built)\n", key);
    } else {
      char shortb[16];
      short_fp(fp, shortb, sizeof(shortb));
      printf("  cache: step '%s' fingerprint %s...\n", key, shortb);
    }
  }
  ccb_free_str_array(changed, n_changed);
  ccb_cache_free(cache);
  ccb_graph_free(g);
  ccb_last_build_free(last);
  ccb_config_free(cfg);
  ccb_diag_list_free(&diags);
  return 0;
}

// ---------- `ccb explain --why FILE` ----------

static int explain_why(ccb_args *a, const char *file) {
  ccb_diag_list diags;
  ccb_diag_list_init(&diags);
  ccb_config *cfg = load_cfg(a, &diags);
  if (cfg == NULL) {
    ccb_diag_list_free(&diags);
    return 2;
  }
  ccb_graph *g = build_graph(a, cfg, a->aab, &diags);
  if (g == NULL) {
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 2;
  }
  // Resolve a relative path against the project root, mirroring
  // `ccb graph --affected`.
  const char *changed = file;
  char *resolved = NULL;
  if (!ccb_graph_has_input(g, changed) && changed[0] != '/' &&
      cfg->project_root != NULL) {
    resolved = ccb_path_join(cfg->project_root, changed);
    changed = resolved;
  }
  size_t n_inputs = 0;
  char **inputs = ccb_profiler_inputs_for_file(g, changed, &n_inputs);
  char **ids = NULL;
  size_t nids = 0;
  ccb_status rc = CCB_OK;
  if (n_inputs > 0) {
    rc = ccb_graph_affected(g, (const char **)inputs, n_inputs,
      &ids, &nids);
  }
  if (rc != CCB_OK) {
    ccb_print_diags(a, &diags);
    ccb_free_str_array(inputs, n_inputs);
    free(resolved);
    ccb_graph_free(g);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 2;
  }
  if (a->json) {
    ccb_str s;
    ccb_str_init(&s);
    ccb_str_append_c(&s, '{');
    int first = 1;
    ccb_json_field_str(&s, &first, "event", "explain_why");
    ccb_json_field_str(&s, &first, "file", file);
    ccb_json_comma(&s, &first);
    ccb_str_append(&s, "\"tasks\":");
    json_str_list(&s, ids, nids);
    ccb_str_append(&s, "}\n");
    fputs(s.buf, stdout);
    ccb_str_free(&s);
  } else if (nids == 0) {
    printf("no tasks feed on %s\n", file);
  } else {
    printf("tasks fed by %s:\n", file);
    for (size_t i = 0; i < nids; i++) {
      printf("  %s\n", ids[i]);
    }
  }
  ccb_free_str_array(ids, nids);
  ccb_free_str_array(inputs, n_inputs);
  free(resolved);
  ccb_graph_free(g);
  ccb_config_free(cfg);
  ccb_diag_list_free(&diags);
  return 0;
}

int ccb_cmd_explain(ccb_args *a) {
  if (a->positional2 != NULL) {
    fprintf(stderr, "error: explain takes one task (or --why FILE)\n");
    return 2;
  }
  if (a->explain_why != NULL && a->positional != NULL) {
    fprintf(stderr,
      "error: explain takes either a task or --why FILE, not both\n");
    return 2;
  }
  if (a->explain_why != NULL) {
    return explain_why(a, a->explain_why);
  }
  if (a->positional == NULL) {
    fprintf(stderr, "error: explain needs a task (or --why FILE)\n");
    return 2;
  }
  return explain_task(a, a->positional);
}

// ---------- `ccb cache explain <task>` ----------

// Live diff of a task's file inputs against the manifest: which
// recorded inputs changed, vanished, or appeared since the last
// build. Generated inputs are notes, not diffs (another task
// produces them); environment inputs are never recorded.
typedef struct {
  char **changed;
  size_t n_changed;
  size_t cap_changed;
  char **added;
  size_t n_added;
  size_t cap_added;
  char **missing;
  size_t n_missing;
  size_t cap_missing;
  char **generated;
  size_t n_generated;
  size_t cap_generated;
  char **env;
  size_t n_env;
  size_t cap_env;
} input_diff;

static void diff_push(char ***list, size_t *n, size_t *cap,
    const char *s) {
  if (*n == *cap) {
    size_t ncap = *cap == 0 ? 8 : *cap * 2;
    *list = ccb_xrealloc(*list, ncap * sizeof(**list));
    *cap = ncap;
  }
  (*list)[(*n)++] = ccb_xstrdup(s);
}

static void diff_free(input_diff *d) {
  ccb_free_str_array(d->changed, d->n_changed);
  ccb_free_str_array(d->added, d->n_added);
  ccb_free_str_array(d->missing, d->n_missing);
  ccb_free_str_array(d->generated, d->n_generated);
  ccb_free_str_array(d->env, d->n_env);
  memset(d, 0, sizeof(*d));
}

// Cache key for a path: project-root-relative when under the root.
static char *diff_rel_key(const char *root, const char *path) {
  size_t rl = strlen(root);
  if (strncmp(path, root, rl) == 0 && path[rl] == '/') {
    return ccb_xstrdup(path + rl + 1);
  }
  return ccb_xstrdup(path);
}

static void diff_file(input_diff *d, const ccb_cache *cache,
    const char *root, const char *path) {
  char *key = diff_rel_key(root, path);
  const char *old = ccb_cache_file_hash(cache, key);
  char *now = ccb_cache_hash_file(path);
  if (now == NULL) {
    // A file that vanished since the last build. Never recorded
    // and absent now is not a change, so it stays silent.
    if (old != NULL) {
      diff_push(&d->missing, &d->n_missing, &d->cap_missing, key);
    }
  } else if (old == NULL) {
    diff_push(&d->added, &d->n_added, &d->cap_added, key);
  } else if (strcmp(old, now) != 0) {
    diff_push(&d->changed, &d->n_changed, &d->cap_changed, key);
  }
  free(now);
  free(key);
}

static void diff_dir(input_diff *d, const ccb_cache *cache,
    const char *root, const char *dir) {
  char **files = NULL;
  size_t nfiles = 0;
  if (ccb_collect_files(dir, NULL, &files, &nfiles) != CCB_OK) {
    return;
  }
  for (size_t i = 0; i < nfiles; i++) {
    diff_file(d, cache, root, files[i]);
  }
  ccb_free_str_array(files, nfiles);
  // Recorded files under this dir that no longer exist.
  char *dkey = diff_rel_key(root, dir);
  size_t dlen = strlen(dkey);
  for (size_t i = 0; i < cache->files.count; i++) {
    const char *k = cache->files.keys[i];
    if (strncmp(k, dkey, dlen) != 0 || k[dlen] != '/') {
      continue;
    }
    char *abs = ccb_path_join(root, k);
    if (!ccb_path_exists(abs)) {
      diff_push(&d->missing, &d->n_missing, &d->cap_missing, k);
    }
    free(abs);
  }
  free(dkey);
}

static const char *find_producer(ccb_graph *g, const char *output) {
  for (size_t i = 0; i < g->count; i++) {
    ccb_task *t = g->tasks[i];
    for (size_t j = 0; j < t->outputs_count; j++) {
      if (strcmp(t->outputs[j], output) == 0) {
        return t->id;
      }
    }
  }
  return NULL;
}

static void diff_task_inputs(input_diff *d, ccb_graph *g,
    ccb_task *t, const ccb_cache *cache, const char *root) {
  for (size_t i = 0; i < t->inputs_count; i++) {
    ccb_task_input *in = &t->inputs[i];
    if (in->kind == CCB_TASK_INPUT_SOURCE) {
      if (ccb_path_is_dir(in->name)) {
        diff_dir(d, cache, root, in->name);
      } else {
        diff_file(d, cache, root, in->name);
      }
      continue;
    }
    if (in->kind == CCB_TASK_INPUT_GENERATED) {
      // "project-model" and "toolchain" ride on every task; they
      // are not the step's own inputs, so they stay out of the
      // report.
      if (strcmp(in->name, "project-model") == 0 ||
          strcmp(in->name, "toolchain") == 0) {
        continue;
      }
      const char *prod = find_producer(g, in->name);
      ccb_str note;
      ccb_str_init(&note);
      ccb_str_append(&note, in->name);
      if (prod != NULL) {
        ccb_str_append(&note, " (from ");
        ccb_str_append(&note, prod);
        ccb_str_append(&note, ")");
      }
      diff_push(&d->generated, &d->n_generated, &d->cap_generated,
        note.buf);
      ccb_str_free(&note);
      continue;
    }
    diff_push(&d->env, &d->n_env, &d->cap_env, in->name);
  }
}

// Cache step keys for a task: one key, or one per item for the
// fan-out tasks (libraries: "library-<name>", native:
// "native-<abi>"). Empty for config/dexcheck (no key at all).
static char **collect_step_keys(const ccb_task *task,
    const ccb_config *cfg, int aab, size_t *out_count) {
  char **keys = NULL;
  size_t nkeys = 0;
  size_t cap = 0;
  char key_buf[64];
  const char *key = ccb_profiler_step_key(task->id, aab, key_buf,
    sizeof(key_buf));
  if (key != NULL) {
    keys = ccb_xmalloc(sizeof(*keys));
    keys[0] = ccb_xstrdup(key);
    nkeys = 1;
  } else if (strcmp(task->id, "libraries") == 0) {
    for (size_t i = 0; i < cfg->libraries_count; i++) {
      if (cfg->libraries[i].is_file) {
        continue;
      }
      if (nkeys == cap) {
        size_t ncap = cap == 0 ? 4 : cap * 2;
        keys = ccb_xrealloc(keys, ncap * sizeof(*keys));
        cap = ncap;
      }
      ccb_str s;
      ccb_str_init(&s);
      ccb_str_append(&s, "library-");
      ccb_str_append(&s, cfg->libraries[i].name);
      keys[nkeys++] = ccb_str_steal(&s);
    }
  } else if (strcmp(task->id, "native") == 0) {
    for (size_t i = 0; i < cfg->ndk_abis_count; i++) {
      if (nkeys == cap) {
        size_t ncap = cap == 0 ? 4 : cap * 2;
        keys = ccb_xrealloc(keys, ncap * sizeof(*keys));
        cap = ncap;
      }
      ccb_str s;
      ccb_str_init(&s);
      ccb_str_append(&s, "native-");
      ccb_str_append(&s, cfg->ndk_abis[i]);
      keys[nkeys++] = ccb_str_steal(&s);
    }
  }
  *out_count = nkeys;
  return keys;
}

typedef enum {
  TOOL_MATCH,
  TOOL_CHANGED,
  TOOL_UNKNOWN
} tool_state;

// Current toolchain identity vs the manifest's recorded one.
// Unknown when the toolchain cannot be resolved or nothing was
// ever recorded — the verdict then rests on fingerprints and
// inputs alone, and says so.
static tool_state check_tool(const ccb_config *cfg,
    const ccb_cache *cache) {
  ccb_diag_list diags;
  ccb_diag_list_init(&diags);
  ccb_sdk *sdk = NULL;
  if (ccb_sdk_resolve(cfg, &sdk, &diags, NULL) != CCB_OK) {
    ccb_diag_list_free(&diags);
    return TOOL_UNKNOWN;
  }
  char *cur = ccb_sdk_toolchain_identity(sdk, cfg);
  tool_state st = TOOL_UNKNOWN;
  if (cache->tool_fingerprint != NULL && cur != NULL) {
    st = strcmp(cache->tool_fingerprint, cur) == 0 ? TOOL_MATCH
      : TOOL_CHANGED;
  }
  free(cur);
  ccb_sdk_free(sdk);
  ccb_diag_list_free(&diags);
  return st;
}

static const char *tool_name(tool_state st) {
  if (st == TOOL_MATCH) {
    return "match";
  }
  if (st == TOOL_CHANGED) {
    return "changed";
  }
  return "unknown";
}

static int cache_explain(ccb_args *a, const char *task_id) {
  ccb_diag_list diags;
  ccb_diag_list_init(&diags);
  ccb_config *cfg = load_cfg(a, &diags);
  if (cfg == NULL) {
    ccb_diag_list_free(&diags);
    return 2;
  }
  char *cpath = ccb_path_join(cfg->build_dir, "ccb-cache.json");
  ccb_cache *cache = NULL;
  ccb_cache_load(cpath, &cache);
  free(cpath);
  // Match the last build's variant unless --aab was passed: the
  // manifest carries -aab keys exactly when the last build was one.
  int aab = a->aab ||
    ccb_cache_step_fp(cache, "link-aab") != NULL ||
    ccb_cache_step_fp(cache, "package-aab") != NULL;
  ccb_graph *g = build_graph(a, cfg, aab, &diags);
  if (g == NULL) {
    ccb_cache_free(cache);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 2;
  }
  ccb_task *task = ccb_graph_find(g, task_id);
  if (task == NULL) {
    fprintf(stderr,
      "error: unknown task '%s' (run `ccb graph` for the task list)\n",
      task_id);
    ccb_graph_free(g);
    ccb_cache_free(cache);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 2;
  }
  const char *reason = no_key_reason(task_id);
  if (strcmp(task_id, "config") == 0 ||
      strcmp(task_id, "dexcheck") == 0) {
    // Always-run tasks have no cache verdict to give.
    if (a->json) {
      ccb_str s;
      ccb_str_init(&s);
      ccb_str_append_c(&s, '{');
      int first = 1;
      ccb_json_field_str(&s, &first, "event", "cache_explain");
      ccb_json_field_str(&s, &first, "task", task_id);
      ccb_json_field_bool(&s, &first, "cached", 0);
      ccb_json_field_bool(&s, &first, "always_runs", 1);
      ccb_json_field_str(&s, &first, "reason", reason);
      ccb_str_append(&s, "}\n");
      fputs(s.buf, stdout);
      ccb_str_free(&s);
    } else {
      printf("%s: always runs (%s)\n", task_id, reason);
    }
    ccb_graph_free(g);
    ccb_cache_free(cache);
    ccb_config_free(cfg);
    ccb_diag_list_free(&diags);
    return 0;
  }
  size_t nkeys = 0;
  char **keys = collect_step_keys(task, cfg, aab, &nkeys);
  input_diff d;
  memset(&d, 0, sizeof(d));
  diff_task_inputs(&d, g, task, cache, cfg->project_root);
  tool_state tool = check_tool(cfg, cache);
  // Verdict: cached only when every fingerprint is recorded, no
  // input changed/vanished/appeared, and the toolchain matches
  // (or could not be compared — the output says so).
  char **reasons = NULL;
  size_t nreasons = 0;
  size_t cap_reasons = 0;
  int cached = 1;
  if (nkeys == 0) {
    // No path libraries, or no NDK configured: the task is a no-op
    // with nothing to cache.
    cached = 0;
    ccb_str r;
    ccb_str_init(&r);
    ccb_str_append(&r, "nothing to cache (");
    ccb_str_append(&r, reason);
    ccb_str_append(&r, ")");
    diff_push(&reasons, &nreasons, &cap_reasons, r.buf);
    ccb_str_free(&r);
  }
  for (size_t i = 0; i < nkeys; i++) {
    if (ccb_cache_step_fp(cache, keys[i]) != NULL) {
      continue;
    }
    cached = 0;
    ccb_str r;
    ccb_str_init(&r);
    ccb_str_append(&r, "no fingerprint recorded for '");
    ccb_str_append(&r, keys[i]);
    ccb_str_append(&r, "'");
    diff_push(&reasons, &nreasons, &cap_reasons, r.buf);
    ccb_str_free(&r);
  }
  if (tool == TOOL_CHANGED) {
    cached = 0;
    diff_push(&reasons, &nreasons, &cap_reasons,
      "toolchain changed");
  }
  if (d.n_changed > 0) {
    cached = 0;
    ccb_str r;
    ccb_str_init(&r);
    ccb_str_appendf(&r, "%zu input(s) changed", d.n_changed);
    diff_push(&reasons, &nreasons, &cap_reasons, r.buf);
    ccb_str_free(&r);
  }
  if (d.n_missing > 0) {
    cached = 0;
    ccb_str r;
    ccb_str_init(&r);
    ccb_str_appendf(&r, "%zu input(s) missing", d.n_missing);
    diff_push(&reasons, &nreasons, &cap_reasons, r.buf);
    ccb_str_free(&r);
  }
  if (d.n_added > 0) {
    cached = 0;
    ccb_str r;
    ccb_str_init(&r);
    ccb_str_appendf(&r, "%zu new input(s)", d.n_added);
    diff_push(&reasons, &nreasons, &cap_reasons, r.buf);
    ccb_str_free(&r);
  }
  if (a->json) {
    ccb_str s;
    ccb_str_init(&s);
    ccb_str_append_c(&s, '{');
    int first = 1;
    ccb_json_field_str(&s, &first, "event", "cache_explain");
    ccb_json_field_str(&s, &first, "task", task_id);
    ccb_json_field_bool(&s, &first, "cached", cached);
    ccb_json_field_str(&s, &first, "tool", tool_name(tool));
    ccb_json_comma(&s, &first);
    ccb_str_append(&s, "\"reasons\":");
    json_str_list(&s, reasons, nreasons);
    ccb_json_comma(&s, &first);
    ccb_str_append(&s, "\"changed_inputs\":");
    json_str_list(&s, d.changed, d.n_changed);
    ccb_json_comma(&s, &first);
    ccb_str_append(&s, "\"missing_inputs\":");
    json_str_list(&s, d.missing, d.n_missing);
    ccb_json_comma(&s, &first);
    ccb_str_append(&s, "\"new_inputs\":");
    json_str_list(&s, d.added, d.n_added);
    ccb_json_comma(&s, &first);
    ccb_str_append(&s, "\"steps\":{");
    for (size_t i = 0; i < nkeys; i++) {
      const char *fp = ccb_cache_step_fp(cache, keys[i]);
      if (i > 0) {
        ccb_str_append(&s, ",");
      }
      ccb_json_escape(&s, keys[i]);
      ccb_str_append(&s, ":");
      if (fp != NULL) {
        char shortb[16];
        short_fp(fp, shortb, sizeof(shortb));
        ccb_json_escape(&s, shortb);
      } else {
        ccb_str_append(&s, "null");
      }
    }
    ccb_str_append(&s, "}}\n");
    fputs(s.buf, stdout);
    ccb_str_free(&s);
  } else {
    if (nkeys == 0) {
      printf("%s: nothing to cache (%s)\n", task_id, reason);
    } else {
      printf("%s: %s\n", task_id,
        cached ? "cached" : "would rebuild");
    }
    for (size_t i = 0; i < nkeys; i++) {
      const char *fp = ccb_cache_step_fp(cache, keys[i]);
      if (fp == NULL) {
        printf("  step '%s': no fingerprint recorded\n", keys[i]);
        continue;
      }
      char shortb[16];
      short_fp(fp, shortb, sizeof(shortb));
      if (nkeys == 1) {
        printf("  step '%s': fingerprint %s...\n", keys[i], shortb);
      } else {
        printf("  %s: fingerprint %s...\n", keys[i], shortb);
      }
    }
    if (tool == TOOL_MATCH) {
      printf("  toolchain: unchanged\n");
    } else if (tool == TOOL_CHANGED) {
      printf("  toolchain: changed (differs from the recorded "
        "fingerprint)\n");
    } else {
      printf("  toolchain: not compared (unresolved)\n");
    }
    if (d.n_changed == 0 && d.n_added == 0 && d.n_missing == 0) {
      printf("  inputs: unchanged\n");
    } else {
      printf("  inputs: %zu changed, %zu new, %zu missing\n",
        d.n_changed, d.n_added, d.n_missing);
      for (size_t i = 0; i < d.n_changed; i++) {
        printf("    changed: %s\n", d.changed[i]);
      }
      for (size_t i = 0; i < d.n_added; i++) {
        printf("    new: %s\n", d.added[i]);
      }
      for (size_t i = 0; i < d.n_missing; i++) {
        printf("    missing: %s\n", d.missing[i]);
      }
    }
    if (d.n_generated > 0) {
      printf("  generated inputs: %s", d.generated[0]);
      for (size_t i = 1; i < d.n_generated; i++) {
        printf(", %s", d.generated[i]);
      }
      printf("\n");
    }
    if (d.n_env > 0) {
      printf("  environment inputs (value never recorded): %s",
        d.env[0]);
      for (size_t i = 1; i < d.n_env; i++) {
        printf(", %s", d.env[i]);
      }
      printf("\n");
    }
  }
  ccb_free_str_array(reasons, nreasons);
  diff_free(&d);
  ccb_free_str_array(keys, nkeys);
  ccb_graph_free(g);
  ccb_cache_free(cache);
  ccb_config_free(cfg);
  ccb_diag_list_free(&diags);
  return 0;
}

int ccb_cmd_cache(ccb_args *a) {
  if (a->positional == NULL ||
      strcmp(a->positional, "explain") != 0) {
    fprintf(stderr, "error: cache takes only `explain <task>`\n");
    return 2;
  }
  if (a->positional2 == NULL) {
    fprintf(stderr, "error: cache explain needs a task\n");
    return 2;
  }
  return cache_explain(a, a->positional2);
}

// ---------- `ccb bench` ----------

int ccb_cmd_bench(ccb_args *a) {
  const char *target = a->positional == NULL ? "all" : a->positional;
  static const char *targets[] = { "all", "hello", "showcase",
    "modules" };
  int known = 0;
  for (size_t i = 0; i < sizeof(targets) / sizeof(*targets); i++) {
    if (strcmp(target, targets[i]) == 0) {
      known = 1;
    }
  }
  if (!known) {
    fprintf(stderr,
      "error: unknown bench target '%s' "
      "(all, hello, showcase, modules N)\n", target);
    return 2;
  }
  if (strcmp(target, "modules") == 0) {
    if (a->positional2 == NULL) {
      fprintf(stderr, "error: bench modules needs a count\n");
      return 2;
    }
    for (const char *p = a->positional2; *p != '\0'; p++) {
      if (*p < '0' || *p > '9') {
        fprintf(stderr,
          "error: bench modules count must be a number, got '%s'\n",
          a->positional2);
        return 2;
      }
    }
    if (strcmp(a->positional2, "0") == 0) {
      fprintf(stderr, "error: bench modules count must be above 0\n");
      return 2;
    }
  }
  // The script benches this binary: CCB is set to the running
  // executable, not the script's default build/ccb, so an installed
  // ccb benches itself.
  char exe[4096];
  const char *exe_path = NULL;
  ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
  if (n > 0) {
    exe[n] = '\0';
    exe_path = exe;
  }
  char cwd[4096];
  if (getcwd(cwd, sizeof(cwd)) == NULL) {
    fprintf(stderr, "error: cannot determine working directory\n");
    return 2;
  }
  char *script = ccb_bench_script_path(exe_path, cwd);
  if (script == NULL) {
    fprintf(stderr,
      "error: bench script not found "
      "(run inside the CCB source tree)\n");
    return 2;
  }
  if (exe_path != NULL) {
    setenv("CCB", exe_path, 1);
  }
  char *argv[6];
  int ai = 0;
  argv[ai++] = "sh";
  argv[ai++] = script;
  argv[ai++] = (char *)target;
  if (a->positional2 != NULL) {
    argv[ai++] = (char *)a->positional2;
  }
  argv[ai] = NULL;
  int rc = ccb_proc_run_inherit(argv);
  free(script);
  return rc < 0 ? 1 : rc;
}
