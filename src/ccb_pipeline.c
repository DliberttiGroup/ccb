#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_hash.h"
#include "ccb_proc.h"
#include "ccb_config.h"
#include "ccb_sdk.h"
#include "ccb_cache.h"
#include "ccb_manifest.h"
#include "ccb_maven.h"
#include "ccb_net.h"
#include "ccb_resns.h"
#include "ccb_zip.h"
#include "ccb_bundle.h"
#include "ccb_dexcheck.h"
#include "ccb_daemon.h"
#include "ccb_pipeline.h"
#include "ccb_graph.h"
#include "ccb_sched.h"
#include "ccb_pipeline_graph.h"
#include "ccb_profiler.h"
#include <sys/stat.h>
#include <unistd.h>
#include "ccb_pipeline_internal.h"

// ccb_pipeline implementation, part 1: context, tool runner, stage 0,
// AAR deps, aapt2 compile + link.

// ---------- small helpers ----------

void ccb_argv_push(ccb_argv *a, const char *s) {
  if (a->n + 1 >= a->cap) {
    size_t ncap = a->cap == 0 ? 16 : a->cap * 2;
    a->v = ccb_xrealloc(a->v, ncap * sizeof(*a->v));
    a->cap = ncap;
  }
  a->v[a->n++] = ccb_arena_strdup(a->ar, s);
  a->v[a->n] = NULL;
}

void ccb_argv_pushf(ccb_argv *a, const char *fmt, long num) {
  char buf[64];
  snprintf(buf, sizeof(buf), fmt, num);
  ccb_argv_push(a, buf);
}

void ccb_argv_push_all(ccb_argv *a, char **strs, size_t n) {
  for (size_t i = 0; i < n; i++) {
    ccb_argv_push(a, strs[i]);
  }
}

void ccb_strlist_push(ccb_strlist *l, char *s) {
  if (l->n == l->cap) {
    size_t ncap = l->cap == 0 ? 8 : l->cap * 2;
    l->v = ccb_xrealloc(l->v, ncap * sizeof(*l->v));
    l->cap = ncap;
  }
  l->v[l->n++] = s;
}

void ccb_strlist_free(ccb_strlist *l) {
  ccb_free_str_array(l->v, l->n);
  memset(l, 0, sizeof(*l));
}

// Basename of an AAR path without its extension.
char *ccb_aar_stem(const char *aar_path) {
  char *base = ccb_basename(aar_path);
  char *dot = strrchr(base, '.');
  if (dot != NULL) {
    *dot = '\0';
  }
  return base;
}

// True when path is a regular file whose first len bytes equal magic.
int ccb_file_has_magic(const char *path,
    const unsigned char *magic, size_t len) {
  FILE *f = fopen(path, "rb");
  if (f == NULL) {
    return 0;
  }
  unsigned char head[8];
  size_t n = fread(head, 1, len, f);
  fclose(f);
  return n == len && memcmp(head, magic, len) == 0;
}

// Append kotlinc compiler-plugin arguments: -Xplugin=<jar> per
// resolved plugin jar, then -P plugin:<id>:<key>=<value> per
// configured option. The option string is "plugin-id:key=value";
// the "-P plugin:" prefix is added here, so the config never
// carries kotlinc's flag syntax.
void ccb_push_plugin_args(ccb_pipe *p, ccb_argv *av) {
  for (size_t i = 0; i < p->resolved.plugin_jars_count; i++) {
    ccb_str s;
    ccb_str_init(&s);
    ccb_str_append(&s, "-Xplugin=");
    ccb_str_append(&s, p->resolved.plugin_jars[i]);
    ccb_argv_push(av, s.buf);
    ccb_str_free(&s);
  }
  for (size_t i = 0; i < p->cfg->kotlin_plugin_options_count; i++) {
    ccb_str s;
    ccb_str_init(&s);
    ccb_str_append(&s, "-P plugin:");
    ccb_str_append(&s, p->cfg->kotlin_plugin_options[i]);
    ccb_argv_push(av, s.buf);
    ccb_str_free(&s);
  }
}

// Key for cache maps: path relative to the project root when possible.
static char *ccb_rel_key(ccb_pipe *p, const char *path) {
  size_t rl = strlen(p->cfg->project_root);
  if (strncmp(path, p->cfg->project_root, rl) == 0 && path[rl] == '/') {
    return ccb_xstrdup(path + rl + 1);
  }
  if (rl == 1 && path[0] == '/') {
    return ccb_xstrdup(path + 1);
  }
  return ccb_xstrdup(path);
}

void ccb_fp_add(ccb_fp_builder *b, const char *key, const char *val) {
  if (b->count == b->cap) {
    size_t ncap = b->cap == 0 ? 16 : b->cap * 2;
    b->keys = ccb_xrealloc(b->keys, ncap * sizeof(*b->keys));
    b->vals = ccb_xrealloc(b->vals, ncap * sizeof(*b->vals));
    b->cap = ncap;
  }
  b->keys[b->count] = ccb_xstrdup(key);
  b->vals[b->count] = ccb_xstrdup(val);
  b->count++;
}

void ccb_fp_addl(ccb_fp_builder *b, const char *key, long val) {
  char buf[32];
  snprintf(buf, sizeof(buf), "%ld", val);
  ccb_fp_add(b, key, buf);
}

void ccb_fp_free(ccb_fp_builder *b) {
  ccb_free_str_array(b->keys, b->count);
  ccb_free_str_array(b->vals, b->count);
  memset(b, 0, sizeof(*b));
}

// Record a changed input key once, in first-seen order.
static void ccb_pipe_record_changed(ccb_pipe *p, const char *key) {
  for (size_t i = 0; i < p->changed_inputs.n; i++) {
    if (strcmp(p->changed_inputs.v[i], key) == 0) {
      return;
    }
  }
  ccb_strlist_push(&p->changed_inputs, ccb_xstrdup(key));
}

// Hash a file and record it in the fingerprint + cache file map.
// Returns 0 on success, -1 on read failure. A task-owned delta
// (b->file_delta, module tasks) takes the record instead of the
// shared cache: the driver merges it at the join (stage 6).
int ccb_fp_add_file(ccb_pipe *p, ccb_fp_builder *b, const char *path) {
  char *hash = ccb_cache_hash_file(path);
  if (hash == NULL) {
    return -1;
  }
  char *key = ccb_rel_key(p, path);
  ccb_fp_add(b, key, hash);
  // Changed-input evidence (Phase E): when the cache held a hash
  // for this input, a different hash now means the input changed
  // since the previous build. Recorded before the cache map is
  // overwritten, and only when a previous build populated the
  // cache — on a first build every input is new, which proves
  // nothing. The record feeds the last-build file; it never
  // affects any skip decision. Driver path only
  // (b->file_delta == NULL): module tasks run on worker threads
  // and must not touch the shared changed_inputs list; their
  // hashes go to the task delta, merged at the join (stage 6).
  if (b->file_delta == NULL && p->cache_had_steps) {
    const char *old = ccb_cache_file_hash(p->cache, key);
    if (old == NULL || strcmp(old, hash) != 0) {
      ccb_pipe_record_changed(p, key);
    }
  }
  if (b->file_delta != NULL) {
    ccb_cache_delta_set_file(b->file_delta, key, hash);
  } else {
    ccb_cache_set_file(p->cache, key, hash);
  }
  free(key);
  free(hash);
  return 0;
}

// Record resolved plugin jars (by content hash, when present) and
// plugin options (by value) in a compile fingerprint, so a plugin
// change recompiles instead of serving stale classes.
void ccb_fp_add_plugins(ccb_pipe *p, ccb_fp_builder *b,
    int *failed) {
  for (size_t i = 0; i < p->resolved.plugin_jars_count && !*failed; i++) {
    if (ccb_path_exists(p->resolved.plugin_jars[i]) &&
        ccb_fp_add_file(p, b, p->resolved.plugin_jars[i]) != 0) {
      *failed = 1;
    }
  }
  for (size_t i = 0; i < p->cfg->kotlin_plugin_options_count; i++) {
    ccb_fp_add(b, "kotlin_plugin_option",
      p->cfg->kotlin_plugin_options[i]);
  }
}

void ccb_fp_add_aapt2_tools(ccb_pipe *p, ccb_fp_builder *b) {
  ccb_fp_add(b, "build_tools", p->sdk->build_tools_version);
  ccb_fp_add(b, "aapt2", p->sdk->aapt2 == NULL ? "" : p->sdk->aapt2);
}

void ccb_fp_add_kotlin_tools(ccb_pipe *p, ccb_fp_builder *b) {
  ccb_fp_add(b, "kotlinc", p->sdk->kotlin_version);
  ccb_fp_add(b, "jvm_target", p->cfg->jvm_target);
}

void ccb_fp_add_jars(ccb_pipe *p, ccb_fp_builder *b, int *failed,
    int skip_missing, char **jars, size_t count) {
  for (size_t i = 0; i < count && !*failed; i++) {
    if (skip_missing && !ccb_path_exists(jars[i])) {
      continue;
    }
    if (ccb_fp_add_file(p, b, jars[i]) != 0) {
      *failed = 1;
    }
  }
}

void ccb_pipe_diag(ccb_pipe *p, const char *code, const char *phase, const char *msg) {
  ccb_diag d = ccb_diag_make(code, phase, msg);
  ccb_diag_list_push(p->diags, &d);
}

// Tail of a tool's output: the actionable part. The returned pointer
// borrows err (never NULL).
static const char *ccb_tool_tail(const char *err) {
  size_t len = strlen(err);
  const char *tail = err;
  if (len > 2000) {
    tail = err + len - 2000;
    while (*tail != '\0' && *tail != '\n') {
      tail++;
    }
  }
  return tail;
}

// Record a tool failure diagnostic: `what` is the first sentence
// (e.g. "tool exited with code 1"), followed by the tail of the
// tool's output. cmd is owned by the diagnostic.
static void ccb_tool_diag(ccb_pipe *p, const char *code,
    const char *phase, char *cmd, const char *suggestion,
    const char *what, const char *tail) {
  ccb_str msg;
  ccb_str_init(&msg);
  ccb_str_append(&msg, what);
  if (tail[0] != '\0') {
    ccb_str_append(&msg, ": ");
    ccb_str_append(&msg, tail);
  }
  ccb_diag d = ccb_diag_make(code, phase, msg.buf);
  d.command = cmd;
  d.suggestion = ccb_xstrdup(suggestion);
  ccb_diag_list_push(p->diags, &d);
  ccb_str_free(&msg);
}

// Run a tool. In dry-run mode only the command is printed. env_extra
// entries are "K=V" strings (borrowed). On failure a diagnostic is
// recorded and CCB_ERR_BUILD returned (callers override the status for
// signing/toolchain failures where needed).
ccb_status ccb_run_tool(ccb_pipe *p, const char *phase, const char *code, char *const argv[],
    char *const env_extra[], const char *suggestion) {
  ccb_str cmd;
  ccb_str_init(&cmd);
  ccb_proc_render(argv, &cmd);
  if (p->opts->dry_run) {
    printf("%s\n", cmd.buf);
    ccb_str_free(&cmd);
    return CCB_OK;
  }
  ccb_log_phase_start(&p->log, phase);
  ccb_proc_result r;
  ccb_status rc = ccb_proc_run(argv, NULL, env_extra, &r);
  if (rc != CCB_OK) {
    ccb_diag d = ccb_diag_make(code, phase, "could not start tool");
    d.command = ccb_str_steal(&cmd);
    d.suggestion = ccb_xstrdup(suggestion);
    ccb_diag_list_push(p->diags, &d);
    return CCB_ERR_BUILD;
  }
  ccb_log_tool_output(&p->log, phase, r.out, r.err);
  if (r.exit_code != 0) {
    char what[64];
    snprintf(what, sizeof(what), "tool exited with code %d", r.exit_code);
    ccb_tool_diag(p, code, phase, ccb_str_steal(&cmd), suggestion, what,
      ccb_tool_tail(r.err));
    ccb_proc_result_free(&r);
    return CCB_ERR_BUILD;
  }
  ccb_str_free(&cmd);
  ccb_proc_result_free(&r);
  return CCB_OK;
}

// Run kotlinc, via the daemon when enabled, else directly. The daemon
// is opt-in ([build] kotlinc_daemon, or --kotlinc-daemon /
// --no-kotlinc-daemon on the build command line). When it is enabled
// but unusable (jars missing, cannot start, cannot connect), the build
// falls back to plain kotlinc and only fails if that fails too, so a
// stale or crashed daemon never fails a build. A real compile error
// through the daemon fails the build directly, with the daemon's
// error output as the diagnostic: the client exits 0 on compile
// errors, so the "result code: 0" line in its output is the success
// signal, not the exit code.
ccb_status ccb_run_kotlinc(ccb_pipe *p, char *const argv[],
    char *const env_extra[], const char *suggestion) {
  int daemon = p->cfg->kotlinc_daemon;
  if (p->opts->kotlinc_daemon_on) {
    daemon = 1;
  }
  if (p->opts->kotlinc_daemon_off) {
    daemon = 0;
  }
  if (!daemon) {
    return ccb_run_tool(p, "kotlinc", "CCB-E3004", argv, env_extra,
      suggestion);
  }
  CCB_AUTO_ARENA ccb_arena *ar = ccb_arena_create();
  char *run_dir = ccb_daemon_run_dir(ar, p->cfg->build_dir);
  char **dav = ccb_daemon_compile_argv(ar, p->sdk->java,
    p->sdk->kotlin_home, run_dir, p->cfg->kotlinc_daemon_idle_seconds,
    argv);
  if (dav == NULL) {
    ccb_log_info(&p->log,
      "kotlinc daemon jars missing, falling back to kotlinc");
    return ccb_run_tool(p, "kotlinc", "CCB-E3004", argv, env_extra,
      suggestion);
  }
  ccb_str cmd;
  ccb_str_init(&cmd);
  ccb_proc_render(dav, &cmd);
  if (p->opts->dry_run) {
    printf("%s\n", cmd.buf);
    ccb_str_free(&cmd);
    return CCB_OK;
  }
  if (ccb_mkdir_p(run_dir) != CCB_OK) {
    ccb_log_info(&p->log,
      "cannot create kotlinc daemon run dir, falling back to kotlinc");
    ccb_str_free(&cmd);
    return ccb_run_tool(p, "kotlinc", "CCB-E3004", argv, env_extra,
      suggestion);
  }
  ccb_log_phase_start(&p->log, "kotlinc");
  ccb_proc_result r;
  ccb_status rc = ccb_proc_run(dav, NULL, env_extra, &r);
  if (rc != CCB_OK) {
    ccb_log_info(&p->log,
      "kotlinc daemon did not start, falling back to kotlinc");
    ccb_str_free(&cmd);
    return ccb_run_tool(p, "kotlinc", "CCB-E3004", argv, env_extra,
      suggestion);
  }
  ccb_log_tool_output(&p->log, "kotlinc", r.out, r.err);
  if (r.exit_code == 0 && ccb_daemon_output_ok(r.out, r.err)) {
    ccb_str_free(&cmd);
    ccb_proc_result_free(&r);
    return CCB_OK;
  }
  if (r.exit_code == 0 && ccb_daemon_output_has_errors(r.out, r.err)) {
    const char *tail = ccb_tool_tail(r.err);
    if (strstr(r.err, "ERROR\t") == NULL) {
      tail = ccb_tool_tail(r.out);
    }
    ccb_tool_diag(p, "CCB-E3004", "kotlinc", ccb_str_steal(&cmd),
      suggestion, "kotlinc reported errors", tail);
    ccb_proc_result_free(&r);
    return CCB_ERR_BUILD;
  }
  ccb_log_info(&p->log,
    "kotlinc daemon unavailable, falling back to kotlinc");
  ccb_str_free(&cmd);
  ccb_proc_result_free(&r);
  return ccb_run_tool(p, "kotlinc", "CCB-E3004", argv, env_extra,
    suggestion);
}

// ---------- stage 0 ----------

// The manifest's package must match [project] package: aapt2 takes the
// package from the manifest, so a mismatch would silently ship the
// wrong application ID.
static ccb_status ccb_stage0_check_manifest_package(ccb_pipe *p) {
  char *mtext = NULL;
  size_t mlen = 0;
  if (ccb_read_file(p->cfg->manifest, &mtext, &mlen) != CCB_OK) {
    ccb_pipe_diag(p, "CCB-E1006", "config", "cannot read manifest");
    return CCB_ERR_CONFIG;
  }
  char *mpkg = ccb_manifest_package(mtext);
  if (mpkg == NULL) {
    ccb_pipe_diag(p, "CCB-E1005", "config", "manifest must declare a package attribute");
    free(mtext);
    return CCB_ERR_CONFIG;
  }
  if (strcmp(mpkg, p->cfg->package) != 0) {
    ccb_str msg;
    ccb_str_init(&msg);
    ccb_str_append(&msg, "manifest package '");
    ccb_str_append(&msg, mpkg);
    ccb_str_append(&msg, "' does not match project.package '");
    ccb_str_append(&msg, p->cfg->package);
    ccb_str_append(&msg, "'");
    ccb_pipe_diag(p, "CCB-E1005", "config", msg.buf);
    ccb_str_free(&msg);
    free(mpkg);
    free(mtext);
    return CCB_ERR_CONFIG;
  }
  free(mpkg);
  free(mtext);
  return CCB_OK;
}

static ccb_status ccb_stage0(ccb_pipe *p) {
  char cwd[4096];
  const char *start = p->opts->workdir;
  if (start == NULL) {
    if (getcwd(cwd, sizeof(cwd)) == NULL) {
      ccb_pipe_diag(p, "CCB-E1009", "config", "cannot determine working directory");
      return CCB_ERR_CONFIG;
    }
    start = cwd;
  }
  char *config_path = NULL;
  if (ccb_config_discover(start, p->opts->config_path, &config_path) != CCB_OK) {
    if (p->opts->config_path != NULL) {
      ccb_str msg;
      ccb_str_init(&msg);
      ccb_str_append(&msg, "config file not found: ");
      ccb_str_append(&msg, p->opts->config_path);
      ccb_pipe_diag(p, "CCB-E1009", "config", msg.buf);
      ccb_str_free(&msg);
    } else {
      ccb_pipe_diag(p, "CCB-E1009", "config", "no ccb.toml found in this directory or any parent");
    }
    return CCB_ERR_CONFIG;
  }
  if (ccb_config_load(config_path, p->opts->variant_override, &p->cfg, p->diags) != CCB_OK) {
    free(config_path);
    return CCB_ERR_CONFIG;
  }
  free(config_path);
  // Seed the resolved dependency lists from the declared config;
  // stage 0 appends resolved artifacts to these lists below. The
  // config itself is never mutated after this point.
  ccb_resolved_from_config(&p->resolved, p->cfg);
  if (ccb_stage0_check_manifest_package(p) != CCB_OK) {
    return CCB_ERR_CONFIG;
  }
  // Fallback warnings print even when the resolve succeeds: a build
  // that silently used a PATH tool instead of the configured one
  // hides a broken override. JSON warnings go to stderr, so the
  // JSONL build stream on stdout stays parseable.
  ccb_diag_list warnings;
  ccb_diag_list_init(&warnings);
  ccb_status src = ccb_sdk_resolve(p->cfg, &p->sdk, p->diags, &warnings);
  ccb_diag_list_emit_warnings(&warnings, stderr, p->opts->json);
  ccb_diag_list_free(&warnings);
  if (src != CCB_OK) {
    return CCB_ERR_TOOLCHAIN;
  }
  // Release signing pre-checks: fail before any compilation.
  // Libraries build an unsigned .aar, so they skip this.
  if (!p->cfg->is_library && strcmp(p->cfg->variant, "release") == 0) {
    if (!p->cfg->has_release_signing) {
      ccb_pipe_diag(p, "CCB-E3001", "sign", "release build requires a [signing.release] section");
      return CCB_ERR_SIGNING;
    }
    if (!ccb_path_exists(p->cfg->release_store)) {
      ccb_pipe_diag(p, "CCB-E3001", "sign", "release keystore does not exist");
      return CCB_ERR_SIGNING;
    }
    const struct {
      char **env;
      const char *label;
    } pw_vars[] = {
      { &p->cfg->release_store_pw_env, "store" },
      { &p->cfg->release_key_pw_env, "key" },
    };
    for (size_t i = 0; i < sizeof(pw_vars) / sizeof(*pw_vars); i++) {
      if (getenv(*pw_vars[i].env) == NULL) {
        ccb_str msg;
        ccb_str_init(&msg);
        ccb_str_append(&msg, "release ");
        ccb_str_append(&msg, pw_vars[i].label);
        ccb_str_append(&msg, " password env var is not set: ");
        ccb_str_append(&msg, *pw_vars[i].env);
        ccb_pipe_diag(p, "CCB-E3001", "sign", msg.buf);
        ccb_str_free(&msg);
        return CCB_ERR_SIGNING;
      }
    }
  }
  // Maven dependencies (cache-only: builds never touch the network).
  // Resolved AARs/JARs join the resolved lists, so the deps step,
  // manifest merge, classpath, and dex all treat them as local
  // files. The config is immutable after load: resolved artifacts
  // live in p->resolved, never in cfg->aars/cfg->jars. A cache miss
  // fails here, before any stage runs, naming the coordinate and
  // pointing at `ccb setup`.
  if (p->cfg->maven_count > 0) {
    ccb_maven_result mv;
    ccb_status mrc = ccb_maven_resolve(p->cfg, 0, p->opts->verbose,
      p->opts->dry_run || p->opts->explain, &mv, p->diags);
    if (mrc != CCB_OK) {
      return CCB_ERR_TOOLCHAIN;
    }
    for (size_t i = 0; i < mv.aars_count; i++) {
      ccb_resolved_push_aar(&p->resolved, mv.aars[i]);
    }
    for (size_t i = 0; i < mv.jars_count; i++) {
      ccb_resolved_push_jar(&p->resolved, mv.jars[i]);
    }
    // Ownership of the paths moved into resolved; only the arrays
    // themselves are freed here (result_free would free the paths
    // too). The lockfile entries are not consumed by the build, so
    // they are freed in full.
    free(mv.aars);
    free(mv.jars);
    ccb_maven_entries_free(mv.entries, mv.entries_count);
  }
  // A library project builds an .aar, never an AAB.
  if (p->cfg->is_library && p->opts->aab) {
    ccb_pipe_diag(p, "CCB-E1005", "config",
      "library projects cannot build an AAB; they build an .aar");
    return CCB_ERR_CONFIG;
  }
  // Path libraries that point at a built .aar need no build: they
  // join the resolved AARs, so deps/merge/classpath/dex treat them as
  // local files. Project dirs are built by the libraries step.
  for (size_t i = 0; i < p->cfg->libraries_count; i++) {
    if (!p->cfg->libraries[i].is_file) {
      continue;
    }
    ccb_resolved_push_aar(&p->resolved,
      ccb_xstrdup(p->cfg->libraries[i].dir));
  }
  // Compiler plugins (cache-only: builds never touch the network).
  // Resolved jars are passed to kotlinc as -Xplugin=... in the
  // compile-code step (and the module compile step). A cache miss
  // fails here, before any stage runs, like a Maven miss.
  if (p->cfg->kotlin_plugins_count > 0) {
    char **pjars = NULL;
    size_t pjars_count = 0;
    if (ccb_maven_resolve_plugins(p->cfg, 0, p->opts->verbose,
        p->opts->dry_run || p->opts->explain, &pjars, &pjars_count,
        p->diags) != CCB_OK) {
      return CCB_ERR_TOOLCHAIN;
    }
    for (size_t i = 0; i < pjars_count; i++) {
      ccb_resolved_push_plugin_jar(&p->resolved, pjars[i]);
    }
    free(pjars);
  }
  // Directories.
  p->intermediates = ccb_path_join(p->cfg->build_dir, "intermediates");
  p->gen_dir = ccb_path_join(p->intermediates, "gen");
  p->classes_dir = ccb_path_join(p->intermediates, "classes");
  p->dex_dir = ccb_path_join(p->intermediates, "dex");
  p->aar_dir = ccb_path_join(p->intermediates, "aar");
  p->modules_dir = ccb_path_join(p->intermediates, "modules");
  p->libraries_dir = ccb_path_join(p->intermediates, "libraries");
  p->out_dir = ccb_path_join3(p->cfg->build_dir, "outputs", p->cfg->variant);
  p->linked_apk = ccb_path_join(p->intermediates, "linked.ap_");
  p->linked_aab = ccb_path_join(p->intermediates, "linked-aab.ap_");
  p->unsigned_apk = ccb_path_join(p->intermediates, "app-unsigned.apk");
  p->unsigned_aab = ccb_path_join(p->intermediates, "app-unsigned.aab");
  p->aligned_apk = ccb_path_join(p->intermediates, "app-aligned.apk");
  if (!p->opts->dry_run && !p->opts->explain) {
    // Libraries build an .aar under build/, not an APK under
    // outputs/, so they create no out dir.
    if (ccb_mkdir_p(p->intermediates) != CCB_OK ||
        (!p->cfg->is_library && ccb_mkdir_p(p->out_dir) != CCB_OK)) {
      ccb_pipe_diag(p, "CCB-E3016", "build", "cannot create build directories");
      return CCB_ERR_BUILD;
    }
    // Probe cache: record the versions resolve just probed (or hit)
    // so the next build skips the JVM probes. Resolve runs before
    // this mkdir, so it only reads the cache; the write happens here.
    if (p->sdk->java != NULL && p->sdk->java_major > 0) {
      char ver[32];
      snprintf(ver, sizeof(ver), "%d", p->sdk->java_major);
      ccb_sdk_probe_cache_store(p->cfg->build_dir, "java", p->sdk->java, ver);
    }
    if (p->sdk->kotlinc != NULL && p->sdk->kotlin_version != NULL) {
      ccb_sdk_probe_cache_store(p->cfg->build_dir, "kotlinc", p->sdk->kotlinc, p->sdk->kotlin_version);
    }
  }
  // Tool fingerprint: the single toolchain identity
  // (ccb_sdk_toolchain_identity). A mismatch empties the cache.
  p->tool_fingerprint = ccb_sdk_toolchain_identity(p->sdk, p->cfg);
  // Cache: loaded for build and explain (explain is read-only and never
  // saves). Dry-run skips it entirely: it prints every command anyway.
  if (!p->opts->dry_run) {
    char *cache_path = ccb_path_join(p->cfg->build_dir, "ccb-cache.json");
    ccb_cache_load(cache_path, &p->cache);
    free(cache_path);
    if (p->cache->tool_fingerprint == NULL ||
        strcmp(p->cache->tool_fingerprint, p->tool_fingerprint) != 0) {
      // Tool upgrade (or first build): invalidate every step.
      ccb_cache_free(p->cache);
      p->cache = ccb_xcalloc(1, sizeof(*p->cache));
      p->cache->tool_fingerprint = ccb_xstrdup(p->tool_fingerprint);
      p->cache_dirty = 1;
    }
  } else {
    p->cache = ccb_xcalloc(1, sizeof(*p->cache));
  }
  // Snapshot for the changed-input record: a cache with step
  // fingerprints means a previous build ran, so a hash that differs
  // now is a real change. A tool upgrade emptied the cache above,
  // so this is 0 there too — everything rebuilds, nothing is
  // blamed on a file.
  p->cache_had_steps = p->cache->steps.count > 0;
  return CCB_OK;
}

static ccb_status ccb_save_cache(ccb_pipe *p) {
  if (p->opts->dry_run || p->opts->explain) {
    return CCB_OK;
  }
  // Single-writer atomic publication (Step 8): the cache file is
  // published at most once per build, from this thread only, after
  // the executor has returned — workers never save, and tasks
  // publish only through their merged deltas. Nothing to publish
  // when no step ran and no tool invalidation happened (a no-op
  // build leaves the file untouched). On a failed build the
  // completed steps' deltas are already merged, so a retry resumes
  // them; a failed step's delta was discarded with its plan and
  // never reaches this file.
  if (!p->cache_dirty) {
    return CCB_OK;
  }
  char *cache_path = ccb_path_join(p->cfg->build_dir, "ccb-cache.json");
  ccb_status rc = ccb_cache_save(p->cache, cache_path);
  free(cache_path);
  if (rc == CCB_OK) {
    p->cache_dirty = 0;
  }
  return rc;
}

// ---------- entry point + cleanup ----------

static void ccb_pipe_free(ccb_pipe *p) {
  ccb_config_free(p->cfg);
  ccb_sdk_free(p->sdk);
  ccb_resolved_free(&p->resolved);
  ccb_cache_free(p->cache);
  free(p->intermediates);
  free(p->gen_dir);
  free(p->classes_dir);
  free(p->dex_dir);
  free(p->aar_dir);
  free(p->out_dir);
  free(p->unsigned_apk);
  free(p->aligned_apk);
  free(p->linked_apk);
  free(p->linked_aab);
  free(p->unsigned_aab);
  free(p->classes_fp);
  free(p->tool_fingerprint);
  ccb_strlist_free(&p->changed_inputs);
  free(p->merged_manifest);
  free(p->merge_fp);
  free(p->modules_dir);
  free(p->libraries_dir);
  ccb_strlist_free(&p->merge_aar_paths);
  ccb_strlist_free(&p->merge_aar_srcs);
  ccb_strlist_free(&p->merge_aar_names);
  ccb_strlist_free(&p->aar_res_dirs);
  ccb_strlist_free(&p->aar_res_names);
  ccb_strlist_free(&p->aar_res_zips);
  ccb_strlist_free(&p->aar_class_jars);
  ccb_strlist_free(&p->aar_class_aars);
  ccb_strlist_free(&p->aar_packages);
  ccb_strlist_free(&p->aar_assets_dirs);
  ccb_strlist_free(&p->aar_jni_dirs);
  ccb_mod_pending_free_all(p);
}

void ccb_build_result_free(ccb_build_result *r) {
  free(r->apk_path);
  r->apk_path = NULL;
  free(r->task_summary);
  r->task_summary = NULL;
  free(r->profile_json);
  r->profile_json = NULL;
  free(r->profile_text);
  r->profile_text = NULL;
}

// Compile classpath for a task, or NULL when the task does not
// compile: the app classpath for compile-code, the scoped module
// classpath for module-<name>.
static char *ccb_profile_classpath(ccb_pipe *p, const char *task_id) {
  if (strcmp(task_id, "compile-code") == 0) {
    return ccb_build_classpath(p);
  }
  if (strncmp(task_id, "module-", 7) != 0) {
    return NULL;
  }
  for (size_t i = 0; i < p->cfg->modules_count; i++) {
    if (strcmp(p->cfg->modules[i].name, task_id + 7) != 0) {
      continue;
    }
    return ccb_build_module_classpath(p, &p->cfg->modules[i]);
  }
  return NULL;
}

// Fill result->profile_json/profile_text from the graph: per-task
// durations plus compile classpath size for compile tasks. Runs
// only for real builds (never explain/dry-run: no task ran there).
static void ccb_build_profile(ccb_pipe *p, ccb_graph *g,
    ccb_build_result *r) {
  ccb_task **order = NULL;
  size_t norder = 0;
  if (ccb_graph_plan(g, &order, &norder) != CCB_OK) {
    return;
  }
  ccb_profile_row *rows =
    ccb_xcalloc(norder == 0 ? 1 : norder, sizeof(*rows));
  for (size_t i = 0; i < norder; i++) {
    ccb_task *t = order[i];
    rows[i].id = t->id;
    rows[i].duration_ms = t->duration_ms;
    rows[i].skipped = t->skipped;
    rows[i].classpath_bytes = -1;
    rows[i].classpath_entries = -1;
    char *cp = ccb_profile_classpath(p, t->id);
    if (cp != NULL) {
      ccb_classpath_size(cp, &rows[i].classpath_bytes,
        &rows[i].classpath_entries);
      free(cp);
    }
  }
  ccb_str js;
  ccb_str_init(&js);
  ccb_profile_render_json(rows, norder, &js);
  r->profile_json = ccb_str_steal(&js);
  ccb_str hs;
  ccb_str_init(&hs);
  ccb_profile_render_human(rows, norder, &hs);
  r->profile_text = ccb_str_steal(&hs);
  free(rows);
  free(order);
}

// Publish the last-build record `ccb explain` reads: the task
// summary, the inputs that changed since the previous build, and
// the run/skip counts. A failed save is ignored: it must never fail
// the build.
static void ccb_save_last_build(ccb_pipe *p, ccb_build_result *r,
    int up_to_date) {
  char *path = ccb_path_join(p->cfg->build_dir, "ccb-last-build.json");
  ccb_last_build_save(path, r->task_summary,
    (const char **)p->changed_inputs.v, p->changed_inputs.n,
    p->steps_run, p->steps_skipped, up_to_date, p->opts->aab);
  free(path);
}

// Stage 6 (f): parallel module execution, opt-in only.
// CCB_PARALLEL_MODULES=1 runs the graph through the parallel
// executor; anything else stays sequential. Dry-run and explain
// builds stay sequential too: their steps print to stdout, and
// concurrent prints would interleave. A build with the kotlinc
// daemon on also stays sequential (with a warning): the daemon
// shares one JVM across tasks and needs its own concurrency audit
// before parallel use.
static int ccb_parallel_opt_in(ccb_pipe *p) {
  const char *v = getenv("CCB_PARALLEL_MODULES");
  if (v == NULL || strcmp(v, "1") != 0) {
    return 0;
  }
  if (p->opts->dry_run || p->opts->explain) {
    return 0;
  }
  int daemon = p->cfg->kotlinc_daemon;
  if (p->opts->kotlinc_daemon_on) {
    daemon = 1;
  }
  if (p->opts->kotlinc_daemon_off) {
    daemon = 0;
  }
  if (daemon) {
    ccb_log_warning(&p->log,
      "parallel modules disabled: kotlinc daemon is on");
    return 0;
  }
  return 1;
}

// Stage 6 (c): module tasks report run/skip themselves; aggregate
// their counts here, from the tasks' own reports, instead of
// reading a shared counter delta (which is wrong when module tasks
// overlap). App steps count themselves during execution; library
// steps count from the same per-task report. Failed or cancelled
// module tasks count nothing: a failed build reports no counts.
static void ccb_aggregate_module_counts(ccb_graph *g, ccb_pipe *p) {
  for (size_t i = 0; i < g->count; i++) {
    ccb_task *t = g->tasks[i];
    if (strncmp(t->id, "module-", 7) != 0 ||
        t->state != CCB_TASK_DONE) {
      continue;
    }
    if (t->skipped) {
      p->steps_skipped++;
    } else {
      p->steps_run++;
    }
  }
}

// The driver: stage 0 loads the project (bootstrap), then the task
// graph (one task per stage, docs/build.md stages 0–14, in the same
// order the old hardcoded driver ran them) executes the rest.
// Stage bodies are untouched; the graph only decides the order and
// carries the per-task state, diagnostics, and timings.
ccb_status ccb_pipeline_build(const ccb_build_opts *opts, ccb_build_result *result, ccb_diag_list *diags) {
  memset(result, 0, sizeof(*result));
  ccb_pipe p;
  memset(&p, 0, sizeof(p));
  p.opts = opts;
  p.diags = diags;
  ccb_log_init(&p.log, opts->json, opts->verbose);
  p.log.explain = opts->explain;
  long t0 = ccb_graph_now_ms();
  ccb_status rc = ccb_stage0(&p);
  if (rc != CCB_OK) {
    ccb_pipe_free(&p);
    return rc;
  }
  ccb_graph *g = ccb_pipeline_graph_build_resolved(p.cfg, &p.resolved,
    opts->aab, diags);
  if (g == NULL) {
    ccb_pipe_free(&p);
    return CCB_ERR_CONFIG;
  }
  ccb_pipeline_graph_config_done(g, ccb_graph_now_ms() - t0);
  if (opts->explain) {
    if (opts->json) {
      ccb_graph_emit_plan_json(g, stdout);
    } else {
      ccb_graph_emit_plan_human(g, stdout);
    }
  }
  // Stage 6: one pending slot per module/library result, reserved
  // before any task runs, so module tasks write their own slots.
  ccb_mod_pending_reserve(&p);
  // Stage 6 (e): the zip CRC table is built once, here, before
  // either executor runs — never lazily under a worker.
  ccb_zip_crc32_init();
  if (ccb_parallel_opt_in(&p)) {
    // One worker per module task (min 1): only module tasks can
    // overlap, so more workers cannot help, and each task spawns
    // its own kotlinc JVM.
    size_t workers = p.cfg->modules_count;
    if (workers == 0) {
      workers = 1;
    }
    rc = ccb_graph_execute_parallel(g, &p, &p.log, diags, workers);
  } else {
    rc = ccb_graph_execute(g, &p, &p.log, diags);
  }
  // Pending module deltas publish here when no join ran: a failed
  // build (the join never runs, so its deltas would otherwise be
  // lost and a retry would rebuild completed modules) and a library
  // graph (no join task exists). Artifacts stay unmerged: on failure
  // the build is dead and no later step reads the lists; on a
  // successful app build the join already drained everything, so
  // this is a no-op.
  ccb_mod_drain_pending(&p, 0);
  // Stage 6 (c): module run/skip counts, from the tasks' own
  // reports — after the drain, before the result reads them.
  ccb_aggregate_module_counts(g, &p);
  {
    ccb_str sum;
    ccb_str_init(&sum);
    ccb_graph_summary_json(g, &sum);
    result->task_summary = ccb_str_steal(&sum);
  }
  if (!opts->dry_run && !opts->explain) {
    // The record and the profile describe this build; both are
    // published on failure too, so `explain` can answer for the
    // build that just failed.
    ccb_save_last_build(&p, result,
      rc == CCB_OK && p.steps_run == 0);
    if (opts->profile) {
      ccb_build_profile(&p, g, result);
    }
  }
  if (rc != CCB_OK) {
    // Save progress: completed steps stay cached so a retry resumes.
    ccb_save_cache(&p);
    ccb_graph_free(g);
    ccb_pipe_free(&p);
    return rc;
  }
  if (p.cfg->is_library) {
    // A library project stops after deps: its single module builds
    // the AAR, and there is no merge/link/dex/package.
    ccb_save_cache(&p);
    result->steps_run = p.steps_run;
    result->steps_skipped = p.steps_skipped;
    result->up_to_date = (p.steps_run == 0 && !opts->dry_run && !opts->explain) ? 1 : 0;
    result->is_library = 1;
    result->apk_path = ccb_library_aar_path(p.cfg);
    ccb_graph_free(g);
    ccb_pipe_free(&p);
    return CCB_OK;
  }
  ccb_save_cache(&p);
  result->steps_run = p.steps_run;
  result->steps_skipped = p.steps_skipped;
  result->up_to_date = (p.steps_run == 0 && !opts->dry_run && !opts->explain) ? 1 : 0;
  result->aab = p.opts->aab;
  result->apk_path = ccb_path_join(p.out_dir, p.opts->aab ? "app.aab" : "app.apk");
  ccb_graph_free(g);
  ccb_pipe_free(&p);
  return CCB_OK;
}
