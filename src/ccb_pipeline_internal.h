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
  // Display names for resource-collision warnings ("app" never
  // appears here; declared AARs use their path, modules and path
  // libraries "module <name>" / "library <name>").
  ccb_strlist aar_res_names;
  ccb_strlist aar_res_zips;
  ccb_strlist aar_class_jars;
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
ccb_status ccb_build_module_at(ccb_pipe *p, ccb_module *m,
    const char *work_root, char *aar_path, const char *key,
    const char *kind, int do_register);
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
