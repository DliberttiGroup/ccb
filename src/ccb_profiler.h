// ccb_profiler: build profiler + explainer (Phase E).
// Reads the per-task timings the graph executor already records,
// the cache manifest, and the last-build record a build writes;
// formats the answers. It never runs a build and never touches
// the network. The only file it writes is the last-build record
// itself (ccb_last_build_save, called by the pipeline).
#ifndef CCB_PROFILER_H
#define CCB_PROFILER_H

#include "ccb_common.h"
#include "ccb_graph.h"
#include "ccb_str.h"

// One task's profile row. classpath_bytes/entries are -1 for tasks
// that do not compile (only compile-code and module-<name> have a
// compile classpath); duration_ms is -1 for a task that never ran.
typedef struct {
  const char *id; // borrowed
  long duration_ms;
  int skipped;
  long classpath_bytes;
  long classpath_entries;
} ccb_profile_row;

// Sum of durations >= 0. The denominator of every share.
long ccb_profile_total_ms(const ccb_profile_row *rows, size_t n);

// Human table, tasks sorted by duration descending, with share of
// total and (for compile tasks) classpath size. Plan order in, table
// out; rows are never reordered by the caller.
void ccb_profile_render_human(const ccb_profile_row *rows, size_t n,
  ccb_str *out);
// JSON array, one object per task in plan order:
// {"id","duration_ms","skipped","share_pct","classpath_bytes",
// "classpath_entries"}. share_pct is null when the total is 0 or
// the task never ran; the classpath fields are null for non-compile
// tasks.
void ccb_profile_render_json(const ccb_profile_row *rows, size_t n,
  ccb_str *out);

// Size of a ':'-separated classpath: total bytes of the entries
// that exist on disk, and how many entries that is. A missing entry
// (an AAR not built yet) is skipped, not an error. NULL cp is 0/0.
void ccb_classpath_size(const char *cp, long *bytes_out,
  long *entries_out);

// ---------- last-build record ----------

// One task of the last build, as recorded in
// build/ccb-last-build.json. Written by the pipeline at the end of
// every real build (success or failure), read by `ccb explain`.
typedef struct {
  char *id;
  char *state; // "done", "failed", "cancelled", ...
  long duration_ms; // -1 when never run
  int skipped;
  char *skip_reason; // NULL when the task ran or logged no reason
} ccb_last_task;

typedef struct {
  ccb_last_task *tasks;
  size_t ntasks;
  // Inputs whose recorded hash differs from the previous build (or
  // were never recorded before), project-root-relative when the
  // input is under the project. Empty on a first build: with no
  // previous cache there is nothing to differ against.
  char **changed_files;
  size_t n_changed;
  long steps_run;
  long steps_skipped;
  int up_to_date;
  int aab;
} ccb_last_build;

// Write the record atomically. task_summary_json is the graph's
// summary array, embedded verbatim. Returns CCB_ERR_IO on failure;
// a failed save must never fail the build that called it.
ccb_status ccb_last_build_save(const char *path,
  const char *task_summary_json, const char **changed_files,
  size_t n_changed, long steps_run, long steps_skipped,
  int up_to_date, int aab);
// Load the record. Returns CCB_ERR_IO when the file is missing,
// unreadable, or not a build_summary object.
ccb_status ccb_last_build_load(const char *path,
  ccb_last_build **out);
void ccb_last_build_free(ccb_last_build *b);
const ccb_last_task *ccb_last_build_find(const ccb_last_build *b,
  const char *id);

// ---------- explain evidence ----------

// Changed inputs of a task: declared SOURCE inputs of t whose name
// equals a changed file, or names a directory the changed file is
// under (compile-code declares the kotlin/java directories, not
// each file). Names are returned as recorded in `changed`, in
// changed-file order, deduplicated. Free with ccb_free_str_array.
// project_root resolves relative names on either side.
char **ccb_explain_changed_inputs(const ccb_task *t,
  const char *project_root, const char **changed,
  size_t n_changed, size_t *out_count);

// Cache step key for a task id, or NULL when the task has no single
// key: "config" (stage 0, uncached), "dexcheck" (always runs),
// "libraries" (one "library-<name>" key per library), "native"
// (one "native-<abi>" key per ABI). AAB builds suffix link, sign,
// and verify with "-aab". "module-<name>" keys are the id itself.
// buf must hold at least 64 bytes.
const char *ccb_profiler_step_key(const char *task_id, int aab,
  char *buf, size_t n);

// Declared SOURCE inputs of the graph that name a file: the file
// itself, or a directory it sits under. Returns malloc'd array of
// strdup'd input names, in graph order, deduplicated. Free with
// ccb_free_str_array. `file` is absolute; inputs are compared as
// recorded (project files are recorded absolute).
char **ccb_profiler_inputs_for_file(const ccb_graph *g,
  const char *file, size_t *out_count);

// ---------- bench ----------

// Find benchmarks/bench-builds.sh: first <exe-dir>/../benchmarks/
// (the running binary lives in build/), then upward from cwd.
// Returns a malloc'd path, or NULL when no checkout holds it.
char *ccb_bench_script_path(const char *exe_path, const char *cwd);

#endif
