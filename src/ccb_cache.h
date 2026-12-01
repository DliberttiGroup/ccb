// ccb_cache: the incremental-build manifest (build/ccb-cache.json).
// A missing or corrupt cache is not an error: it just means "rebuild
// everything". Granularity is per pipeline STEP (see docs): when a
// step's inputs are unchanged its outputs are reused wholesale; when
// any input changes the whole step re-runs. Tool upgrades change the
// tool fingerprint and invalidate everything.
#ifndef CCB_CACHE_H
#define CCB_CACHE_H

#include "ccb_common.h"

// A string map: parallel key/value arrays, linear lookup. Caches are
// small (tens of entries); a hash table would cost more than it saves.
typedef struct {
  char **keys;
  char **vals;
  size_t count;
  size_t cap;
} ccb_strmap;

typedef struct {
  char *tool_fingerprint;
  ccb_strmap steps;
  ccb_strmap files;
} ccb_cache;

// Missing or unreadable files yield an empty cache with CCB_OK.
ccb_status ccb_cache_load(const char *path, ccb_cache **out);
// Saves atomically (temp file + rename): an interrupted save never
// leaves a torn cache behind. Entries are written sorted by key, so
// the file is byte-identical for equivalent caches regardless of the
// order steps were recorded in (see docs/reproducibility.md).
ccb_status ccb_cache_save(const ccb_cache *cache, const char *path);
void ccb_cache_free(ccb_cache *cache);
const char *ccb_cache_step_fp(const ccb_cache *c, const char *step);
void ccb_cache_set_step(ccb_cache *c, const char *step, const char *fp);
const char *ccb_cache_file_hash(const ccb_cache *c, const char *relpath);
void ccb_cache_set_file(ccb_cache *c, const char *relpath, const char *hash);
// SHA-256 hex of a file's contents; NULL on read failure.
char *ccb_cache_hash_file(const char *path);
// Fingerprint of key/value pairs: sha256 over "key=value\n" lines.
char *ccb_cache_fingerprint(const char **keys, const char **values, size_t count);

// Per-task cache delta (Step 8): the step fingerprints one task
// completed, owned by that task until it is merged. A task never
// writes the shared cache itself: fingerprinting/planning runs
// single-threaded before any worker starts, and the driver merges
// each completed task's delta into the cache (ccb_cache_delta_merge)
// from the single publishing thread, after the task's outputs
// exist. A failed task's delta is discarded with the task, so a
// failed step's fingerprint is never published; the cache file
// itself is published once per build, atomically, by
// ccb_cache_save (temp file + rename) from that same thread.
//
// The delta also carries the file hashes the task's fingerprint
// recorded (stage 6): ccb_fp_add_file hashes a file into the
// fingerprint and records it in the cache's files map, and that
// map write is shared-state mutation from task context — two
// module tasks fingerprinting at once would race on the map's
// grow. A module task records its file hashes in its own delta
// instead (ccb_fp_builder.file_delta); the driver merges them
// with the step fingerprints at the join, so the files map keeps
// the same entries, published by the same single writer. A
// skipped module's files still land (its delta merges); a failed
// module's never do — the same rule as its step fingerprint.
typedef struct {
  ccb_strmap steps;
  ccb_strmap files;
} ccb_cache_delta;

void ccb_cache_delta_init(ccb_cache_delta *d);
void ccb_cache_delta_free(ccb_cache_delta *d);
void ccb_cache_delta_set_step(ccb_cache_delta *d, const char *step,
  const char *fp);
void ccb_cache_delta_set_file(ccb_cache_delta *d, const char *relpath,
  const char *hash);
void ccb_cache_delta_merge(ccb_cache *c, const ccb_cache_delta *d);

#endif
