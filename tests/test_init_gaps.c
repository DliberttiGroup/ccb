// CLI tests for the `ccb init` scaffold gaps: fitsSystemWindows in
// the scaffold layout, `init --help` / `help init` printing init help,
// and `ccb version` printing more than the bare version. Runs the
// real binary (argv[1] when given, else a sibling `ccb` next to this
// test executable, the ctest layout). Needs no SDK or toolchain.
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_fs.h"
#include "ccb_proc.h"
#include "ccb_str.h"
#include <sys/stat.h>
#include <unistd.h>

static char BASE[256];
#define B(rel) ccb_test_path(BASE, rel)

// Dir of this test source (__FILE__-relative), for repo fixtures.
static void test_dir(ccb_str *out) {
  const char *file = __FILE__;
  const char *slash = strrchr(file, '/');
  if (slash != NULL && slash != file) {
    ccb_str_append_n(out, file, (size_t)(slash - file));
  } else {
    ccb_str_append(out, ".");
  }
}

// Resolve a repo file: __FILE__-relative first, then the
// repo-relative fallback. Returns a malloc'd path, or NULL.
static char *repo_file(const char *rel, const char *fallback) {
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

static char *find_binary(int argc, char **argv) {
  if (argc > 1 && argv[1] != NULL && access(argv[1], X_OK) == 0) {
    return ccb_xstrdup(argv[1]);
  }
  char exe[4096];
  ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
  if (n > 0) {
    exe[n] = '\0';
    char *dir = ccb_dirname(exe);
    char *cand = ccb_path_join(dir, "ccb");
    free(dir);
    if (access(cand, X_OK) == 0) {
      return cand;
    }
    free(cand);
  }
  return NULL;
}

static void run_ok(char *const args[], const char *cwd,
    ccb_proc_result *r) {
  memset(r, 0, sizeof(*r));
  CHECK(ccb_proc_run(args, cwd, NULL, r) == CCB_OK);
}

int main(int argc, char **argv) {
  ccb_test_tmpdir(BASE, sizeof BASE, "init_gaps");
  char *bin = find_binary(argc, argv);
  CHECK(bin != NULL);
  if (bin == NULL) {
    TEST_MAIN_END();
  }
  ccb_remove_recursive(BASE);
  CHECK(ccb_mkdir_p(B("work")) == CCB_OK);
  ccb_proc_result r;

  // Scaffold: the layout root carries fitsSystemWindows, and the
  // default SDKs stay 35.
  {
    char *args[] = { bin, "init", B("work/proj"), NULL };
    run_ok(args, NULL, &r);
    CHECK(r.exit_code == 0);
    ccb_proc_result_free(&r);
    char *layout = ccb_test_try_read(B("work/proj/src/main/res/layout/activity_main.xml"));
    CHECK(layout != NULL);
    if (layout != NULL) {
      CHECK(contains(layout, "android:fitsSystemWindows=\"true\""));
      free(layout);
    }
    char *toml = ccb_test_try_read(B("work/proj/ccb.toml"));
    CHECK(toml != NULL);
    if (toml != NULL) {
      CHECK(contains(toml, "target_sdk = 35"));
      CHECK(contains(toml, "compile_sdk = 35"));
      free(toml);
    }
  }

  // examples/hello is the scaffold's shipped twin: its layout root
  // carries fitsSystemWindows too, so the example matches the
  // documented scaffold behavior.
  {
    char *hello_layout = repo_file(
      "/../examples/hello/src/main/res/layout/activity_main.xml",
      "examples/hello/src/main/res/layout/activity_main.xml");
    CHECK(hello_layout != NULL);
    if (hello_layout != NULL) {
      char *layout = ccb_test_try_read(hello_layout);
      CHECK(layout != NULL);
      if (layout != NULL) {
        CHECK(contains(layout, "android:fitsSystemWindows=\"true\""));
        free(layout);
      }
      free(hello_layout);
    }
  }

  // `init --help` prints init help, exits 0, and scaffolds nothing.
  {
    char *args[] = { bin, "init", "--help", NULL };
    run_ok(args, B("work"), &r);
    CHECK(r.exit_code == 0);
    CHECK(contains(r.out, "usage: ccb init"));
    CHECK(contains(r.out, "--package"));
    CHECK(contains(r.out, "fitsSystemWindows"));
    CHECK(r.err == NULL || r.err[0] == '\0');
    ccb_proc_result_free(&r);
    CHECK(!ccb_path_exists(B("work/ccb.toml")));
  }

  // `help init` prints the same page; bare `--help` prints global usage.
  {
    char *args[] = { bin, "help", "init", NULL };
    run_ok(args, NULL, &r);
    CHECK(r.exit_code == 0);
    CHECK(contains(r.out, "usage: ccb init"));
    ccb_proc_result_free(&r);
    char *gargs[] = { bin, "--help", NULL };
    run_ok(gargs, NULL, &r);
    CHECK(r.exit_code == 0);
    CHECK(contains(r.out, "usage: ccb"));
    CHECK(contains(r.out, "init [dir]"));
    ccb_proc_result_free(&r);
  }

  // `version` prints more than the bare version, human and JSON.
  {
    char *args[] = { bin, "version", NULL };
    run_ok(args, NULL, &r);
    CHECK(r.exit_code == 0);
    CHECK(contains(r.out, "ccb " CCB_VERSION));
    CHECK(contains(r.out, "config format: ccb_version 1"));
    CHECK(contains(r.out, "default compile SDK: android-35"));
    CHECK(contains(r.out, "kotlinc: 2.4.21"));
    ccb_proc_result_free(&r);
    char *jargs[] = { bin, "--json", "version", NULL };
    run_ok(jargs, NULL, &r);
    CHECK(r.exit_code == 0);
    CHECK(contains(r.out, "\"event\":\"version\""));
    CHECK(contains(r.out, "\"version\":\"" CCB_VERSION "\""));
    CHECK(contains(r.out, "\"config_format\":1"));
    CHECK(contains(r.out, "\"default_compile_sdk\":35"));
    CHECK(contains(r.out, "\"kotlinc\":\"2.4.21\""));
    ccb_proc_result_free(&r);
  }

  free(bin);
  ccb_remove_recursive(BASE);
  TEST_MAIN_END();
}
