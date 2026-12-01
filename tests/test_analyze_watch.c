// Tests for ccb_watch: debounce (fake clock, no sleeping),
// watched-set snapshot diffs in a scratch dir, and the wait context
// (inotify when available, polling rescan otherwise). The snapshot is
// opaque by contract, so the watched set is verified behaviorally:
// a file the set should ignore must not flip changed(), and a file it
// should watch must. No test sleeps on a real loop: waits use bounded
// timeouts and the change is always made before the wait call.
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_fs.h"
#include "ccb_watch.h"
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void write_text(const char *path, const char *text) {
  ccb_status st = ccb_write_file(path, text, strlen(text));
  CHECK(st == CCB_OK);
}

static ccb_watch_snapshot *take_ok(const char *cfg,
    const char *flow, const char *toml) {
  ccb_watch_snapshot *snap = NULL;
  ccb_status st = ccb_watch_snapshot_take(cfg, flow, toml, &snap);
  CHECK(st == CCB_OK);
  CHECK(snap != NULL);
  return snap;
}

int main(void) {
  char root[64];
  ccb_test_tmpdir(root, sizeof root, "watch-test");
  char *styles = NULL;
  char *flow = NULL;
  char *sub = NULL;
  char *toml = NULL;
  (void)styles;
  char *p = NULL;
  ccb_watch_snapshot *snap_rel = NULL;
  ccb_watch_snapshot *snap_abs = NULL;
  ccb_watch_snapshot *snap = NULL;
  ccb_watch_snapshot *next = NULL;
  ccb_watch_debounce d;
  ccb_watch_ctx *ctx = NULL;
  int used_inotify = -1;
  ccb_status st;
  long long t1 = 0;
  long long t2 = 0;

  styles = ccb_path_join(root, "styles");
  flow = ccb_path_join(root, "flow");
  sub = ccb_path_join(flow, "sub");
  toml = ccb_path_join(root, "ccb.toml");
  CHECK(ccb_mkdir_p(flow) == CCB_OK);
  CHECK(ccb_mkdir_p(sub) == CCB_OK);

  p = ccb_path_join(flow, "Main.kt");
  write_text(p, "fun Home() {}");
  free(p);
  p = ccb_path_join(flow, "notes.txt");
  write_text(p, "flow notes");
  free(p);
  p = ccb_path_join(sub, "Helper.kt");
  write_text(p, "fun Helper() {}");
  free(p);
  write_text(toml, "ccb_version = 1\n");

  // ---------- debounce: fake clock, no sleeping ----------
  memset(&d, 0, sizeof(d));
  CHECK(ccb_watch_debounce_due(&d, 1000) == 0); // nothing pending
  ccb_watch_debounce_event(&d, 1000);
  CHECK(ccb_watch_debounce_due(&d, 1000) == 0);
  CHECK(ccb_watch_debounce_due(&d, 1199) == 0);
  CHECK(ccb_watch_debounce_due(&d, 1200) == 1); // exactly 200ms: due
  // Burst coalescing: a late event postpones the due time.
  ccb_watch_debounce_event(&d, 1300);
  CHECK(ccb_watch_debounce_due(&d, 1499) == 0);
  CHECK(ccb_watch_debounce_due(&d, 1500) == 1);
  ccb_watch_debounce_reset(&d);
  CHECK(ccb_watch_debounce_due(&d, 100000) == 0);
  ccb_watch_debounce_event(&d, 5000);
  ccb_watch_debounce_event(&d, 5100); // burst: second event wins
  CHECK(ccb_watch_debounce_due(&d, 5299) == 0);
  CHECK(ccb_watch_debounce_due(&d, 5300) == 1);
  ccb_watch_debounce_reset(&d);

  // Monotonic clock: non-decreasing, millisecond scale.
  t1 = ccb_watch_now_ms();
  t2 = ccb_watch_now_ms();
  CHECK(t2 >= t1);
  CHECK(t1 > 0);

  // ---------- watched set: relative vs absolute resolution ----------
  // Relative flow/toml resolve against config_dir (the toml's
  // directory), so the relative snapshot must equal the absolute one.
  snap_rel = take_ok(root, "flow", "ccb.toml");
  snap_abs = take_ok(root, flow, toml);
  CHECK(ccb_watch_snapshot_changed(snap_rel, snap_abs) == 0);
  CHECK(ccb_watch_snapshot_changed(snap_abs, snap_rel) == 0);
  ccb_watch_snapshot_free(snap_rel);
  ccb_watch_snapshot_free(snap_abs);
  snap_rel = NULL;
  snap_abs = NULL;

  // ---------- watched-set changes ----------
  snap = take_ok(root, flow, toml);
  next = take_ok(root, flow, toml);
  CHECK(ccb_watch_snapshot_changed(snap, next) == 0);
  ccb_watch_snapshot_free(snap);
  snap = next;
  next = NULL;

  // New file in flow: watched.
  p = ccb_path_join(flow, "Extra.kt");
  write_text(p, "fun Extra() {}");
  free(p);
  next = take_ok(root, flow, toml);
  CHECK(ccb_watch_snapshot_changed(snap, next) == 1);
  ccb_watch_snapshot_free(snap);
  snap = next;
  next = NULL;

  // A file outside the watched set is NOT watched: the styles
  // directory is no longer an input, so a file there stays quiet.
  CHECK(ccb_mkdir_p(styles) == CCB_OK);
  p = ccb_path_join(styles, "a.css");
  write_text(p, "text { color: #111111; }");
  free(p);
  next = take_ok(root, flow, toml);
  CHECK(ccb_watch_snapshot_changed(snap, next) == 0);
  ccb_watch_snapshot_free(snap);
  snap = next;
  next = NULL;

  // Any file in flow: watched (the set is wider than the *.kt parse).
  p = ccb_path_join(flow, "readme.md");
  write_text(p, "flow readme");
  free(p);
  next = take_ok(root, flow, toml);
  CHECK(ccb_watch_snapshot_changed(snap, next) == 1);
  ccb_watch_snapshot_free(snap);
  snap = next;
  next = NULL;

  // Nested file (recursive enumeration): watched.
  p = ccb_path_join(sub, "Deep.kt");
  write_text(p, "fun Deep() {}");
  free(p);
  next = take_ok(root, flow, toml);
  CHECK(ccb_watch_snapshot_changed(snap, next) == 1);
  ccb_watch_snapshot_free(snap);
  snap = next;
  next = NULL;

  // Content change with a size change: watched.
  p = ccb_path_join(flow, "Main.kt");
  write_text(p, "fun Home() { Column { } } longer");
  free(p);
  next = take_ok(root, flow, toml);
  CHECK(ccb_watch_snapshot_changed(snap, next) == 1);
  ccb_watch_snapshot_free(snap);
  snap = next;
  next = NULL;

  // Documented blind spot: rewrite with identical size AND the mtime
  // restored to its previous value. The snapshot diff cannot see this
  // (no content hashing), and that is acceptable: the consumer
  // re-reads from disk whenever the diff does fire.
  p = ccb_path_join(flow, "Main.kt");
  {
    struct stat before;
    struct timespec times[2];
    CHECK(stat(p, &before) == 0);
    write_text(p, "fun Home() { Column { } } longex");
    times[0] = before.st_atim;
    times[1] = before.st_mtim;
    CHECK(utimensat(AT_FDCWD, p, times, 0) == 0);
  }
  free(p);
  next = take_ok(root, flow, toml);
  CHECK(ccb_watch_snapshot_changed(snap, next) == 0);
  ccb_watch_snapshot_free(snap);
  snap = next;
  next = NULL;

  // Delete a flow file: watched.
  p = ccb_path_join(flow, "notes.txt");
  CHECK(ccb_remove_recursive(p) == CCB_OK);
  free(p);
  next = take_ok(root, flow, toml);
  CHECK(ccb_watch_snapshot_changed(snap, next) == 1);
  ccb_watch_snapshot_free(snap);
  snap = next;
  next = NULL;

  // ccb.toml itself is watched: modifying it flips the diff.
  write_text(toml, "ccb_version = 1\n# comment\n");
  next = take_ok(root, flow, toml);
  CHECK(ccb_watch_snapshot_changed(snap, next) == 1);
  ccb_watch_snapshot_free(snap);
  snap = next;
  next = NULL;

  // ---------- missing dirs / NULL sections are not errors ----------
  {
    ccb_watch_snapshot *miss = take_ok(root, "nope-flow", toml);
    ccb_watch_snapshot *toml_only = take_ok(root, NULL, toml);
    CHECK(ccb_watch_snapshot_changed(miss, toml_only) == 0);
    ccb_watch_snapshot_free(miss);
    ccb_watch_snapshot_free(toml_only);
  }
  st = ccb_watch_snapshot_take(root, flow, toml, NULL);
  CHECK(st != CCB_OK);
  CHECK(ccb_watch_snapshot_changed(NULL, NULL) == 0);
  CHECK(ccb_watch_snapshot_changed(NULL, snap) == 1);
  CHECK(ccb_watch_snapshot_changed(snap, NULL) == 1);
  ccb_watch_snapshot_free(snap);
  snap = NULL;
  ccb_watch_snapshot_free(NULL); // NULL-safe

  // ---------- wait context: rescan is the source of truth ----------
  // The change is always made BEFORE the wait, so no test sleeps on a
  // real loop: the inotify backend wakes on the queued event and the
  // polling backend sees the change on its first rescan. The
  // snapshot-diff assertions above exercise the rescan path directly,
  // which is the same code ccb_watch_wait uses for polling.
  st = ccb_watch_begin(root, "flow", "ccb.toml", &ctx,
    &used_inotify);
  CHECK(st == CCB_OK);
  CHECK(ctx != NULL);
  CHECK(used_inotify == 0 || used_inotify == 1);
  printf("watch backend: %s\n", used_inotify ? "inotify" : "polling");
  CHECK(ccb_watch_wait(NULL, 100) == -1);
  CHECK(ccb_watch_wait(ctx, 100) == 0); // quiet: timeout, no change
  p = ccb_path_join(flow, "Main.kt");
  write_text(p, "fun Home() {}\nfun Detail() {}");
  free(p);
  CHECK(ccb_watch_wait(ctx, 2000) == 1); // modify detected
  CHECK(ccb_watch_wait(ctx, 100) == 0); // snapshot updated: quiet again
  p = ccb_path_join(flow, "New.kt");
  write_text(p, "fun New() {}");
  free(p);
  CHECK(ccb_watch_wait(ctx, 2000) == 1); // create detected
  p = ccb_path_join(flow, "New.kt");
  CHECK(ccb_remove_recursive(p) == CCB_OK);
  free(p);
  CHECK(ccb_watch_wait(ctx, 2000) == 1); // delete detected
  CHECK(ccb_watch_wait(ctx, -5) == 0); // negative timeout: one check
  ccb_watch_end(ctx);
  ctx = NULL;
  ccb_watch_end(NULL); // NULL-safe

  // ---------- signal flag: handlers only set the flag ----------
  CHECK(ccb_watch_stop == 0);
  ccb_watch_install_signals();
  CHECK(raise(SIGINT) == 0);
  CHECK(ccb_watch_stop == 1);
  ccb_watch_stop = 0;

  free(styles);
  free(flow);
  free(sub);
  free(toml);
  CHECK(ccb_remove_recursive(root) == CCB_OK);
  TEST_MAIN_END();
}
