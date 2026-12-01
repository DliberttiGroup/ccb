// ccb_pipeline_internal.h: shared internals for the ccb_pipeline.c split:
// file-local types, macros, and the helpers called across the split
// files. Not public API: only the split files include this header.
#ifndef CCB_PIPELINE_INTERNAL_H
#define CCB_PIPELINE_INTERNAL_H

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
#include "ccb_resolved.h"
#include "ccb_zip.h"
#include "ccb_bundle.h"
#include "ccb_dexcheck.h"
#include "ccb_daemon.h"
#include "ccb_pipeline.h"
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
  char **v;
  size_t n;
  size_t cap;
} ccb_strlist;

// Push takes ownership of s (NULL is stored as NULL: the merge
// lists use it for "manifest read from the zip").
void ccb_strlist_push(ccb_strlist *l, char *s);
void ccb_strlist_free(ccb_strlist *l);

// Forward: the pipe holds pending module results (defined below,
// after ccb_mod_artifact).
typedef struct ccb_mod_pending ccb_mod_pending;

typedef struct {
  const ccb_build_opts *opts;
  ccb_log log;
  ccb_diag_list *diags;
  // Validated, immutable config: what ccb.toml declares. Stage 0
  // must not append resolved artifacts to it (Step 7, audit D-2).
  ccb_config *cfg;
  // Resolved toolchain (ccb_sdk) and resolved dependencies
  // (ccb_resolved): runtime state, filled by stage 0 from the
  // config plus cache-only resolution. Steps read resolved lists
  // here, never from cfg.
  ccb_sdk *sdk;
  ccb_resolved resolved;
  ccb_cache *cache;
  int cache_dirty;
  // Directories.
  char *intermediates;
  char *gen_dir;
  char *classes_dir;
  char *dex_dir;
  char *aar_dir;
  char *out_dir;
  char *unsigned_apk;
  char *aligned_apk;
  char *linked_apk;
  char *linked_aab;
  char *unsigned_aab;
  // AAR-derived inputs. Parallel lists share an index where noted.
  ccb_strlist aar_res_dirs;
  // Number of head entries of aar_class_jars from declared AARs
  // (set by the deps step): the scoped module classpath reads only
  // this prefix, never a module jar registered later.
  size_t aar_declared_class_jars;
  // Display names for resource-collision warnings ("app" never
  // appears here; declared AARs use their path, modules and path
  // libraries "module <name>" / "library <name>").
  ccb_strlist aar_res_names;
  ccb_strlist aar_res_zips;
  ccb_strlist aar_class_jars;
  // Parallel to aar_class_jars: the AAR file each classes jar came
  // from (declared AAR path, or a built module/library AAR path).
  // The dex step hashes the AAR bytes for the per-AAR dex cache key.
  ccb_strlist aar_class_aars;
  ccb_strlist aar_packages;
  ccb_strlist aar_assets_dirs;
  ccb_strlist aar_jni_dirs;
  // AARs the manifest merge sees, in merge order: resolved AARs first
  // (existing order), then built library-module AARs in topological
  // order. Without modules this is exactly the resolved AAR list.
  // Parallel to merge_aar_paths: for a built module, the module
  // manifest source (the AAR manifest is a copy of it, so merge can
  // read it even in explain/dry-run mode before the AAR is built);
  // NULL for declared AARs (manifest read from the zip).
  ccb_strlist merge_aar_paths;
  ccb_strlist merge_aar_srcs;
  // Parallel to merge_aar_paths: display names for merge warnings
  // (declared AAR path, or "module <name>").
  ccb_strlist merge_aar_names;
  // Library-module work area: intermediates/modules/<name>/.
  char *modules_dir;
  // Path-library work area: intermediates/libraries/<name>/.
  char *libraries_dir;
  // Merged manifest (NULL when no AARs): what aapt2 link sees.
  char *merged_manifest;
  // Fingerprint of the merge inputs (app manifest + AAR manifests).
  char *merge_fp;
  // Step outcomes.
  int compile_will_run;
  int link_will_run;
  int code_will_run;
  int dex_will_run;
  int native_will_run;
  int package_will_run;
  int align_will_run;
  int sign_will_run;
  char *classes_fp;
  int steps_run;
  int steps_skipped;
  char *tool_fingerprint;
  // Inputs whose recorded hash differs from the previous build's
  // (or were never recorded), in first-seen order. Recorded by
  // ccb_fp_add_file; read by the last-build record. Empty on a
  // first build: cache_had_steps says whether a previous build
  // populated the cache at all.
  ccb_strlist changed_inputs;
  int cache_had_steps;
  // Completed module/library results awaiting the join: each task
  // returns its task-owned artifact + cache delta, and the driver
  // merges them at merge-manifest (artifacts + deltas) or after
  // execution (deltas only, when no join ran). One slot per
  // result, reserved by the driver before execution: path
  // libraries in declaration order, then modules in config order,
  // then the standalone library build (stage 6). A module task
  // writes only its own slot, so concurrent tasks never share a
  // write — and the drain still merges in topological order no
  // matter which task finished first. A slot stays zeroed when
  // its task failed or never ran; the drain skips it.
  ccb_mod_pending *mod_pending;
  size_t mod_pending_count; // next append index (push only)
  size_t mod_pending_cap; // reserved slots (drain/free bound)
} ccb_pipe;

typedef struct {
  char **v;
  size_t n;
  size_t cap;
  ccb_arena *ar;
} ccb_argv;

typedef struct {
  char **keys;
  char **vals;
  size_t count;
  size_t cap;
  // Where ccb_fp_add_file records a hashed file (stage 6): NULL
  // records it in the shared cache's files map (app steps, which
  // run alone), a delta records it in the task-owned delta
  // instead (module tasks, which may run concurrently — the
  // driver merges it at the join). The fingerprint itself is
  // unaffected either way: it is built from keys/vals only.
  ccb_cache_delta *file_delta;
} ccb_fp_builder;

typedef struct {
  ccb_pipe *p;
  ccb_module *m;
  char *work;
  char *aar_path;
  char *gen_dir;
  char *classes_dir;
  char *classes_jar;
  char *compiled;
  char *link_out;
  char *rtxt; // aapt2 --output-text-symbols file (R.txt source)
  int has_sources;
  int has_res_files;
} ccb_mod_ctx;

// One module's outputs, owned by the task that built it (Step 8):
// the AAR the task wrote plus the registration entries downstream
// steps read. A module task fills one of these from its own context
// and never touches the pipe's shared AAR lists; the driver merges
// it into the pipe (ccb_mod_register_artifact) in topological
// order, after the task completes. All strings owned; NULL when
// the module has no such entry (classes_jar is NULL for a
// resources-only module).
typedef struct {
  char *aar_path;
  char *classes_jar;
  char *manifest_src;
  char *display_name;
  char *res_dir;
  char *assets_dir;
  char *package;
} ccb_mod_artifact;

void ccb_mod_artifact_collect(ccb_mod_artifact *a, ccb_module *m,
    const ccb_mod_ctx *ctx, const char *kind);
void ccb_mod_artifact_free(ccb_mod_artifact *a);
// Merge one completed module's artifact into the pipe's shared AAR
// lists. Single-writer: called only by the driver thread, in
// topological order, never by a worker.
void ccb_mod_register_artifact(ccb_pipe *p,
    const ccb_mod_artifact *a);

// One completed module/library build, owned by its task until the
// driver merges it at the join (stage 6 (b)): the artifact the task
// wrote plus the step fingerprint it completed. has_artifact is 0
// for a standalone library build (do_register 0), which has a delta
// but nothing to register.
struct ccb_mod_pending {
  ccb_mod_artifact artifact;
  ccb_cache_delta delta;
  int has_artifact;
};

// True when the module has Kotlin or Java sources to compile: a
// resources-only module contributes no classes jar.
int ccb_mod_has_sources(const ccb_module *m);
// True when d is an upstream module of m: m depends on d directly,
// or on a module that depends on d (transitively). Config order is
// topological, so callers iterate config order and test each
// candidate: the result is in topological order.
int ccb_mod_is_upstream(ccb_pipe *p, ccb_module *m, ccb_module *d);
// The classes jars one module's compile observes, in classpath
// order: declared AAR jars (the head of the pipe list), path-library
// classes jars, and the transitive upstream modules' classes jars.
// Entries are owned strings; a jar that does not exist yet is still
// listed (the caller decides whether a missing jar fails or is
// skipped).
void ccb_mod_scoped_jars(ccb_pipe *p, ccb_module *m, ccb_strlist *out);
// Hold one completed module/library result for the join: moves the
// artifact and delta into the pending list (the caller's structs are
// zeroed, so it owns nothing after the call). Serialized paths only
// (the libraries/library steps, which run alone): the append
// reallocates, so a module task must not call this — it uses
// ccb_mod_pending_set on its reserved slot instead.
void ccb_mod_pending_push(ccb_pipe *p, ccb_mod_artifact *artifact,
    ccb_cache_delta *delta, int has_artifact);
// Reserve one pending slot per result the build can produce
// (stage 6): path libraries in declaration order, modules in
// config order, plus the standalone library build. Called by the
// driver before execution; slots are zeroed, so an unwritten slot
// drains as nothing. Count stays 0: push still appends from the
// head, and set writes slots past it.
void ccb_mod_pending_reserve(ccb_pipe *p);
// Write one completed module's result into its reserved slot
// (stage 6): slot of module m — path-library slots first, then
// modules in config order. The caller's structs are zeroed, as in
// push. A worker thread writes only its own slot, so no lock and
// no realloc are needed; the drain merges slots in order.
void ccb_mod_pending_set(ccb_pipe *p, ccb_module *m,
    ccb_mod_artifact *artifact, ccb_cache_delta *delta,
    int has_artifact);
// Merge every pending result, in slot (topological) order. Deltas
// publish into the shared cache; artifacts register in the pipe's
// AAR lists only when merge_artifacts is set — a failed build merges
// deltas so a retry resumes, but registers nothing: no later step
// reads the lists. Zeroed slots (a failed or unrun task) merge
// nothing. The list is empty afterwards.
void ccb_mod_drain_pending(ccb_pipe *p, int merge_artifacts);
// Free every pending result without merging (pipe teardown).
void ccb_mod_pending_free_all(ccb_pipe *p);

// One module's build plan (Step 7, audit D-4): the read-only
// fingerprint + run/skip decision, separate from execution
// (ccb_mod_run, writes outputs) and registration (ccb_mod_register_artifact,
// mutates the pipe's shared AAR lists). A future per-module graph
// task owns one plan; the plan carries no shared mutable state.
// The delta (Step 8) holds the step fingerprint the run completed:
// the driver merges it into the shared cache after the run
// succeeds, and discards it with the plan when the run fails, so a
// failed module never publishes a cache entry.
typedef struct {
  ccb_mod_ctx ctx;
  char *fp; // owned fingerprint, NULL when inputs unreadable
  int run; // 1 when the module must build
  ccb_cache_delta delta;
} ccb_mod_plan;

typedef struct {
  ccb_strlist kt;
  ccb_strlist java;
  ccb_strlist rjava;
  ccb_strlist up;
} ccb_mod_srcs;

typedef struct {
  char *res_dir;
  char *zip_path;
} ccb_res_target;

typedef struct {
  ccb_pipe *p;
  int is_aab;
  const char *pkg_key;
  const char *link_src;
  const char *pkg_out;
  const char *fmt_label;
  const char *asset_prefix;
  const char *so_prefix;
  ccb_strlist dex_files;
  ccb_strlist asset_paths;
  ccb_strlist asset_names;
  ccb_strlist so_paths;
  ccb_strlist so_names;
  int so_conflict;
  char *so_conflict_name;
} ccb_pkg_ctx;

void ccb_argv_push(ccb_argv *a, const char *s);
void ccb_argv_pushf(ccb_argv *a, const char *fmt, long num);
// Push every string in strs, in order.
void ccb_argv_push_all(ccb_argv *a, char **strs, size_t n);
void ccb_push_plugin_args(ccb_pipe *p, ccb_argv *av);
void ccb_fp_add(ccb_fp_builder *b, const char *key, const char *val);
void ccb_fp_addl(ccb_fp_builder *b, const char *key, long val);
void ccb_fp_free(ccb_fp_builder *b);
// Shared fingerprint key groups (Step 7, audit D3/R-2): the same
// logical inputs were listed inline in three places each, so a fix
// to one never reached the others. Each helper adds exactly the
// keys the callers added before, in the same order, so fingerprints
// are unchanged.
// aapt2 tool versions: compile-res, link, module.
void ccb_fp_add_aapt2_tools(ccb_pipe *p, ccb_fp_builder *b);
// Kotlin tool versions: compile-code, module.
void ccb_fp_add_kotlin_tools(ccb_pipe *p, ccb_fp_builder *b);
// Hash every jar in jars[0..count) into the fingerprint, in order.
// With skip_missing, a jar that does not exist yet contributes
// nothing (planning on a fresh tree); otherwise a missing jar fails
// the fingerprint (*failed set). A pre-set *failed short-circuits.
void ccb_fp_add_jars(ccb_pipe *p, ccb_fp_builder *b, int *failed,
    int skip_missing, char **jars, size_t count);
int ccb_fp_add_file(ccb_pipe *p, ccb_fp_builder *b, const char *path);
void ccb_fp_add_plugins(ccb_pipe *p, ccb_fp_builder *b,
    int *failed);
void ccb_pipe_diag(ccb_pipe *p, const char *code, const char *phase, const char *msg);
ccb_status ccb_run_tool(ccb_pipe *p, const char *phase, const char *code, char *const argv[],
    char *const env_extra[], const char *suggestion);
ccb_status ccb_run_kotlinc(ccb_pipe *p, char *const argv[],
    char *const env_extra[], const char *suggestion);
ccb_status ccb_step_deps(ccb_pipe *p, int *ran);
// Basename of an AAR path without its extension ("foo" for
// "dir/foo.aar"): the extraction directory name, shared by the deps
// scan/extraction and the module/AAR name-clash check.
char *ccb_aar_stem(const char *aar_path);
// True when the file at path starts with the given magic bytes.
// The validators for .class (CAFEBABE), .dex (dex magic + header),
// .so (ELF) and signed APK/AAB (ZIP) all read the same first bytes;
// a truncated or foreign file fails, so a skip never trusts it.
int ccb_file_has_magic(const char *path,
    const unsigned char *magic, size_t len);
char *ccb_aar_manifest_text(const char *aar_path, int *failed);
ccb_status ccb_step_merge_manifest(ccb_pipe *p);
ccb_module *ccb_pipe_module(ccb_pipe *p, const char *name);
ccb_status ccb_mod_definalize_r(const char *gen_dir);
int ccb_mod_fp_files(ccb_pipe *p, ccb_fp_builder *b, const char *dir,
    const char *ext);
size_t ccb_mod_file_count(const char *dir, const char *ext);
ccb_status ccb_mod_zip_tree(ccb_zip_writer *w, const char *dir,
    const char *prefix);
ccb_status ccb_mod_zip_tree_filtered(ccb_zip_writer *w, const char *dir,
    const char *prefix, int (*skip)(const char *path));
int ccb_mod_is_r_class(const char *path);
// Plan one module build: fingerprint + run/skip decision. Returns 0
// on success, -1 when inputs are unreadable (plan->fp NULL, run 1);
// the caller frees the plan either way.
int ccb_mod_plan_init(ccb_pipe *p, ccb_module *m,
    const char *work_root, char *aar_path, const char *key,
    ccb_mod_plan *plan);
void ccb_mod_plan_free(ccb_mod_plan *plan);
// One module build's outcome, reported by the task that ran it
// (stage 6 (c)): whether the module ran or skipped, and why it
// skipped. The driver aggregates steps_run / steps_skipped from
// these reports instead of reading a shared counter delta, so the
// report is correct no matter how many module tasks run at once.
// skip_reason is a borrowed string literal, NULL when the module
// ran. Set in every mode, including explain (the plan's decision)
// and dry-run. On failure ran is 1 (the build was attempted) and
// the caller ignores the report: a failed build counts nothing.
typedef struct {
  int ran;
  const char *skip_reason;
} ccb_mod_result;

// Build one module (or path library, or the standalone library
// project): plan, run or skip. work_root is the parent of the <name>
// work dir; aar_path NULL means <work>/<name>.aar. kind is "module"
// or "library" (display names, explain lines, cache stage).
// do_register 0 builds the AAR without collecting an artifact
// (standalone library). The run owns its outputs through the plan
// (work dir + delta); on success the task-owned artifact (when
// do_register and artifact_out is non-NULL) and delta (when delta_out
// is non-NULL) move to the caller, which holds them for the driver
// join — nothing is merged or registered here. On failure nothing is
// returned and the delta is discarded with the plan, so a failed
// module never publishes a cache entry. The outcome (when
// result_out is non-NULL) reports run/skip for the driver's
// counters; the run never touches the pipe's steps_run /
// steps_skipped itself, so overlapping tasks cannot miscount.
ccb_status ccb_build_module_at(ccb_pipe *p, ccb_module *m,
    const char *work_root, char *aar_path, const char *key,
    const char *kind, int do_register,
    ccb_mod_artifact *artifact_out, ccb_cache_delta *delta_out,
    ccb_mod_result *result_out);
ccb_status ccb_step_libraries(ccb_pipe *p);
char *ccb_library_aar_path(const ccb_config *cfg);
ccb_status ccb_step_library(ccb_pipe *p);
ccb_status ccb_step_compile_res(ccb_pipe *p);
ccb_status ccb_step_link(ccb_pipe *p);
char *ccb_java_home(ccb_pipe *p);
char **ccb_jvm_env(ccb_pipe *p, ccb_arena *ar);

// Shared compile providers (ccb_pipeline_compile.c): one argv
// builder + runner per compile operation, used by the app steps and
// the module builder alike (audit D1).
void ccb_aapt2_compile_argv(ccb_pipe *p, ccb_argv *av,
    const char *res_dir, const char *out_zip);
ccb_status ccb_aapt2_compile(ccb_pipe *p, const char *res_dir,
    const char *out_zip, const char *suggestion);
void ccb_aapt2_link_argv(ccb_pipe *p, ccb_argv *av, const char *out,
    const char *manifest, const char *gen_dir, const char *rtxt,
    int is_aab);
char *ccb_build_classpath(ccb_pipe *p);
// Module compile classpath, scoped to the module's upstream set
// (stage 6 (a)): android.jar, [deps] jars, declared AAR classes
// jars, path-library classes jars, and the transitive upstream
// modules' classes jars — in that order. An unrelated module's jar
// is never on it. Owned.
char *ccb_build_module_classpath(ccb_pipe *p, ccb_module *m);
void ccb_kotlinc_argv(ccb_pipe *p, ccb_argv *av, const char *out_dir,
    const char *cp, char **kt, size_t nkt, char **rjava, size_t nrjava,
    char **extra, size_t nextra, char **java, size_t njava);
ccb_status ccb_run_kotlinc_sources(ccb_pipe *p, ccb_arena *ar,
    char **env, const char *out_dir, const char *cp, char **kt,
    size_t nkt, char **rjava, size_t nrjava, char **extra,
    size_t nextra, char **java, size_t njava,
    const char *suggestion);
void ccb_javac_argv(ccb_pipe *p, ccb_argv *av, const char *out_dir,
    const char *cp, char **first, size_t nfirst, char **second,
    size_t nsecond);
ccb_status ccb_run_javac_sources(ccb_pipe *p, ccb_arena *ar,
    char **env, const char *out_dir, const char *cp, char **first,
    size_t nfirst, char **second, size_t nsecond,
    const char *suggestion);
ccb_status ccb_step_code(ccb_pipe *p);
int ccb_dex_has_stdlib(ccb_pipe *p);
// True when path is a whole dex file: dex magic plus a header
// file_size matching the file on disk. A truncated or foreign file
// fails, so it is re-dexed instead of fed to d8 or trusted by a skip.
int ccb_dex_file_valid(const char *path);
char *ccb_dex_stdlib(ccb_pipe *p);
long ccb_d8_heap_mb(uint64_t input_bytes);
uint64_t ccb_dex_input_bytes(ccb_pipe *p, const char *stdlib_input);
char *ccb_stdlib_dex_input(ccb_pipe *p, const char *stdlib);
// Cache key for a dexed AAR: fingerprint of the AAR file bytes,
// min-api, and build-tools version. NULL when the AAR cannot be
// hashed. Pure: unit tests call it directly.
char *ccb_aar_dex_key(const char *aar_path, long min_sdk,
  const char *build_tools);
// The d8 input for one AAR classes jar: the cached dex when one is
// valid (or can be made), else NULL to mean "use the jar". Never
// fails the build.
char *ccb_aar_dex_input(ccb_pipe *p, const char *aar_path,
  const char *classes_jar);
// Resolve every AAR classes jar to its d8 input (cached dex or
// jar). Appends owned strings; the caller frees the list.
void ccb_aar_dex_inputs(ccb_pipe *p, ccb_strlist *out);
ccb_status ccb_step_dex(ccb_pipe *p);
ccb_status ccb_step_dexcheck(ccb_pipe *p);
ccb_status ccb_step_native(ccb_pipe *p);
ccb_status ccb_step_cmake(ccb_pipe *p, const char *abi);
ccb_status ccb_step_package(ccb_pipe *p);
ccb_status ccb_step_package_aab(ccb_pipe *p);
ccb_status ccb_step_align(ccb_pipe *p);
ccb_status ccb_step_sign(ccb_pipe *p);
ccb_status ccb_step_verify(ccb_pipe *p);

#endif // CCB_PIPELINE_INTERNAL_H
