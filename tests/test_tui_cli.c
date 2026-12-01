// CLI-level tests for `ccb tui`: the command is listed in usage,
// bare `ccb` still prints usage, argument errors exit 2, and a
// non-TTY invocation refuses with exit 2 instead of hanging — the
// panel itself needs a real terminal, so the live panel is verified
// on the phone, not here. No toolchain, no build: fast.
// Takes the ccb binary as argv[1] (CTest passes $<TARGET_FILE:ccb>).
// All paths derive from __FILE__; never depends on the working
// directory.
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_proc.h"
#include "ccb_str.h"
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static void test_dir(ccb_str *out) {
  const char *file = __FILE__;
  const char *slash = strrchr(file, '/');
  if (slash != NULL && slash != file) {
    ccb_str_append_n(out, file, (size_t)(slash - file));
  } else {
    ccb_str_append(out, ".");
  }
}

static char *find_binary(int argc, char **argv) {
  if (argc > 1 && argv[1] != NULL && access(argv[1], X_OK) == 0) {
    char resolved[4096];
    if (realpath(argv[1], resolved) != NULL) {
      return ccb_xstrdup(resolved);
    }
    return ccb_xstrdup(argv[1]);
  }
  return NULL;
}

static int str_contains(const char *hay, const char *needle) {
  return hay != NULL && needle != NULL && strstr(hay, needle) != NULL;
}

// Resolve a project dir: __FILE__-relative first, then the
// repo-relative fallback. Returns a malloc'd path, or NULL.
static char *proj_dir(const char *rel, const char *fallback) {
  ccb_str dir;
  ccb_str path;
  struct stat st;
  ccb_str_init(&dir);
  test_dir(&dir);
  ccb_str_init(&path);
  ccb_str_append(&path, dir.buf != NULL ? dir.buf : ".");
  ccb_str_append(&path, rel);
  if (stat(path.buf != NULL ? path.buf : "", &st) == 0) {
    char *out = ccb_xstrdup(path.buf);
    ccb_str_free(&path);
    ccb_str_free(&dir);
    return out;
  }
  ccb_str_free(&path);
  ccb_str_free(&dir);
  if (stat(fallback, &st) == 0) {
    return ccb_xstrdup(fallback);
  }
  return NULL;
}

static int run_tui(char *const args[], const char *cwd,
    ccb_proc_result *r) {
  return ccb_proc_run(args, cwd, NULL, r) == CCB_OK;
}

int main(int argc, char **argv) {
  char *bin = find_binary(argc, argv);
  char *demo = NULL;
  char scratch[64];
  ccb_proc_result r;
  if (bin == NULL) {
    fprintf(stderr, "note: no ccb binary, skipping tui CLI tests\n");
    TEST_MAIN_END();
  }
  demo = proj_dir("/fixtures/preview/check-demo",
    "tests/fixtures/preview/check-demo");
  CHECK(demo != NULL);
  if (demo == NULL) {
    free(bin);
    TEST_MAIN_END();
  }
  ccb_test_tmpdir(scratch, sizeof scratch, "tui_cli");
  // Usage lists the command.
  memset(&r, 0, sizeof(r));
  {
    char *args[] = { bin, "help", NULL };
    CHECK(run_tui(args, demo, &r));
  }
  CHECK(r.exit_code == 0);
  CHECK(str_contains(r.out, "tui [--trace FILE] [--screen NAME]"));
  ccb_proc_result_free(&r);
  // Bare `ccb` still prints usage and exits 2.
  memset(&r, 0, sizeof(r));
  {
    char *args[] = { bin, NULL };
    CHECK(run_tui(args, demo, &r));
  }
  CHECK(r.exit_code == 2);
  CHECK(str_contains(r.err, "usage: ccb"));
  CHECK(str_contains(r.err, "tui [--trace FILE]"));
  ccb_proc_result_free(&r);
  // A positional argument is a usage error, before any TTY check.
  memset(&r, 0, sizeof(r));
  {
    char *args[] = { bin, "tui", "extra", NULL };
    CHECK(run_tui(args, demo, &r));
  }
  CHECK(r.exit_code == 2);
  CHECK(str_contains(r.err, "tui takes only --trace and --screen"));
  ccb_proc_result_free(&r);
  // A flag without its value is a usage error.
  memset(&r, 0, sizeof(r));
  {
    char *args[] = { bin, "tui", "--screen", NULL };
    CHECK(run_tui(args, demo, &r));
  }
  CHECK(r.exit_code == 2);
  CHECK(str_contains(r.err, "usage: ccb"));
  ccb_proc_result_free(&r);
  // Outside a project: no ccb.toml, before any TTY check.
  memset(&r, 0, sizeof(r));
  {
    char *args[] = { bin, "tui", NULL };
    CHECK(run_tui(args, scratch, &r));
  }
  CHECK(r.exit_code == 2);
  CHECK(str_contains(r.err, "no ccb.toml found"));
  ccb_proc_result_free(&r);
  // Piped stdio is not a TTY: refuses with exit 2, never hangs.
  // The flags are accepted; the refusal comes from the panel, not
  // the argument parser.
  memset(&r, 0, sizeof(r));
  {
    char *args[] = { bin, "tui", NULL };
    CHECK(run_tui(args, demo, &r));
  }
  CHECK(r.exit_code == 2);
  CHECK(str_contains(r.err, "requires a terminal"));
  ccb_proc_result_free(&r);
  memset(&r, 0, sizeof(r));
  {
    char *args[] = { bin, "tui", "--screen", "Detail", NULL };
    CHECK(run_tui(args, demo, &r));
  }
  CHECK(r.exit_code == 2);
  CHECK(str_contains(r.err, "requires a terminal"));
  ccb_proc_result_free(&r);
  memset(&r, 0, sizeof(r));
  {
    char *args[] = { bin, "tui", "--trace", "trace.json", NULL };
    CHECK(run_tui(args, demo, &r));
  }
  CHECK(r.exit_code == 2);
  CHECK(str_contains(r.err, "requires a terminal"));
  ccb_proc_result_free(&r);
  free(bin);
  free(demo);
  ccb_remove_recursive(scratch);
  TEST_MAIN_END();
}
