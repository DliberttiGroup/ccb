// CLI-level tests for `ccb check` with a working toolchain:
// warnings print and exit 0 on the demo fixture, the JSON object
// carries the diagnostics array, a clean project stays green, and
// an analysis error exits 1. Needs the toolchain (SDK + java +
// kotlinc), so it skips with a note when `ccb check` on hello
// exits 3 instead — the fast suite never runs it; CI does.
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

static int run_check_flags(char *bin, const char *proj, int json,
    int wae, ccb_proc_result *r) {
  char *args[] = { bin, "check", NULL };
  char *jargs[] = { bin, "check", "--json", NULL };
  char *wargs[] = { bin, "check", "--warnings-as-errors", NULL };
  char *jwargs[] = { bin, "check", "--json", "--warnings-as-errors",
    NULL };
  char **use = args;
  if (json && wae) {
    use = jwargs;
  } else if (json) {
    use = jargs;
  } else if (wae) {
    use = wargs;
  }
  return ccb_proc_run(use, proj, NULL, r) == CCB_OK;
}

static int run_check(char *bin, const char *proj, int json,
    ccb_proc_result *r) {
  return run_check_flags(bin, proj, json, 0, r);
}

int main(int argc, char **argv) {
  char *bin = find_binary(argc, argv);
  char *demo = NULL;
  char *missing = NULL;
  char *hello = NULL;
  ccb_proc_result r;
  if (bin == NULL) {
    fprintf(stderr, "note: no ccb binary, skipping check CLI tests\n");
    TEST_MAIN_END();
  }
  demo = proj_dir("/fixtures/preview/check-demo",
    "tests/fixtures/preview/check-demo");
  missing = proj_dir("/fixtures/preview/missing-target",
    "tests/fixtures/preview/missing-target");
  hello = proj_dir("/../examples/hello", "examples/hello");
  CHECK(demo != NULL);
  CHECK(missing != NULL);
  CHECK(hello != NULL);
  if (demo == NULL || missing == NULL || hello == NULL) {
    free(bin);
    free(demo);
    free(missing);
    free(hello);
    TEST_MAIN_END();
  }
  // Toolchain gate: hello must exit 0 for the rest to mean
  // anything. Exit 3 is a missing toolchain, not a failure —
  // skip with a note (the VM has no java/kotlinc).
  memset(&r, 0, sizeof(r));
  CHECK(run_check(bin, hello, 0, &r));
  if (r.exit_code == 3) {
    fprintf(stderr,
      "note: no toolchain, skipping check CLI tests\n");
    ccb_proc_result_free(&r);
    free(bin);
    free(demo);
    free(missing);
    free(hello);
    TEST_MAIN_END();
  }
  CHECK(r.exit_code == 0);
  CHECK(str_contains(r.out, "ok: hello"));
  CHECK(r.err == NULL || r.err[0] == '\0');
  ccb_proc_result_free(&r);
  // Clean project, JSON: ok true, no diagnostics key (analysis
  // does not apply to a project with no [preview] section).
  memset(&r, 0, sizeof(r));
  CHECK(run_check(bin, hello, 1, &r));
  CHECK(r.exit_code == 0);
  CHECK(str_contains(r.out, "\"ok\":true"));
  CHECK(!str_contains(r.out, "\"diagnostics\""));
  ccb_proc_result_free(&r);
  // Demo fixture, human: warnings print, exit 0 (advisory).
  memset(&r, 0, sizeof(r));
  CHECK(run_check(bin, demo, 0, &r));
  CHECK(r.exit_code == 0);
  CHECK(str_contains(r.out, "ok: check-demo"));
  CHECK(str_contains(r.err, "CCB-P1003"));
  CHECK(str_contains(r.err, "CCB-P1004"));
  CHECK(str_contains(r.err, "CCB-P1009"));
  CHECK(str_contains(r.err, "CCB-P1006"));
  CHECK(str_contains(r.err, "CCB-P1016"));
  CHECK(str_contains(r.err, "CCB-P1013"));
  ccb_proc_result_free(&r);
  // Demo fixture, JSON: ok true, diagnostics array present.
  memset(&r, 0, sizeof(r));
  CHECK(run_check(bin, demo, 1, &r));
  CHECK(r.exit_code == 0);
  CHECK(str_contains(r.out, "\"ok\":true"));
  CHECK(str_contains(r.out, "\"diagnostics\":["));
  CHECK(str_contains(r.out, "\"code\":\"CCB-P1003\""));
  CHECK(str_contains(r.out, "\"code\":\"CCB-P1006\""));
  CHECK(str_contains(r.out, "\"code\":\"CCB-P1013\""));
  ccb_proc_result_free(&r);
  // Demo fixture with --warnings-as-errors: warnings fail, exit 1.
  memset(&r, 0, sizeof(r));
  CHECK(run_check_flags(bin, demo, 0, 1, &r));
  CHECK(r.exit_code == 1);
  CHECK(str_contains(r.err, "CCB-P1003"));
  ccb_proc_result_free(&r);
  memset(&r, 0, sizeof(r));
  CHECK(run_check_flags(bin, demo, 1, 1, &r));
  CHECK(r.exit_code == 1);
  CHECK(str_contains(r.out, "\"ok\":false"));
  CHECK(str_contains(r.out, "\"code\":\"CCB-P1013\""));
  ccb_proc_result_free(&r);
  // Clean project with --warnings-as-errors: no warnings, exit 0.
  memset(&r, 0, sizeof(r));
  CHECK(run_check_flags(bin, hello, 0, 1, &r));
  CHECK(r.exit_code == 0);
  ccb_proc_result_free(&r);
  // Unknown nav target: analysis error, exit 1, both modes.
  memset(&r, 0, sizeof(r));
  CHECK(run_check(bin, missing, 0, &r));
  CHECK(r.exit_code == 1);
  CHECK(str_contains(r.err, "CCB-P1005"));
  ccb_proc_result_free(&r);
  memset(&r, 0, sizeof(r));
  CHECK(run_check(bin, missing, 1, &r));
  CHECK(r.exit_code == 1);
  CHECK(str_contains(r.out, "\"ok\":false"));
  CHECK(str_contains(r.out, "\"code\":\"CCB-P1005\""));
  ccb_proc_result_free(&r);
  free(bin);
  free(demo);
  free(missing);
  free(hello);
  TEST_MAIN_END();
}
