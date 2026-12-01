// ccb_pipeline_modules: library-module registry + path libraries.
// Split from ccb_pipeline.c.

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
#include <sys/stat.h>
#include <unistd.h>
#include "ccb_pipeline_internal.h"

// ---------- library modules ----------

// A library module is built into an intermediate AAR and then consumed
// through the existing AAR machinery: its manifest merges via the
// merge step, its res compiles at link, its classes dex, its assets
// package. The module step runs after deps (so declared AAR classes
// are on the library classpath) and before merge-manifest (so module
// manifests merge). Modules build in config topological order
// (dependencies first). A module task returns its task-owned artifact
// and cache delta; the driver merges both at the join
// (merge-manifest), in topological order — a module never reads the
// shared AAR lists, so its classpath and fingerprint come from its
// own upstream set, not from which modules finished before it.

// Find a module by name (config order is topological).
ccb_module *ccb_pipe_module(ccb_pipe *p, const char *name) {
  for (size_t i = 0; i < p->cfg->modules_count; i++) {
    if (strcmp(p->cfg->modules[i].name, name) == 0) {
      return &p->cfg->modules[i];
    }
  }
  return NULL;
}

int ccb_mod_has_sources(const ccb_module *m) {
  return ccb_mod_file_count(m->kotlin_dir, ".kt") > 0 ||
    ccb_mod_file_count(m->java_dir, ".java") > 0;
}

// True when module `from` (by index) reaches `target` through
// depends edges. seen guards against cycles (config load already
// rejects them, CCB-E1010).
static int ccb_mod_reaches(ccb_pipe *p, size_t from, size_t target,
    char *seen) {
  if (seen[from]) {
    return 0;
  }
  seen[from] = 1;
  ccb_module *m = &p->cfg->modules[from];
  for (size_t j = 0; j < m->depends_count; j++) {
    ccb_module *dep = ccb_pipe_module(p, m->depends[j]);
    if (dep == NULL) {
      continue;
    }
    size_t di = (size_t)(dep - p->cfg->modules);
    if (di == target) {
      return 1;
    }
    if (ccb_mod_reaches(p, di, target, seen)) {
      return 1;
    }
  }
  return 0;
}

int ccb_mod_is_upstream(ccb_pipe *p, ccb_module *m, ccb_module *d) {
  size_t mi = p->cfg->modules_count;
  size_t di = p->cfg->modules_count;
  for (size_t i = 0; i < p->cfg->modules_count; i++) {
    if (&p->cfg->modules[i] == m) {
      mi = i;
    }
    if (&p->cfg->modules[i] == d) {
      di = i;
    }
  }
  if (mi == p->cfg->modules_count || di == p->cfg->modules_count ||
      mi == di) {
    return 0;
  }
  char *seen = ccb_xcalloc(p->cfg->modules_count, 1);
  int found = ccb_mod_reaches(p, mi, di, seen);
  free(seen);
  return found;
}

void ccb_mod_scoped_jars(ccb_pipe *p, ccb_module *m, ccb_strlist *out) {
  for (size_t i = 0; i < p->aar_declared_class_jars; i++) {
    ccb_strlist_push(out, ccb_xstrdup(p->aar_class_jars.v[i]));
  }
  for (size_t i = 0; i < p->cfg->libraries_count; i++) {
    ccb_module *lib = &p->cfg->libraries[i];
    if (lib == m || lib->is_file || !ccb_mod_has_sources(lib)) {
      continue;
    }
    ccb_strlist_push(out,
      ccb_path_join3(p->libraries_dir, lib->name, "classes.jar"));
  }
  for (size_t i = 0; i < p->cfg->modules_count; i++) {
    ccb_module *d = &p->cfg->modules[i];
    if (!ccb_mod_is_upstream(p, m, d) || !ccb_mod_has_sources(d)) {
      continue;
    }
    ccb_strlist_push(out,
      ccb_path_join3(p->modules_dir, d->name, "classes.jar"));
  }
}

void ccb_mod_pending_push(ccb_pipe *p, ccb_mod_artifact *artifact,
    ccb_cache_delta *delta, int has_artifact) {
  if (p->mod_pending_count == p->mod_pending_cap) {
    size_t ncap = p->mod_pending_cap == 0 ? 4 : p->mod_pending_cap * 2;
    size_t old_cap = p->mod_pending_cap;
    p->mod_pending = ccb_xrealloc(p->mod_pending,
      ncap * sizeof(*p->mod_pending));
    // New slots are zeroed: the drain iterates every reserved
    // slot and must see unwritten ones as empty, never garbage.
    memset(&p->mod_pending[old_cap], 0,
      (ncap - old_cap) * sizeof(*p->mod_pending));
    p->mod_pending_cap = ncap;
  }
  ccb_mod_pending *r = &p->mod_pending[p->mod_pending_count++];
  r->artifact = *artifact;
  r->delta = *delta;
  r->has_artifact = has_artifact;
  memset(artifact, 0, sizeof(*artifact));
  memset(delta, 0, sizeof(*delta));
}

// Slots the serialized libraries step pushes: one per path
// library that builds (a built .aar file needs no build and
// pushes nothing). Module slots start after these.
static size_t ccb_mod_lib_slots(ccb_pipe *p) {
  size_t n = 0;
  for (size_t i = 0; i < p->cfg->libraries_count; i++) {
    if (!p->cfg->libraries[i].is_file) {
      n++;
    }
  }
  return n;
}

void ccb_mod_pending_reserve(ccb_pipe *p) {
  // One slot per result: path libraries, modules, and the
  // standalone library build (whose step pushes one entry with
  // no artifact). Zeroed, so an unwritten slot drains as nothing.
  // Called once per build, on a fresh pipe.
  size_t total = ccb_mod_lib_slots(p) + p->cfg->modules_count + 1;
  p->mod_pending = ccb_xcalloc(total, sizeof(*p->mod_pending));
  p->mod_pending_cap = total;
  p->mod_pending_count = 0;
}

void ccb_mod_pending_set(ccb_pipe *p, ccb_module *m,
    ccb_mod_artifact *artifact, ccb_cache_delta *delta,
    int has_artifact) {
  size_t idx = ccb_mod_lib_slots(p);
  int found = 0;
  for (size_t i = 0; i < p->cfg->modules_count; i++) {
    if (&p->cfg->modules[i] == m || strcmp(p->cfg->modules[i].name,
        m->name) == 0) {
      idx += i;
      found = 1;
      break;
    }
  }
  if (!found) {
    // Not a configured module: drop the result rather than
    // overwrite another slot. Unreachable from the module task,
    // which looks its module up in the config.
    ccb_mod_artifact_free(artifact);
    ccb_cache_delta_free(delta);
    return;
  }
  ccb_mod_pending *r = &p->mod_pending[idx];
  r->artifact = *artifact;
  r->delta = *delta;
  r->has_artifact = has_artifact;
  memset(artifact, 0, sizeof(*artifact));
  memset(delta, 0, sizeof(*delta));
}

void ccb_mod_pending_free_all(ccb_pipe *p) {
  // Every reserved slot, not just the pushed prefix: module
  // tasks write slots past the push count, and a zeroed slot
  // frees as nothing.
  for (size_t i = 0; i < p->mod_pending_cap; i++) {
    ccb_mod_artifact_free(&p->mod_pending[i].artifact);
    ccb_cache_delta_free(&p->mod_pending[i].delta);
  }
  free(p->mod_pending);
  p->mod_pending = NULL;
  p->mod_pending_count = 0;
  p->mod_pending_cap = 0;
}

void ccb_mod_drain_pending(ccb_pipe *p, int merge_artifacts) {
  for (size_t i = 0; i < p->mod_pending_cap; i++) {
    ccb_mod_pending *r = &p->mod_pending[i];
    if (r->delta.steps.count > 0) {
      ccb_cache_delta_merge(p->cache, &r->delta);
      p->cache_dirty = 1;
    }
    if (merge_artifacts && r->has_artifact) {
      ccb_mod_register_artifact(p, &r->artifact);
    }
  }
  ccb_mod_pending_free_all(p);
}

// Rewrite generated R.java files so fields are non-final: a library's
// R fields must resolve at runtime against the app's R class, because
// the app link assigns fresh resource IDs and kotlinc would otherwise
// inline the library-link-time constants. Only field declarations
// match ("public static final int " / "public static final int[]");
// class declarations ("public static final class") are untouched.
static void ccb_definalize_text(char *text) {
  static const char needle[] = "public static final int";
  size_t nlen = strlen(needle);
  char *r = text;
  char *w = text;
  while (*r != '\0') {
    if (strncmp(r, needle, nlen) == 0 &&
        (r[nlen] == ' ' || (r[nlen] == '[' && r[nlen + 1] == ']'))) {
      memcpy(w, "public static int", 17);
      w += 17;
      r += nlen;
    } else {
      *w++ = *r++;
    }
  }
  *w = '\0';
}

ccb_status ccb_mod_definalize_r(const char *gen_dir) {
  char **files = NULL;
  size_t nfiles = 0;
  if (ccb_collect_files(gen_dir, ".java", &files, &nfiles) != CCB_OK) {
    return CCB_ERR_BUILD;
  }
  for (size_t i = 0; i < nfiles; i++) {
    char *text = NULL;
    size_t len = 0;
    if (ccb_read_file(files[i], &text, &len) != CCB_OK) {
      ccb_free_str_array(files, nfiles);
      return CCB_ERR_BUILD;
    }
    ccb_definalize_text(text);
    if (ccb_write_file(files[i], text, strlen(text)) != CCB_OK) {
      free(text);
      ccb_free_str_array(files, nfiles);
      return CCB_ERR_BUILD;
    }
    free(text);
  }
  ccb_free_str_array(files, nfiles);
  return CCB_OK;
}

// Hash every collected file under dir into the fingerprint. Returns 0
// on success, -1 on read failure. A missing dir contributes nothing.
int ccb_mod_fp_files(ccb_pipe *p, ccb_fp_builder *b, const char *dir,
    const char *ext) {
  char **files = NULL;
  size_t nfiles = 0;
  if (ccb_collect_files(dir, ext, &files, &nfiles) != CCB_OK) {
    return -1;
  }
  int bad = 0;
  for (size_t i = 0; i < nfiles; i++) {
    if (ccb_fp_add_file(p, b, files[i]) != 0) {
      bad = 1;
      break;
    }
  }
  ccb_free_str_array(files, nfiles);
  return bad ? -1 : 0;
}

// Count collected files under dir (0 when the dir is missing).
size_t ccb_mod_file_count(const char *dir, const char *ext) {
  char **files = NULL;
  size_t nfiles = 0;
  if (ccb_collect_files(dir, ext, &files, &nfiles) != CCB_OK) {
    return 0;
  }
  ccb_free_str_array(files, nfiles);
  return nfiles;
}

// Add every file under dir to the zip writer as <prefix>/<relpath>,
// skipping files for which skip returns true (NULL skips nothing).
// Files come sorted from ccb_collect_files, so the archive is
// deterministic. An empty prefix adds bare relative paths.
ccb_status ccb_mod_zip_tree_filtered(ccb_zip_writer *w, const char *dir,
    const char *prefix, int (*skip)(const char *path)) {
  char **files = NULL;
  size_t nfiles = 0;
  if (ccb_collect_files(dir, NULL, &files, &nfiles) != CCB_OK) {
    return CCB_ERR_BUILD;
  }
  ccb_status rc = CCB_OK;
  size_t plen = strlen(dir);
  for (size_t i = 0; i < nfiles; i++) {
    if (skip != NULL && skip(files[i])) {
      continue;
    }
    const char *rel = files[i] + plen + 1;
    char *arc = prefix[0] == '\0' ? ccb_xstrdup(rel) : ccb_path_join(prefix, rel);
    if (ccb_zip_writer_add_file(w, arc, files[i]) != CCB_OK) {
      free(arc);
      rc = CCB_ERR_BUILD;
      break;
    }
    free(arc);
  }
  ccb_free_str_array(files, nfiles);
  return rc;
}

ccb_status ccb_mod_zip_tree(ccb_zip_writer *w, const char *dir,
    const char *prefix) {
  return ccb_mod_zip_tree_filtered(w, dir, prefix, NULL);
}

// Basename of a .class file: R classes (R.class, R$*.class) must never
// reach the dex input, because the app link generates the real R class
// for the module package and d8 rejects the duplicate.
int ccb_mod_is_r_class(const char *path) {
  const char *base = strrchr(path, '/');
  base = base == NULL ? path : base + 1;
  if (strcmp(base, "R.class") == 0) {
    return 1;
  }
  return strncmp(base, "R$", 2) == 0;
}

// Fill a task-owned artifact from a module build's context. No
// pipe state is touched: the artifact is the task's own output, and
// the driver merges it later (ccb_mod_register_artifact).
// classes_jar is NULL for a resources-only module (no classes to
// contribute); res/assets are NULL when the module has none.
void ccb_mod_artifact_collect(ccb_mod_artifact *a, ccb_module *m,
    const ccb_mod_ctx *ctx, const char *kind) {
  memset(a, 0, sizeof(*a));
  a->aar_path = ccb_xstrdup(ctx->aar_path);
  a->classes_jar = ctx->has_sources ? ccb_xstrdup(ctx->classes_jar) : NULL;
  a->manifest_src = ccb_xstrdup(m->manifest);
  ccb_str disp;
  ccb_str_init(&disp);
  ccb_str_append(&disp, kind);
  ccb_str_append_c(&disp, ' ');
  ccb_str_append(&disp, m->name);
  a->display_name = ccb_str_steal(&disp);
  a->res_dir = m->res != NULL ? ccb_xstrdup(m->res) : NULL;
  a->assets_dir = m->assets != NULL ? ccb_xstrdup(m->assets) : NULL;
  a->package = ccb_xstrdup(m->package);
}

void ccb_mod_artifact_free(ccb_mod_artifact *a) {
  if (a == NULL) {
    return;
  }
  free(a->aar_path);
  free(a->classes_jar);
  free(a->manifest_src);
  free(a->display_name);
  free(a->res_dir);
  free(a->assets_dir);
  free(a->package);
  memset(a, 0, sizeof(*a));
}

// Register a module's outputs in the AAR machinery. Runs in every mode
// (explain, dry-run, real): downstream steps plan from these lists.
// classes.jar is registered only when the module has real sources;
// a resources-only module contributes no classes. kind is "module"
// for [modules.<name>] and "library" for [deps.library.<name>].
// Single-writer: only the driver thread calls this, in topological
// order, after the owning task completed.
void ccb_mod_register_artifact(ccb_pipe *p,
    const ccb_mod_artifact *a) {
  ccb_strlist_push(&p->merge_aar_paths, ccb_xstrdup(a->aar_path));
  ccb_strlist_push(&p->merge_aar_srcs, ccb_xstrdup(a->manifest_src));
  ccb_strlist_push(&p->merge_aar_names, ccb_xstrdup(a->display_name));
  if (a->classes_jar != NULL) {
    ccb_strlist_push(&p->aar_class_jars, ccb_xstrdup(a->classes_jar));
    ccb_strlist_push(&p->aar_class_aars, ccb_xstrdup(a->aar_path));
  }
  if (a->res_dir != NULL) {
    ccb_strlist_push(&p->aar_res_dirs, ccb_xstrdup(a->res_dir));
    ccb_strlist_push(&p->aar_res_names, ccb_xstrdup(a->display_name));
  }
  if (a->assets_dir != NULL) {
    ccb_strlist_push(&p->aar_assets_dirs, ccb_xstrdup(a->assets_dir));
  }
  ccb_strlist_push(&p->aar_packages, ccb_xstrdup(a->package));
}

// ---------- path libraries ----------

// Build each [deps.library.<name>] project into
// intermediates/libraries/<name>/<name>.aar and register it in the
// AAR machinery, in declaration order. A built .aar path needs no
// build: stage 0 already appended it to the declared AARs.
ccb_status ccb_step_libraries(ccb_pipe *p) {
  if (p->cfg->libraries_count == 0) {
    if (p->opts->explain) {
      printf("libraries: skip (no path libraries)\n");
    }
    return CCB_OK;
  }
  for (size_t i = 0; i < p->cfg->libraries_count; i++) {
    ccb_module *m = &p->cfg->libraries[i];
    if (m->is_file) {
      continue;
    }
    ccb_str key;
    ccb_str_init(&key);
    ccb_str_append(&key, "library-");
    ccb_str_append(&key, m->name);
    ccb_mod_artifact artifact;
    ccb_cache_delta delta;
    memset(&artifact, 0, sizeof(artifact));
    memset(&delta, 0, sizeof(delta));
    ccb_mod_result res;
    memset(&res, 0, sizeof(res));
    ccb_status rc = ccb_build_module_at(p, m, p->libraries_dir, NULL,
      key.buf, "library", 1, &artifact, &delta, &res);
    ccb_str_free(&key);
    if (rc != CCB_OK) {
      ccb_mod_artifact_free(&artifact);
      ccb_cache_delta_free(&delta);
      return rc;
    }
    // The libraries step is the driver for its own loop: count
    // from the task's own report (stage 6 (c)), as the module
    // task does, and hold the result for the join, in declaration
    // order.
    if (res.ran) {
      p->steps_run++;
    } else {
      p->steps_skipped++;
    }
    ccb_mod_pending_push(p, &artifact, &delta, 1);
  }
  return CCB_OK;
}

// Output AAR of a library project: build/<name>-<version>.aar.
char *ccb_library_aar_path(const ccb_config *cfg) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_append(&s, cfg->build_dir);
  ccb_str_append_c(&s, '/');
  ccb_str_append(&s, cfg->name);
  ccb_str_append_c(&s, '-');
  ccb_str_append(&s, cfg->version);
  ccb_str_append(&s, ".aar");
  return ccb_str_steal(&s);
}

// Build this project as a library: one module synthesized from the
// project config, no merge/link/dex/package. The AAR lands at
// build/<name>-<version>.aar.
ccb_status ccb_step_library(ccb_pipe *p) {
  ccb_config *cfg = p->cfg;
  ccb_module m;
  memset(&m, 0, sizeof(m));
  m.name = cfg->name;
  m.dir = cfg->project_root;
  m.manifest = cfg->manifest;
  m.res = cfg->res;
  m.assets = cfg->assets;
  m.kotlin_dir = cfg->kotlin_dir;
  m.java_dir = cfg->java_dir;
  m.package = cfg->package;
  char *aar_path = ccb_library_aar_path(cfg);
  // aar_path ownership moves into the module context. No join exists
  // in a library graph, so the result waits in the pending list and
  // the driver drains its delta after execution.
  ccb_mod_artifact artifact;
  ccb_cache_delta delta;
  memset(&artifact, 0, sizeof(artifact));
  memset(&delta, 0, sizeof(delta));
  ccb_mod_result res;
  memset(&res, 0, sizeof(res));
  ccb_status rc = ccb_build_module_at(p, &m, p->libraries_dir, aar_path,
    "library", "library", 0, NULL, &delta, &res);
  if (rc != CCB_OK) {
    ccb_cache_delta_free(&delta);
    return rc;
  }
  if (res.ran) {
    p->steps_run++;
  } else {
    p->steps_skipped++;
  }
  ccb_mod_pending_push(p, &artifact, &delta, 0);
  return CCB_OK;
}
