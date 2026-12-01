// ccb_sdk: resolve and validate the Android toolchain.
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_proc.h"
#include "ccb_json.h"
#include "ccb_sdk.h"
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

char *ccb_sdk_find_on_path(const char *name) {
  if (strchr(name, '/') != NULL) {
    if (access(name, X_OK) == 0) {
      return ccb_xstrdup(name);
    }
    return NULL;
  }
  const char *path = getenv("PATH");
  if (path == NULL) {
    return NULL;
  }
  const char *p = path;
  while (1) {
    const char *colon = strchr(p, ':');
    size_t dir_len = colon == NULL ? strlen(p) : (size_t)(colon - p);
    ccb_str s;
    ccb_str_init(&s);
    if (dir_len == 0) {
      ccb_str_append(&s, ".");
    } else {
      ccb_str_append_n(&s, p, dir_len);
    }
    ccb_str_append_c(&s, '/');
    ccb_str_append(&s, name);
    char *candidate = ccb_str_steal(&s);
    if (access(candidate, X_OK) == 0) {
      return candidate;
    }
    free(candidate);
    if (colon == NULL) {
      break;
    }
    p = colon + 1;
  }
  return NULL;
}

static const char *ccb_host_tag(void) {
#if defined(__APPLE__)
#if defined(__aarch64__)
  return "darwin-arm64";
#else
  return "darwin-x86_64";
#endif
#elif defined(__aarch64__)
  return "linux-aarch64";
#else
  return "linux-x86_64";
#endif
}

static void ccb_sdk_diag_full(ccb_diag_list *diags, const char *code,
    const char *msg, const char *suggestion) {
  ccb_diag d = ccb_diag_make(code, "toolchain", msg);
  if (suggestion != NULL) {
    d.suggestion = ccb_xstrdup(suggestion);
  }
  ccb_diag_list_push(diags, &d);
}

static void ccb_sdk_diag(ccb_diag_list *diags, const char *code, const char *msg) {
  ccb_sdk_diag_full(diags, code, msg, NULL);
}

static void ccb_sdk_diagf(ccb_diag_list *diags, const char *code, const char *what, const char *path) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_appendf(&s, "%s: %s", what, path);
  ccb_sdk_diag_full(diags, code, s.buf,
    "run 'ccb setup' to install the missing component, or point [sdk] home at an existing SDK");
  ccb_str_free(&s);
}

// An empty env value counts as unset, so `CCB_AAPT2=` behaves like no
// override at all instead of a broken empty path.
static const char *ccb_nonempty_env(const char *name) {
  const char *v = getenv(name);
  if (v != NULL && v[0] == '\0') {
    return NULL;
  }
  return v;
}

// A broken explicit tool override: CCB-E2009, naming both the source
// (e.g. "[sdk] aapt2" or "CCB_AAPT2") and the path, so the user knows
// exactly which setting to fix. Never falls back to the default.
static void ccb_sdk_diag_override(ccb_diag_list *diags, const char *label, const char *path) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_appendf(&s, "explicit tool override %s is missing or not executable: %s",
    label, path);
  ccb_sdk_diag_full(diags, "CCB-E2009", s.buf,
    "fix the override path, or unset it to use the default SDK tool");
  ccb_str_free(&s);
}

// Append "|key=value" when value is non-NULL.
static void ccb_identity_opt(ccb_str *fp, const char *key, const char *value) {
  if (value != NULL) {
    ccb_str_append(fp, key);
    ccb_str_append(fp, value);
  }
}

char *ccb_sdk_toolchain_identity(const ccb_sdk *sdk,
    const ccb_config *cfg) {
  ccb_str fp;
  ccb_str_init(&fp);
  ccb_str_append(&fp, "bt=");
  ccb_str_append(&fp, sdk->build_tools_version != NULL ?
    sdk->build_tools_version : "");
  ccb_identity_opt(&fp, "|aapt2=", sdk->aapt2);
  ccb_identity_opt(&fp, "|zipalign=", sdk->zipalign);
  ccb_str_append(&fp, "|kt=");
  ccb_str_append(&fp, sdk->kotlin_version != NULL ?
    sdk->kotlin_version : "");
  ccb_str_appendf(&fp, "|java=%d", sdk->java_major);
  ccb_str_appendf(&fp, "|compile=%ld", cfg->compile_sdk);
  return ccb_str_steal(&fp);
}

void ccb_sdk_free(ccb_sdk *sdk) {
  if (sdk == NULL) {
    return;
  }
  char **fields[] = { &sdk->sdk_home, &sdk->build_tools_dir,
    &sdk->build_tools_version, &sdk->aapt2, &sdk->aapt2_source, &sdk->d8,
    &sdk->apksigner, &sdk->zipalign, &sdk->zipalign_source, &sdk->r8_jar,
    &sdk->r8_source, &sdk->android_jar, &sdk->java, &sdk->javac,
    &sdk->kotlin_home, &sdk->kotlinc, &sdk->kotlin_version, &sdk->ndk_home,
    &sdk->ndk_clang };
  for (size_t i = 0; i < CCB_ARRAY_LEN(fields); i++) {
    free(*fields[i]);
  }
  free(sdk);
}

// Parse the major version out of `java -version` stderr, which looks
// like: openjdk version "17.0.20.1" ... or: java version "21.0.1" ...
static int ccb_parse_java_major(const char *text) {
  const char *v = strstr(text, "version \"");
  if (v == NULL) {
    return -1;
  }
  v += 9;
  char *end = NULL;
  long major = strtol(v, &end, 10);
  if (end == v || major <= 0) {
    return -1;
  }
  return (int)major;
}

// One binary under $JAVA_HOME/bin, or NULL when absent / not runnable.
static char *java_home_tool(const char *java_home, const char *name) {
  if (java_home == NULL) {
    return NULL;
  }
  char *p = ccb_path_join(java_home, name);
  if (access(p, X_OK) == 0) {
    return p;
  }
  free(p);
  return NULL;
}

ccb_status ccb_sdk_find_java(char **out, int *major_out) {
  *out = NULL;
  if (major_out != NULL) {
    *major_out = 0;
  }
  char *java = java_home_tool(getenv("JAVA_HOME"), "bin/java");
  if (java == NULL) {
    java = ccb_sdk_find_on_path("java");
  }
  if (java == NULL) {
    return CCB_ERR_TOOLCHAIN;
  }
  char *argv[] = { java, "-version", NULL };
  ccb_proc_result r;
  if (ccb_proc_run(argv, NULL, NULL, &r) != CCB_OK) {
    ccb_proc_result_free(&r);
    free(java);
    return CCB_ERR_TOOLCHAIN;
  }
  int major = ccb_parse_java_major(r.err);
  ccb_proc_result_free(&r);
  if (major < 17) {
    free(java);
    return CCB_ERR_TOOLCHAIN;
  }
  *out = java;
  if (major_out != NULL) {
    *major_out = major;
  }
  return CCB_OK;
}

// Parse kotlinc -version stderr: "info: kotlinc-jvm 2.4.21 (JRE ...)".
char *ccb_sdk_parse_kotlin_version(const char *text) {
  const char *v = strstr(text, "kotlinc-jvm ");
  if (v == NULL) {
    return NULL;
  }
  v += 12;
  size_t n = 0;
  while (v[n] != '\0' && (isdigit((unsigned char)v[n]) || v[n] == '.')) {
    n++;
  }
  if (n == 0) {
    return NULL;
  }
  return ccb_xstrndup(v, n);
}

// 1 when the tool at path spawns: any exit code except 127 (the
// child's exec-failure exit) and no fatal signal. arg may be NULL
// for no arguments. The argument must be harmless (a version query
// or no arguments at all): it only proves the binary runs.
int ccb_sdk_tool_runnable(const char *path, const char *arg) {
  char *argv[] = { (char *)path, (char *)arg, NULL };
  ccb_proc_result r;
  int ok = 0;
  if (ccb_proc_run(argv, NULL, NULL, &r) == CCB_OK) {
    ok = r.exit_code != 127 && !r.signaled;
  }
  ccb_proc_result_free(&r);
  return ok;
}

// --- Tool probe cache -------------------------------------------------
// File: <build_dir>/intermediates/tool-probes.json, version 1:
// {"version":1,"probes":[{"tool":"kotlinc","path":"...",
//   "mtime_sec":123,"mtime_nsec":456,"size":789,"version":"2.4.21"}]}
// A lookup stats the tool and compares path + mtime + size; anything
// else is a miss. Stores never create directories and never fail the
// caller: when intermediates/ does not exist yet (resolve runs before
// the pipeline creates it) the store silently skips, and the pipeline
// records the probes after mkdir instead.

static char *probe_cache_path(const char *build_dir) {
  if (build_dir == NULL) {
    return NULL;
  }
  char *inter = ccb_path_join(build_dir, "intermediates");
  char *p = ccb_path_join(inter, "tool-probes.json");
  free(inter);
  return p;
}

static int probe_stat(const char *path, long long *sec, long *nsec, long long *size) {
  struct stat st;
  if (stat(path, &st) != 0) {
    return 0;
  }
  *sec = (long long)st.st_mtime;
#if defined(__APPLE__)
  *nsec = (long)st.st_mtimespec.tv_nsec;
#else
  *nsec = (long)st.st_mtim.tv_nsec;
#endif
  *size = (long long)st.st_size;
  return 1;
}

static int str_is_digits(const char *s) {
  for (const char *c = s; *c != '\0'; c++) {
    if (!isdigit((unsigned char)*c)) {
      return 0;
    }
  }
  return 1;
}

// The string field `key` of object e, or NULL when absent/wrong type.
static const char *probe_str_field(const ccb_json_value *e, const char *key) {
  const ccb_json_value *v = ccb_json_obj_get(e, key);
  return v != NULL && v->type == CCB_JSON_STR ? v->str : NULL;
}

// 1 when object e has a number field `key`; its value lands in *out.
static int probe_num_field(const ccb_json_value *e, const char *key, double *out) {
  const ccb_json_value *v = ccb_json_obj_get(e, key);
  if (v == NULL || v->type != CCB_JSON_NUM) {
    return 0;
  }
  *out = v->num;
  return 1;
}

// 1 when doc is a version-1 probe cache; *probes_out gets the array.
static int probe_doc_v1(const ccb_json_value *doc, const ccb_json_value **probes_out) {
  if (doc == NULL || doc->type != CCB_JSON_OBJ) {
    return 0;
  }
  const ccb_json_value *ver = ccb_json_obj_get(doc, "version");
  const ccb_json_value *probes = ccb_json_obj_get(doc, "probes");
  if (ver == NULL || ver->type != CCB_JSON_NUM || ver->num != 1 ||
      probes == NULL || probes->type != CCB_JSON_ARR) {
    return 0;
  }
  *probes_out = probes;
  return 1;
}

char *ccb_sdk_probe_cache_lookup(const char *build_dir, const char *tool, const char *path) {
  if (build_dir == NULL || tool == NULL || path == NULL) {
    return NULL;
  }
  long long sec = 0;
  long nsec = 0;
  long long size = 0;
  if (!probe_stat(path, &sec, &nsec, &size)) {
    return NULL;
  }
  char *cpath = probe_cache_path(build_dir);
  char *text = NULL;
  size_t len = 0;
  if (ccb_read_file(cpath, &text, &len) != CCB_OK) {
    free(cpath);
    return NULL;
  }
  free(cpath);
  char *err = NULL;
  ccb_json_value *doc = ccb_json_parse(ccb_slice_from(text), &err);
  free(err);
  free(text);
  if (doc == NULL || doc->type != CCB_JSON_OBJ) {
    ccb_json_free(doc);
    return NULL;
  }
  char *found = NULL;
  const ccb_json_value *probes = NULL;
  if (probe_doc_v1(doc, &probes)) {
    for (size_t i = 0; i < probes->count; i++) {
      const ccb_json_value *e = probes->items[i];
      if (e == NULL || e->type != CCB_JSON_OBJ) {
        continue;
      }
      const char *t = probe_str_field(e, "tool");
      const char *p = probe_str_field(e, "path");
      const char *v = probe_str_field(e, "version");
      double ms = 0, mn = 0, sz = 0;
      if (t == NULL || strcmp(t, tool) != 0) {
        continue;
      }
      if (p == NULL || strcmp(p, path) != 0) {
        continue;
      }
      if (!probe_num_field(e, "mtime_sec", &ms) || (long long)ms != sec) {
        continue;
      }
      if (!probe_num_field(e, "mtime_nsec", &mn) || (long long)mn != nsec) {
        continue;
      }
      if (!probe_num_field(e, "size", &sz) || (long long)sz != size) {
        continue;
      }
      if (v == NULL || v[0] == '\0') {
        continue;
      }
      // A java version is digits-only ("17"); anything else is a
      // corrupt entry, not a version worth trusting.
      if (strcmp(tool, "java") == 0 && !str_is_digits(v)) {
        continue;
      }
      found = ccb_xstrdup(v);
      break;
    }
  }
  ccb_json_free(doc);
  return found;
}

typedef struct {
  char *tool;
  char *path;
  long long sec;
  long nsec;
  long long size;
  char *version;
} probe_entry;

// Loads the cached probe entries for one build dir. A missing or
// corrupt file starts fresh (count 0). Entries are heap-owned.
// Validates one cached probe entry and appends it. Silently skips
// malformed entries: the cache is advisory, the next build probes.
static void probe_add_entry(probe_entry **entries, size_t *count, size_t *cap,
    const ccb_json_value *e) {
  if (e == NULL || e->type != CCB_JSON_OBJ) {
    return;
  }
  const char *t = probe_str_field(e, "tool");
  const char *p = probe_str_field(e, "path");
  const char *v = probe_str_field(e, "version");
  double ms = 0, mn = 0, sz = 0;
  if (t == NULL || p == NULL || v == NULL ||
      !probe_num_field(e, "mtime_sec", &ms) ||
      !probe_num_field(e, "mtime_nsec", &mn) ||
      !probe_num_field(e, "size", &sz)) {
    return;
  }
  if (*count == *cap) {
    *entries = ccb_xgrow(*entries, cap, sizeof(**entries), 4);
  }
  (*entries)[*count].tool = ccb_xstrdup(t);
  (*entries)[*count].path = ccb_xstrdup(p);
  (*entries)[*count].sec = (long long)ms;
  (*entries)[*count].nsec = (long)mn;
  (*entries)[*count].size = (long long)sz;
  (*entries)[*count].version = ccb_xstrdup(v);
  (*count)++;
}

static size_t probe_load_entries(const char *cpath, probe_entry **entries_out, size_t *cap_out) {
  char *text = NULL;
  size_t len = 0;
  if (ccb_read_file(cpath, &text, &len) != CCB_OK) {
    *entries_out = NULL;
    *cap_out = 0;
    return 0;
  }
  char *err = NULL;
  ccb_json_value *doc = ccb_json_parse(ccb_slice_from(text), &err);
  free(err);
  free(text);
  probe_entry *entries = NULL;
  size_t count = 0;
  size_t cap = 0;
  const ccb_json_value *probes = NULL;
  if (probe_doc_v1(doc, &probes)) {
    for (size_t i = 0; i < probes->count; i++) {
      probe_add_entry(&entries, &count, &cap, probes->items[i]);
    }
  }
  ccb_json_free(doc);
  *entries_out = entries;
  *cap_out = cap;
  return count;
}

void ccb_sdk_probe_cache_store(const char *build_dir, const char *tool, const char *path, const char *version) {
  if (build_dir == NULL || tool == NULL || path == NULL || version == NULL) {
    return;
  }
  long long sec = 0;
  long nsec = 0;
  long long size = 0;
  if (!probe_stat(path, &sec, &nsec, &size)) {
    return;
  }
  // Load existing entries; a missing or corrupt file starts fresh.
  probe_entry *entries = NULL;
  size_t count = 0;
  size_t cap = 0;
  char *cpath = probe_cache_path(build_dir);
  count = probe_load_entries(cpath, &entries, &cap);
  // Upsert by (tool, path).
  size_t at = count;
  for (size_t i = 0; i < count; i++) {
    if (strcmp(entries[i].tool, tool) == 0 && strcmp(entries[i].path, path) == 0) {
      at = i;
      break;
    }
  }
  if (at == count) {
    if (count == cap) {
      entries = ccb_xgrow(entries, &cap, sizeof(*entries), 4);
    }
    entries[count].tool = ccb_xstrdup(tool);
    entries[count].path = ccb_xstrdup(path);
    count++;
    at = count - 1;
  } else {
    free(entries[at].version);
  }
  entries[at].sec = sec;
  entries[at].nsec = nsec;
  entries[at].size = size;
  entries[at].version = ccb_xstrdup(version);
  // Serialize. A failed write is silent: the next build just probes.
  // Atomic publish: a reader never sees a torn file, and a store
  // over a corrupt file replaces it wholesale (same guarantee as
  // the cache publication in ccb_cache_save).
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_append(&s, "{\"version\":1,\"probes\":[");
  for (size_t i = 0; i < count; i++) {
    if (i != 0) {
      ccb_str_append(&s, ",");
    }
    ccb_str_append(&s, "{\"tool\":");
    ccb_json_escape(&s, entries[i].tool);
    ccb_str_append(&s, ",\"path\":");
    ccb_json_escape(&s, entries[i].path);
    ccb_str_appendf(&s, ",\"mtime_sec\":%lld,\"mtime_nsec\":%ld,\"size\":%lld,\"version\":",
      entries[i].sec, entries[i].nsec, entries[i].size);
    ccb_json_escape(&s, entries[i].version);
    ccb_str_append(&s, "}");
  }
  ccb_str_append(&s, "]}");
  (void)ccb_write_file_atomic(cpath, s.buf, s.len);
  ccb_str_free(&s);
  for (size_t i = 0; i < count; i++) {
    free(entries[i].tool);
    free(entries[i].path);
    free(entries[i].version);
  }
  free(entries);
  free(cpath);
}

// ---------- resolve: one helper per toolchain ----------

// SDK home: [sdk] home, then ANDROID_HOME, then ANDROID_SDK_ROOT,
// then ~/Android/Sdk. The only resolver step that aborts the
// whole resolve: without an SDK home nothing else can run.
static ccb_status resolve_sdk_home(const ccb_config *cfg, ccb_sdk *s, ccb_diag_list *diags) {
  const char *home = cfg->sdk_home;
  if (home == NULL) {
    home = getenv("ANDROID_HOME");
  }
  if (home == NULL) {
    home = getenv("ANDROID_SDK_ROOT");
  }
  char *default_home = NULL;
  if (home == NULL) {
    const char *h = getenv("HOME");
    if (h != NULL) {
      default_home = ccb_path_join(h, "Android/Sdk");
      home = default_home;
    }
  }
  if (home == NULL || !ccb_path_is_dir(home)) {
    ccb_sdk_diag(diags, "CCB-E2001", "Android SDK not found: set [sdk] home in ccb.toml or ANDROID_HOME");
    free(default_home);
    return CCB_ERR_TOOLCHAIN;
  }
  s->sdk_home = ccb_xstrdup(home);
  free(default_home);
  return CCB_OK;
}

// One build-tools binary: the SDK copy first, then a runnable copy
// on PATH for native tools. An override is already resolved (or
// already diagnosed) by the caller, never overwritten here.
static void resolve_build_tool(ccb_sdk *s, const char *tool, char **slot,
    char **source, const char *override, ccb_diag_list *diags) {
  if (override != NULL) {
    return;
  }
  char *p = ccb_path_join(s->build_tools_dir, tool);
  // Native tools only: aapt2 and zipalign are host binaries, so
  // an SDK copy can exist yet not run (x86-64 binary on Termux
  // aarch64). d8 and apksigner are Java and always run.
  int is_native = strcmp(tool, "aapt2") == 0 || strcmp(tool, "zipalign") == 0;
  const char *probe = strcmp(tool, "aapt2") == 0 ? "version" : NULL;
  if (access(p, X_OK) == 0 && (!is_native || ccb_sdk_tool_runnable(p, probe))) {
    *slot = p;
    return;
  }
  if (is_native) {
    // Fall back to a runnable copy on PATH (e.g. a Termux
    // package). Overrides never fall back: an explicit choice
    // that is broken fails instead.
    char *on_path = ccb_sdk_find_on_path(tool);
    if (on_path != NULL && ccb_sdk_tool_runnable(on_path, probe)) {
      *slot = on_path;
      if (source != NULL) {
        free(*source);
        *source = ccb_xstrdup("path");
      }
      free(p);
      return;
    }
    free(on_path);
  }
  if (access(p, X_OK) == 0) {
    ccb_sdk_diagf(diags, "CCB-E2009", "tool present but cannot run (wrong architecture?)", p);
  } else {
    ccb_sdk_diagf(diags, "CCB-E2009", "tool missing or not executable", p);
  }
  free(p);
}

// Resolve one tool override: [sdk] key first, then the env var.
// Returns the effective path (borrowed) and, via the out-params, the
// label for diagnostics ("[sdk] aapt2" / "CCB_AAPT2") and the source
// ("config" / "env" / "default").
static const char *resolve_tool_override(const char *cfg_value,
    const char *env_name, const char *cfg_label, const char **label_out,
    const char **source_out) {
  if (cfg_value != NULL) {
    *label_out = cfg_label;
    *source_out = "config";
    return cfg_value;
  }
  const char *env = ccb_nonempty_env(env_name);
  *label_out = env_name;
  *source_out = env != NULL ? "env" : "default";
  return env;
}

// Validate one override path into its slot (or diagnose it).
static void resolve_tool_override_path(const char *override,
    const char *label, char **slot, ccb_diag_list *diags) {
  if (override == NULL) {
    return;
  }
  if (access(override, X_OK) != 0) {
    ccb_sdk_diag_override(diags, label, override);
  } else {
    *slot = ccb_xstrdup(override);
  }
}

// Build-tools: aapt2/zipalign overrides first, then the default
// tools in the build-tools directory.
static void resolve_build_tools(const ccb_config *cfg, ccb_sdk *s, ccb_diag_list *diags) {
  s->build_tools_version = ccb_xstrdup(cfg->build_tools);
  s->build_tools_dir = ccb_path_join3(s->sdk_home, "build-tools", cfg->build_tools);
  // Tool overrides, highest precedence first: [sdk] key, then env var,
  // then the default SDK path. Overrides are resolved and validated
  // here, independent of the build-tools directory branch below, so a
  // broken override is reported even when build-tools is missing
  // (a CCB-E2002 must not mask it). An override path is used exactly
  // as given: a relative value is cwd-relative at invocation time.
  const char *aapt2_label = NULL;
  const char *aapt2_source = NULL;
  const char *aapt2_override = resolve_tool_override(cfg->aapt2_override,
    "CCB_AAPT2", "[sdk] aapt2", &aapt2_label, &aapt2_source);
  const char *zipalign_label = NULL;
  const char *zipalign_source = NULL;
  const char *zipalign_override = resolve_tool_override(cfg->zipalign_override,
    "CCB_ZIPALIGN", "[sdk] zipalign", &zipalign_label, &zipalign_source);
  s->aapt2_source = ccb_xstrdup(aapt2_source);
  s->zipalign_source = ccb_xstrdup(zipalign_source);
  resolve_tool_override_path(aapt2_override, aapt2_label, &s->aapt2, diags);
  resolve_tool_override_path(zipalign_override, zipalign_label, &s->zipalign, diags);
  if (!ccb_path_is_dir(s->build_tools_dir)) {
    ccb_sdk_diagf(diags, "CCB-E2002", "build-tools not installed", s->build_tools_dir);
    return;
  }
  resolve_build_tool(s, "aapt2", &s->aapt2, &s->aapt2_source, aapt2_override, diags);
  resolve_build_tool(s, "d8", &s->d8, NULL, NULL, diags);
  resolve_build_tool(s, "apksigner", &s->apksigner, NULL, NULL, diags);
  resolve_build_tool(s, "zipalign", &s->zipalign, &s->zipalign_source, zipalign_override, diags);
}

// "<sdk_home>/platforms/android-<level>/android.jar" (owned).
static char *platform_jar_path(const char *sdk_home, long level) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_appendf(&s, "%s/platforms/android-%ld/android.jar", sdk_home,
    level);
  return ccb_str_steal(&s);
}

// "android-<digits>" -> level; 0 when the name is not a platform dir.
static long platform_dir_level(const char *name) {
  const char *prefix = "android-";
  size_t n = strlen(prefix);
  if (strncmp(name, prefix, n) != 0) {
    return 0;
  }
  const char *digits = name + n;
  if (*digits == '\0') {
    return 0;
  }
  char *end = NULL;
  long level = strtol(digits, &end, 10);
  if (*end != '\0' || level <= 0) {
    return 0;
  }
  return level;
}

// Newest installed platform above min_level that ships android.jar,
// or 0 when none exists. A newer platform compiles the same code:
// its android.jar is a superset for javac/d8 purposes, and the jar
// path is fingerprinted, so a later exact install invalidates the
// cache. An older platform never satisfies a newer compile_sdk.
static long newest_platform_above(const char *sdk_home, long min_level) {
  char *dir = ccb_path_join(sdk_home, "platforms");
  DIR *d = opendir(dir);
  if (d == NULL) {
    free(dir);
    return 0;
  }
  long best = 0;
  struct dirent *e = NULL;
  while ((e = readdir(d)) != NULL) {
    long level = platform_dir_level(e->d_name);
    if (level <= min_level || level <= best) {
      continue;
    }
    char *plat = ccb_path_join(dir, e->d_name);
    char *jar = ccb_path_join(plat, "android.jar");
    if (ccb_path_exists(jar)) {
      best = level;
    }
    free(jar);
    free(plat);
  }
  closedir(d);
  free(dir);
  return best;
}

// Platform android.jar for the configured compile_sdk. A machine
// with only a newer platform (android-36 for a compile_sdk 35
// project) still resolves: the newest installed platform above
// compile_sdk is used and recorded in s->platform_sdk.
static void resolve_platform(const ccb_config *cfg, ccb_sdk *s, ccb_diag_list *diags) {
  s->android_jar = platform_jar_path(s->sdk_home, cfg->compile_sdk);
  if (ccb_path_exists(s->android_jar)) {
    s->platform_sdk = cfg->compile_sdk;
    return;
  }
  free(s->android_jar);
  s->android_jar = NULL;
  long level = newest_platform_above(s->sdk_home, cfg->compile_sdk);
  if (level == 0) {
    char *want = platform_jar_path(s->sdk_home, cfg->compile_sdk);
    ccb_sdk_diagf(diags, "CCB-E2003", "platform android.jar not found",
      want);
    free(want);
    return;
  }
  s->android_jar = platform_jar_path(s->sdk_home, level);
  s->platform_sdk = level;
}

// java major version, from the probe cache when the binary is
// unchanged, else by running java -version. Must be 17+.
static void resolve_java_version(const ccb_config *cfg, ccb_sdk *s, ccb_diag_list *diags) {
  char *cached = ccb_sdk_probe_cache_lookup(cfg->build_dir, "java", s->java);
  if (cached != NULL) {
    s->java_major = atoi(cached);
    free(cached);
    if (s->java_major < 17) {
      ccb_sdk_diag(diags, "CCB-E2005", "java must be 17 or newer");
    }
    return;
  }
  char *argv[] = { s->java, "-version", NULL };
  ccb_proc_result r;
  if (ccb_proc_run(argv, NULL, NULL, &r) == CCB_OK) {
    s->java_major = ccb_parse_java_major(r.err);
    if (s->java_major < 17) {
      ccb_sdk_diag(diags, "CCB-E2005", "java must be 17 or newer");
    }
    ccb_proc_result_free(&r);
  } else {
    ccb_sdk_diag(diags, "CCB-E2005", "could not run java -version");
  }
}

// java + javac: $JAVA_HOME/bin first, then PATH.
static void resolve_java(const ccb_config *cfg, ccb_sdk *s, ccb_diag_list *diags) {
  const char *java_home = getenv("JAVA_HOME");
  s->java = java_home_tool(java_home, "bin/java");
  if (s->java == NULL) {
    s->java = ccb_sdk_find_on_path("java");
  }
  if (s->java == NULL) {
    ccb_sdk_diag(diags, "CCB-E2005", "java not found: set JAVA_HOME or put java 17+ on PATH");
  } else {
    resolve_java_version(cfg, s, diags);
  }
  s->javac = java_home_tool(java_home, "bin/javac");
  if (s->javac == NULL) {
    s->javac = ccb_sdk_find_on_path("javac");
  }
  if (s->javac == NULL) {
    ccb_sdk_diag(diags, "CCB-E2005", "javac not found: set JAVA_HOME or put javac on PATH");
  }
}

// kotlinc from one home directory: <home>/bin/kotlinc, tolerating
// the unzip layout where the home points at the parent of the
// distribution's kotlinc/ directory. Leaves s->kotlinc NULL when
// neither layout has a runnable kotlinc.
static void resolve_kotlin_home(const char *kh, ccb_sdk *s) {
  if (kh == NULL || !ccb_path_is_dir(kh)) {
    return;
  }
  s->kotlin_home = ccb_xstrdup(kh);
  s->kotlinc = ccb_path_join3(kh, "bin", "kotlinc");
  if (access(s->kotlinc, X_OK) == 0) {
    return;
  }
  free(s->kotlinc);
  char *nested = ccb_path_join(kh, "kotlinc");
  s->kotlinc = ccb_path_join(nested, "bin/kotlinc");
  if (access(s->kotlinc, X_OK) == 0) {
    free(s->kotlin_home);
    s->kotlin_home = nested;
    return;
  }
  free(nested);
  s->kotlinc = NULL;
}

// kotlinc version, from the probe cache when the binary is
// unchanged, else by running kotlinc -version. Must be 2.x.
static void resolve_kotlin_version(const ccb_config *cfg, ccb_sdk *s, ccb_diag_list *diags) {
  char *cached = ccb_sdk_probe_cache_lookup(cfg->build_dir, "kotlinc", s->kotlinc);
  if (cached != NULL) {
    s->kotlin_version = cached;
    if (s->kotlin_version[0] != '2') {
      ccb_sdk_diag(diags, "CCB-E2006", "kotlinc must be 2.x");
    }
    return;
  }
  char *argv[] = { s->kotlinc, "-version", NULL };
  ccb_proc_result r;
  if (ccb_proc_run(argv, NULL, NULL, &r) == CCB_OK) {
    s->kotlin_version = ccb_sdk_parse_kotlin_version(r.err);
    if (s->kotlin_version == NULL || s->kotlin_version[0] != '2') {
      ccb_sdk_diag(diags, "CCB-E2006", "kotlinc must be 2.x");
    }
    ccb_proc_result_free(&r);
  } else {
    ccb_sdk_diag(diags, "CCB-E2004", "could not run kotlinc -version");
  }
}

// 1 when the project or any module/library has Kotlin sources.
static int config_has_kotlin(const ccb_config *cfg) {
  if (cfg->kotlin_dir != NULL) {
    return 1;
  }
  for (size_t i = 0; i < cfg->modules_count; i++) {
    if (cfg->modules[i].kotlin_dir != NULL) {
      return 1;
    }
  }
  for (size_t i = 0; i < cfg->libraries_count; i++) {
    if (cfg->libraries[i].kotlin_dir != NULL) {
      return 1;
    }
  }
  return 0;
}

// kotlinc found on PATH lives at <home>/bin/kotlinc: record the
// home so the stdlib resolves the same way as the KOTLIN_HOME path
// (ccb_dex_stdlib reads kotlin_home; without it a PATH kotlinc
// built an APK with no stdlib that crashed on launch). Only
// recorded when <home>/lib/kotlin-stdlib.jar is readable, so a
// stray kotlinc (wrapper script, symlink farm) never invents a
// home. The nested unzip layout is covered too: PATH holding
// <home>/kotlinc/bin strips to <home>/kotlinc, which holds lib/.
static void derive_kotlin_home_from_path(const char *kotlinc, ccb_sdk *s) {
  const char *suffix = "/bin/kotlinc";
  size_t klen = strlen(kotlinc);
  size_t slen = strlen(suffix);
  if (klen <= slen) {
    return;
  }
  if (strcmp(kotlinc + klen - slen, suffix) != 0) {
    return;
  }
  char *home = ccb_xstrndup(kotlinc, klen - slen);
  char *stdlib = ccb_path_join3(home, "lib", "kotlin-stdlib.jar");
  if (stdlib == NULL || access(stdlib, R_OK) != 0) {
    free(home);
    free(stdlib);
    return;
  }
  free(stdlib);
  free(s->kotlin_home);
  s->kotlin_home = home;
}

// kotlinc: [sdk] kotlin_home / KOTLIN_HOME, then PATH, then the
// setup-installed compiler under <sdk-home>/kotlinc. Only required
// when the project (or a library module) actually has Kotlin
// sources: Java-only projects must build without kotlinc installed.
// Without Kotlin, kotlin_version is "" (never NULL: the compile
// fingerprint and `ccb check` both read it unconditionally).
static void resolve_kotlin(const ccb_config *cfg, ccb_sdk *s, ccb_diag_list *diags) {
  if (!config_has_kotlin(cfg)) {
    s->kotlin_version = ccb_xstrdup("");
    return;
  }
  const char *kh = cfg->kotlin_home;
  if (kh == NULL) {
    kh = getenv("KOTLIN_HOME");
  }
  resolve_kotlin_home(kh, s);
  if (s->kotlinc == NULL) {
    s->kotlinc = ccb_sdk_find_on_path("kotlinc");
    if (s->kotlinc != NULL) {
      derive_kotlin_home_from_path(s->kotlinc, s);
    }
  }
  if (s->kotlinc == NULL && s->sdk_home != NULL) {
    // Setup-installed compiler: <sdk-home>/kotlinc. Last resort,
    // after explicit config, KOTLIN_HOME, and PATH.
    char *installed_home = ccb_path_join(s->sdk_home, "kotlinc");
    char *installed = ccb_path_join(installed_home, "bin/kotlinc");
    if (access(installed, X_OK) == 0) {
      s->kotlin_home = installed_home;
      s->kotlinc = installed;
    } else {
      free(installed_home);
      free(installed);
    }
  }
  if (s->kotlinc == NULL) {
    ccb_sdk_diag(diags, "CCB-E2004", "kotlinc not found: set [sdk] kotlin_home in ccb.toml or KOTLIN_HOME");
  } else {
    resolve_kotlin_version(cfg, s, diags);
  }
}

// r8: explicit [sdk] r8_jar wins; else the setup-managed copy at
// <sdk-home>/r8/r8.jar. Absent r8 is not a resolve failure: only
// release+minify builds need it, and the build reports that.
static void resolve_r8(const ccb_config *cfg, ccb_sdk *s) {
  if (cfg->r8_jar != NULL) {
    s->r8_jar = ccb_xstrdup(cfg->r8_jar);
    s->r8_source = ccb_xstrdup("config");
    return;
  }
  char *cand = ccb_path_join3(s->sdk_home, "r8", "r8.jar");
  if (ccb_path_exists(cand)) {
    s->r8_jar = cand;
    s->r8_source = ccb_xstrdup("sdk-home");
  } else {
    free(cand);
  }
}

// "Pkg.Revision = 27.0.12077973" (spaces around '='): parse the
// value, don't substring it.
static int ndk_revision_matches(const char *text, const char *version) {
  const char *m = strstr(text, "Pkg.Revision");
  if (m == NULL) {
    return 0;
  }
  const char *eq = strchr(m, '=');
  if (eq == NULL) {
    return 0;
  }
  eq++;
  while (*eq == ' ' || *eq == '\t') {
    eq++;
  }
  size_t vlen = 0;
  while (eq[vlen] != '\0' && eq[vlen] != '\n' && eq[vlen] != '\r' &&
      eq[vlen] != ' ' && eq[vlen] != '\t') {
    vlen++;
  }
  return strlen(version) == vlen && strncmp(eq, version, vlen) == 0;
}

// NDK, only when the project declares one.
static void resolve_ndk(const ccb_config *cfg, ccb_sdk *s, ccb_diag_list *diags) {
  if (!cfg->has_ndk) {
    return;
  }
  if (cfg->ndk_version == NULL) {
    ccb_sdk_diag(diags, "CCB-E2007", "ndk section present but sdk.ndk_version is not set");
    return;
  }
  s->ndk_home = ccb_path_join3(s->sdk_home, "ndk", cfg->ndk_version);
  if (!ccb_path_is_dir(s->ndk_home)) {
    ccb_sdk_diagf(diags, "CCB-E2007", "NDK not installed", s->ndk_home);
    return;
  }
  char *props = ccb_path_join(s->ndk_home, "source.properties");
  char *text = NULL;
  size_t len = 0;
  int rev_ok = 0;
  if (ccb_read_file(props, &text, &len) == CCB_OK) {
    rev_ok = ndk_revision_matches(text, cfg->ndk_version);
    free(text);
  }
  free(props);
  if (!rev_ok) {
    ccb_sdk_diagf(diags, "CCB-E2008", "NDK revision mismatch", s->ndk_home);
  }
  ccb_str clang;
  ccb_str_init(&clang);
  ccb_str_append(&clang, s->ndk_home);
  ccb_str_append(&clang, "/toolchains/llvm/prebuilt/");
  ccb_str_append(&clang, ccb_host_tag());
  ccb_str_append(&clang, "/bin/clang");
  s->ndk_clang = ccb_str_steal(&clang);
  if (access(s->ndk_clang, X_OK) != 0) {
    ccb_sdk_diagf(diags, "CCB-E2009", "NDK clang missing or not executable", s->ndk_clang);
  }
}

ccb_status ccb_sdk_resolve(const ccb_config *cfg, ccb_sdk **out, ccb_diag_list *diags) {
  *out = NULL;
  size_t diag_before = diags->count;
  ccb_sdk *s = ccb_xcalloc(1, sizeof(*s));
  if (resolve_sdk_home(cfg, s, diags) != CCB_OK) {
    ccb_sdk_free(s);
    return CCB_ERR_TOOLCHAIN;
  }
  resolve_build_tools(cfg, s, diags);
  resolve_platform(cfg, s, diags);
  resolve_java(cfg, s, diags);
  resolve_kotlin(cfg, s, diags);
  resolve_r8(cfg, s);
  resolve_ndk(cfg, s, diags);
  if (diags->count > diag_before) {
    ccb_sdk_free(s);
    return CCB_ERR_TOOLCHAIN;
  }
  *out = s;
  return CCB_OK;
}
