// test_profiler_build: real-build acceptance for Phase E (slow).
// Cold `ccb build --profile` on a hello copy: compile-code is the
// dominant task. Touch a source, rebuild, `ccb explain` blames it.
// Takes the ccb binary as argv[1] (CTest passes
// $<TARGET_FILE:ccb>). Skips when no binary is given, or when the
// toolchain is missing (`ccb build` exits 3 there) — the fast
// suite never runs it; CI does.
// All paths derive from __FILE__; never depends on the working
// directory.
#include "test.h"
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_proc.h"
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static char BASE[256];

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

static int contains(const char *hay, const char *needle) {
  return hay != NULL && needle != NULL && strstr(hay, needle) != NULL;
}

int main(int argc, char **argv) {
  ccb_test_tmpdir(BASE, sizeof(BASE), "profiler_build");
  char *bin = find_binary(argc, argv);
  if (bin == NULL) {
    fprintf(stderr,
      "note: no ccb binary, skipping profiler build tests\n");
    TEST_MAIN_END();
  }
  char *hello = proj_dir("/../examples/hello", "examples/hello");
  CHECK(hello != NULL);
  if (hello == NULL) {
    free(bin);
    TEST_MAIN_END();
  }
  char *proj = ccb_path_join(BASE, "hello");
  ccb_proc_result r;
  memset(&r, 0, sizeof(r));
  char *cp_argv[] = { "/usr/bin/cp", "-a", hello, proj, NULL };
  CHECK(ccb_proc_run(cp_argv, NULL, NULL, &r) == CCB_OK);
  CHECK(r.exit_code == 0);
  ccb_proc_result_free(&r);

  // Cold build with --profile. Exit 3 is a missing toolchain, not
  // a failure — skip with a note (the VM has no java/kotlinc).
  char *bargv[] = { bin, "build", "--profile", NULL };
  memset(&r, 0, sizeof(r));
  CHECK(ccb_proc_run(bargv, proj, NULL, &r) == CCB_OK);
  if (r.exit_code == 3) {
    fprintf(stderr, "note: no toolchain, skipping profiler build tests\n");
    ccb_proc_result_free(&r);
    free(proj);
    free(hello);
    free(bin);
    TEST_MAIN_END();
  }
  CHECK(r.exit_code == 0);
  CHECK(contains(r.out, "built "));
  CHECK(contains(r.out, "profile (total "));
  CHECK(contains(r.out, "compile-code"));
  // compile-code dominates: its table row precedes every other
  // task row (the table sorts by duration descending).
  const char *table = strstr(r.out, "profile (total ");
  CHECK(table != NULL);
  if (table != NULL) {
    const char *cc = strstr(table, "compile-code");
    const char *cfg = strstr(table, "config");
    CHECK(cc != NULL && cfg != NULL && cc < cfg);
  }
  ccb_proc_result_free(&r);

  // The build wrote the last-build record.
  char *lb = ccb_path_join(proj, "build/ccb-last-build.json");
  char *lb_text = ccb_test_try_read(lb);
  CHECK(lb_text != NULL);
  CHECK(contains(lb_text, "\"event\":\"build_summary\""));
  CHECK(contains(lb_text, "compile-code"));
  free(lb_text);
  free(lb);

  // No-op rebuild with --profile --json: the profile array rides
  // in build_done.
  char *jargv[] = { bin, "build", "--profile", "--json", NULL };
  memset(&r, 0, sizeof(r));
  CHECK(ccb_proc_run(jargv, proj, NULL, &r) == CCB_OK);
  CHECK(r.exit_code == 0);
  CHECK(contains(r.out, "\"event\":\"build_done\""));
  CHECK(contains(r.out, "\"profile\":[{"));
  CHECK(contains(r.out, "\"id\":\"compile-code\""));
  ccb_proc_result_free(&r);

  // Touch a source, rebuild, explain blames the touched file.
  char *kt = ccb_path_join(proj,
    "src/main/kotlin/com/example/hello/MainActivity.kt");
  FILE *f = fopen(kt, "a");
  CHECK(f != NULL);
  if (f != NULL) {
    fputs("// profiler test touch\n", f);
    fclose(f);
  }
  char *bargv2[] = { bin, "build", NULL };
  memset(&r, 0, sizeof(r));
  CHECK(ccb_proc_run(bargv2, proj, NULL, &r) == CCB_OK);
  CHECK(r.exit_code == 0);
  ccb_proc_result_free(&r);
  char *eargv[] = { bin, "explain", "compile-code", NULL };
  memset(&r, 0, sizeof(r));
  CHECK(ccb_proc_run(eargv, proj, NULL, &r) == CCB_OK);
  CHECK(r.exit_code == 0);
  CHECK(contains(r.out, "compile-code: ran on the last build"));
  CHECK(contains(r.out, "MainActivity.kt"));
  ccb_proc_result_free(&r);
  // --why names the same task for the touched file.
  char *wargv[] = { bin, "explain", "--why",
    "src/main/kotlin/com/example/hello/MainActivity.kt", NULL };
  memset(&r, 0, sizeof(r));
  CHECK(ccb_proc_run(wargv, proj, NULL, &r) == CCB_OK);
  CHECK(r.exit_code == 0);
  CHECK(contains(r.out, "compile-code"));
  ccb_proc_result_free(&r);
  free(kt);
  free(proj);
  free(hello);
  free(bin);
  TEST_MAIN_END();
}
