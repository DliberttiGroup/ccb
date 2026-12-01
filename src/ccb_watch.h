// ccb_watch: change detection for the analysis core, no UI. The
// watch loop (Phase D `ccb watch`) and the LSP server consume this
// API; it reports changed paths only, never repaints anything.
//
// Watched set, mirroring an_project_load's file enumeration exactly:
// every file under the flow directory (recursive, sorted, any
// extension — note an_project_load parses only *.kt from the flow
// dir, but the watch set is deliberately wider: any flow-dir file
// may become a screen), and the ccb.toml file itself. Directory
// entries are never snapshot entries: a new or deleted file is
// detected because the rescan's file list differs from the previous
// snapshot's.
//
// Path resolution mirrors the analysis core: the flow dir is the
// conventional <project>/flow directory (see an_flow_dir), already
// absolute when it comes from the config's project root. This module
// accepts either form: an absolute flow/toml path is used as-is, a
// relative one is resolved against config_dir (the directory
// containing ccb.toml). Paths are never resolved against the process
// working directory blindly. When config_dir is NULL it is derived
// from toml_path's directory; when both are NULL, relative inputs
// are used as given.
//
// A missing flow directory is NOT an error: it contributes nothing
// to the snapshot, matching analysis's tolerant load. A snapshot is
// therefore always returned on success, possibly empty.
//
// Change detection is by (path, mtime seconds, mtime nanoseconds, size).
// Documented limitation: a file rewritten with byte-identical size and
// an mtime restored to its previous value (e.g. touch -r) is invisible
// to the snapshot diff, by design — content hashing is out of scope
// for a wakeup mechanism; the render loop re-renders from disk anyway
// whenever the diff fires.
//
// inotify is a wakeup, never the source of truth: ccb_watch_wait rescans
// and diffs on every outcome (event, timeout, or poll slice), and the
// CLI loop re-renders from the rescan, not from the raw event stream.
// New files appearing later are picked up by that rescan even if their
// inotify file watch was never installed.
//
// Ownership: snapshots and contexts are malloc'd and owned by the
// caller; free them with ccb_watch_snapshot_free / ccb_watch_end. The
// debounce struct is a plain value owned by the caller. The signal flag
// is the one global mutable state in this module (the §9 exception the
// task allows): the handlers only set it, never do I/O or exit.
#ifndef CCB_WATCH_H
#define CCB_WATCH_H

#include "ccb_common.h"
#include <signal.h>

// Opaque snapshot: a sorted list of (path, mtime, size) entries for
// every watched file at take time. Malloc'd; free with
// ccb_watch_snapshot_free. A NULL snapshot pointer is treated as an
// empty snapshot by ccb_watch_snapshot_changed.
typedef struct ccb_watch_snapshot ccb_watch_snapshot;

// Take a snapshot of the watched set. flow_dir may be NULL
// (absent section); toml_path is the discovered ccb.toml path (may
// be NULL, in which case no toml entry is recorded). Returns CCB_OK
// with an (possibly empty) snapshot in *out; CCB_ERR_USAGE when out
// is NULL. A missing flow directory and a missing toml file are not
// errors.
ccb_status ccb_watch_snapshot_take(const char *config_dir,
  const char *flow_dir, const char *toml_path,
  ccb_watch_snapshot **out);
void ccb_watch_snapshot_free(ccb_watch_snapshot *snap);

// 1 when any path was added, removed, or changed (mtime seconds,
// mtime nanoseconds, or size) between old_snap and new_snap; 0 when
// the two snapshots describe identical watched sets. NULL counts as
// an empty snapshot.
int ccb_watch_snapshot_changed(const ccb_watch_snapshot *old_snap,
  const ccb_watch_snapshot *new_snap);

// The changed paths between two snapshots, in sorted order: every
// path added, removed, or changed (mtime seconds, mtime
// nanoseconds, or size). NULL counts as an empty snapshot. The
// returned array is malloc'd (one strdup per path); the caller frees
// it with ccb_free_str_array(paths, npaths). Lets the LSP server
// re-parse only the files that changed instead of re-checking the
// whole watched set. Returns CCB_OK, or CCB_ERR_USAGE when an output
// pointer is NULL.
ccb_status ccb_watch_snapshot_diff(const ccb_watch_snapshot *old_snap,
  const ccb_watch_snapshot *new_snap, char ***paths_io,
  size_t *npaths_io);

// Debounce: pure, injectable clock, no sleeping, no I/O. An event
// starts a 200ms quiet window; a later event restarts it. The
// consumer loop calls ccb_watch_debounce_event on every
// ccb_watch_wait hit and rebuilds only once ccb_watch_debounce_due
// reports true.
typedef struct {
  long long last_event_ms;
  int pending;
} ccb_watch_debounce;

// Record an event at now_ms and mark a render pending.
void ccb_watch_debounce_event(ccb_watch_debounce *d, long long now_ms);
// 1 iff an event is pending AND now_ms - last_event_ms >= 200.
int ccb_watch_debounce_due(const ccb_watch_debounce *d, long long now_ms);
// Clear the pending flag (call after re-rendering).
void ccb_watch_debounce_reset(ccb_watch_debounce *d);

// Monotonic clock in milliseconds (CLOCK_MONOTONIC). Never wall time:
// a wall-clock jump must not fire or suppress a debounce.
long long ccb_watch_now_ms(void);

// Opaque watch context: the last snapshot plus, on Linux, the inotify
// fd and watches. Malloc'd; free with ccb_watch_end.
typedef struct ccb_watch_ctx ccb_watch_ctx;

// Start watching. Tries inotify first: a non-recursive watch on
// the flow dir (when present) for create/delete/move, plus watches
// on each currently-watched file for modify/attrib/delete/move.
// When inotify_init fails (or the platform has no inotify), falls back
// to polling with no watches. *used_inotify_out is 1 for the inotify
// backend, 0 for polling. Returns CCB_OK on success (either backend);
// CCB_ERR_USAGE when out or used_inotify_out is NULL.
ccb_status ccb_watch_begin(const char *config_dir,
  const char *flow_dir, const char *toml_path, ccb_watch_ctx **out,
  int *used_inotify_out);

// Block up to timeout_ms for a possible change. Returns 1 when a rescan
// differs from the context's last snapshot (the context snapshot is
// updated when it differs, and file watches are refreshed to cover new
// files); 0 on timeout with no change (including an EINTR interruption,
// so the caller can re-check ccb_watch_stop); -1 on error (NULL context
// or a wait failure). inotify events are wakeups only: an event that
// produces no snapshot diff (IN_IGNORED queued by a watch refresh, an
// untracked file created in a watched dir, an attrib-only change) is
// consumed and waiting continues until the timeout — the snapshot diff
// is the source of truth, so a raw event alone never reports a change.
// Never blocks forever when timeout_ms >= 0; a negative timeout behaves
// like 0 (one immediate check, no blocking).
int ccb_watch_wait(ccb_watch_ctx *ctx, long timeout_ms);

// Close the inotify fd (when any) and free the context and its
// snapshot. NULL-safe.
void ccb_watch_end(ccb_watch_ctx *ctx);

// Signal flag the consumer loop checks: set by SIGINT/SIGTERM,
// cleared only by the loop itself (this module never clears it).
extern volatile sig_atomic_t ccb_watch_stop;
// Install SIGINT/SIGTERM handlers that ONLY set ccb_watch_stop (no I/O,
// no exit in the handler). Best effort: install failures are ignored.
void ccb_watch_install_signals(void);

#endif
