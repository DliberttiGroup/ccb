// test_profiler: unit + CLI tests for the build profiler and
// explainer (Phase E). Fast: no real Android build. The CLI half
// takes the ccb binary as argv[1] (CTest passes $<TARGET_FILE:ccb>)
// and works on hand-written fixture records, so it needs no
// toolchain; it skips with a note when no binary is given.
// All paths derive from __FILE__; never depends on the working
// directory.
#include "test.h"
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_cache.h"
#include "ccb_graph.h"
#include "ccb_json.h"
#include "ccb_profiler.h"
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

static int contains(const char *hay, const char *needle) {
  return hay != NULL && needle != NULL && strstr(hay, needle) != NULL;
}

// ---------- profile rendering ----------

static void test_profile_render(void) {
  ccb_profile_row rows[] = {
    { "config", 41, 0, -1, -1 },
    { "compile-code", 5211, 0, 18874368, 42 },
    { "dex", 12, 1, -1, -1 },
    { "link", 5, 0, -1, -1 },
    { "verify", -1, 0, -1, -1 },
  };
  size_t n = sizeof(rows) / sizeof(*rows);
  CHECK(ccb_profile_total_ms(rows, n) == 5269);
  ccb_profile_row empty[1];
  CHECK(ccb_profile_total_ms(empty, 0) == 0);
  ccb_profile_row never[] = { { "verify", -1, 0, -1, -1 } };
  CHECK(ccb_profile_total_ms(never, 1) == 0);

  ccb_str js;
  ccb_str_init(&js);
  ccb_profile_render_json(rows, n, &js);
  CHECK_STR_EQ(js.buf,
    "[{\"id\":\"config\",\"duration_ms\":41,\"skipped\":false,"
    "\"share_pct\":0.8,\"classpath_bytes\":null,"
    "\"classpath_entries\":null},"
    "{\"id\":\"compile-code\",\"duration_ms\":5211,"
    "\"skipped\":false,\"share_pct\":98.9,"
    "\"classpath_bytes\":18874368,\"classpath_entries\":42},"
    "{\"id\":\"dex\",\"duration_ms\":12,\"skipped\":true,"
    "\"share_pct\":0.2,\"classpath_bytes\":null,"
    "\"classpath_entries\":null},"
    "{\"id\":\"link\",\"duration_ms\":5,\"skipped\":false,"
    "\"share_pct\":0.1,\"classpath_bytes\":null,"
    "\"classpath_entries\":null},"
    "{\"id\":\"verify\",\"duration_ms\":-1,\"skipped\":false,"
    "\"share_pct\":null,\"classpath_bytes\":null,"
    "\"classpath_entries\":null}]");
  ccb_str_free(&js);
  ccb_str_init(&js);
  ccb_profile_render_json(empty, 0, &js);
  CHECK_STR_EQ(js.buf, "[]");
  ccb_str_free(&js);

  ccb_str hs;
  ccb_str_init(&hs);
  ccb_profile_render_human(rows, n, &hs);
  CHECK(contains(hs.buf, "profile (total 5269 ms, 5 tasks):"));
  CHECK(contains(hs.buf, "98.9%"));
  CHECK(contains(hs.buf, "42 entries, 18.0 MiB"));
  // Sorted by duration descending: compile-code first, the
  // never-run task last.
  const char *cc = strstr(hs.buf, "compile-code");
  const char *cfg = strstr(hs.buf, "config");
  const char *ver = strstr(hs.buf, "verify");
  CHECK(cc != NULL && cfg != NULL && ver != NULL);
  CHECK(cc < cfg && cfg < ver);
  ccb_str_free(&hs);
  ccb_str_init(&hs);
  ccb_profile_render_human(empty, 0, &hs);
  CHECK(contains(hs.buf, "profile (total 0 ms, 0 tasks):"));
  ccb_str_free(&hs);
}

// ---------- classpath size ----------

static void test_classpath_size(void) {
  char *a = ccb_path_join(BASE, "a.jar");
  char *b = ccb_path_join(BASE, "b.jar");
  char *dir = ccb_path_join(BASE, "somedir");
  ccb_write_file(a, "0123456789", 10);
  char big[200];
  memset(big, 'x', sizeof(big));
  ccb_write_file(b, big, sizeof(big));
  ccb_mkdir_p(dir);
  long bytes = -1;
  long entries = -1;
  ccb_str cp;
  ccb_str_init(&cp);
  ccb_str_append(&cp, a);
  ccb_str_append_c(&cp, ':');
  ccb_str_append(&cp, b);
  ccb_str_append_c(&cp, ':');
  ccb_str_append(&cp, dir);
  ccb_str_append_c(&cp, ':');
  ccb_str_append(&cp, "/nonexistent/c.jar");
  ccb_classpath_size(cp.buf, &bytes, &entries);
  // The directory and the missing entry are skipped, not errors.
  CHECK(bytes == 210);
  CHECK(entries == 2);
  ccb_str_free(&cp);
  ccb_classpath_size(NULL, &bytes, &entries);
  CHECK(bytes == 0 && entries == 0);
  ccb_classpath_size("", &bytes, &entries);
  CHECK(bytes == 0 && entries == 0);
  free(a);
  free(b);
  free(dir);
}

// ---------- last-build record ----------

static const char *SUMMARY =
  "[{\"id\":\"config\",\"state\":\"done\",\"duration_ms\":41,"
  "\"skipped\":false,\"skip_reason\":null},"
  "{\"id\":\"compile-code\",\"state\":\"done\",\"duration_ms\":5211,"
  "\"skipped\":false,\"skip_reason\":null},"
  "{\"id\":\"dex\",\"state\":\"done\",\"duration_ms\":12,"
  "\"skipped\":true,\"skip_reason\":\"dex inputs unchanged\"}]";

static void test_last_build(void) {
  char *path = ccb_path_join(BASE, "last-build.json");
  const char *changed[] = {
    "src/main/kotlin/com/example/hello/MainActivity.kt",
    "src/main/res/values/strings.xml",
  };
  CHECK(ccb_last_build_save(path, SUMMARY, changed, 2, 2, 8, 0, 0)
    == CCB_OK);
  char *text = ccb_test_try_read(path);
  CHECK(contains(text, "\"event\":\"build_summary\""));
  CHECK(contains(text, "\"changed_files\":[\"src/main/kotlin/"));
  free(text);
  ccb_last_build *b = NULL;
  CHECK(ccb_last_build_load(path, &b) == CCB_OK);
  CHECK(b != NULL);
  if (b != NULL) {
    CHECK(b->ntasks == 3);
    CHECK(b->n_changed == 2);
    CHECK(b->steps_run == 2);
    CHECK(b->steps_skipped == 8);
    CHECK(b->up_to_date == 0);
    CHECK(b->aab == 0);
    const ccb_last_task *dex = ccb_last_build_find(b, "dex");
    CHECK(dex != NULL);
    if (dex != NULL) {
      CHECK(dex->duration_ms == 12);
      CHECK(dex->skipped == 1);
      CHECK_STR_EQ(dex->skip_reason, "dex inputs unchanged");
    }
    CHECK(ccb_last_build_find(b, "nope") == NULL);
    ccb_last_build_free(b);
  }
  // Missing, corrupt, and wrong-event files are all "no record".
  char *missing = ccb_path_join(BASE, "nope.json");
  CHECK(ccb_last_build_load(missing, &b) != CCB_OK);
  free(missing);
  char *bad = ccb_path_join(BASE, "bad.json");
  ccb_write_file(bad, "not json", 8);
  CHECK(ccb_last_build_load(bad, &b) != CCB_OK);
  ccb_write_file(bad, "{\"event\":\"other\",\"tasks\":[]}",
    strlen("{\"event\":\"other\",\"tasks\":[]}"));
  CHECK(ccb_last_build_load(bad, &b) != CCB_OK);
  free(bad);
  free(path);
}

// ---------- changed-input attribution ----------

static void test_changed_inputs(void) {
  ccb_str root;
  ccb_str_init(&root);
  ccb_str_append(&root, BASE);
  ccb_str_append(&root, "/proj");
  ccb_graph *g = ccb_graph_create();
  ccb_task *t = ccb_graph_add_task(g, "compile-code", "kotlin",
    CCB_TASK_CACHE_FINGERPRINT, NULL, NULL);
  CHECK(t != NULL);
  char *kdir = ccb_path_join(root.buf, "src/main/kotlin");
  char *man = ccb_path_join(root.buf, "src/main/AndroidManifest.xml");
  ccb_task_add_input(t, kdir, CCB_TASK_INPUT_SOURCE);
  ccb_task_add_input(t, man, CCB_TASK_INPUT_SOURCE);
  ccb_task_add_input(t, "r-java", CCB_TASK_INPUT_GENERATED);
  const char *changed[] = {
    "src/main/kotlin/com/example/hello/MainActivity.kt",
    "src/main/AndroidManifest.xml",
    "unrelated.txt",
    "src/main/kotlin/com/example/hello/MainActivity.kt",
  };
  size_t n = 0;
  char **hits = ccb_explain_changed_inputs(t, root.buf, changed, 4,
    &n);
  CHECK(n == 2);
  if (n == 2) {
    CHECK_STR_EQ(hits[0],
      "src/main/kotlin/com/example/hello/MainActivity.kt");
    CHECK_STR_EQ(hits[1], "src/main/AndroidManifest.xml");
  }
  ccb_free_str_array(hits, n);
  // Absolute changed paths match too.
  char *abs = ccb_path_join(root.buf,
    "src/main/kotlin/com/example/hello/Other.kt");
  const char *changed2[] = { abs };
  hits = ccb_explain_changed_inputs(t, root.buf, changed2, 1, &n);
  CHECK(n == 1);
  ccb_free_str_array(hits, n);
  // A file under a similarly-named directory is not attributed:
  // "kotlin2" is not "kotlin".
  const char *changed3[] = {
    "src/main/kotlin2/com/example/hello/MainActivity.kt",
  };
  hits = ccb_explain_changed_inputs(t, root.buf, changed3, 1, &n);
  CHECK(n == 0);
  ccb_free_str_array(hits, n);
  free(abs);
  free(kdir);
  free(man);
  ccb_str_free(&root);
  ccb_graph_free(g);
}

// ---------- step keys ----------

static void test_step_keys(void) {
  static const struct {
    const char *id;
    int aab;
    const char *want;
  } cases[] = {
    { "config", 0, NULL },
    { "dexcheck", 0, NULL },
    { "libraries", 0, NULL },
    { "native", 0, NULL },
    { "link", 0, "link" },
    { "link", 1, "link-aab" },
    { "sign", 0, "sign" },
    { "sign", 1, "sign-aab" },
    { "verify", 0, "verify" },
    { "verify", 1, "verify-aab" },
    { "compile-code", 0, "compile-code" },
    { "module-foo", 0, "module-foo" },
    { "package", 0, "package" },
    { "package-aab", 1, "package-aab" },
    { "library", 0, "library" },
    { "deps", 0, "deps" },
  };
  char buf[64];
  for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
    const char *got = ccb_profiler_step_key(cases[i].id,
      cases[i].aab, buf, sizeof(buf));
    if (cases[i].want == NULL) {
      CHECK(got == NULL);
    } else {
      CHECK(got != NULL && strcmp(got, cases[i].want) == 0);
    }
  }
}

// ---------- bench script lookup ----------

static void test_bench_path(void) {
  char *root = ccb_path_join(BASE, "benchroot");
  char *benchdir = ccb_path_join(root, "benchmarks");
  char *script = ccb_path_join(benchdir, "bench-builds.sh");
  char *bindir = ccb_path_join(root, "build");
  ccb_mkdir_p(benchdir);
  ccb_mkdir_p(bindir);
  ccb_write_file(script, "#!/bin/sh\n", 10);
  char *exe = ccb_path_join(bindir, "ccb");
  char *found = ccb_bench_script_path(exe, BASE);
  CHECK(found != NULL);
  if (found != NULL) {
    char resolved[4096];
    CHECK(realpath(script, resolved) != NULL);
    CHECK(strcmp(found, resolved) == 0);
    free(found);
  }
  // Upward search from inside the tree, no exe.
  found = ccb_bench_script_path(NULL, benchdir);
  CHECK(found != NULL);
  free(found);
  // Nowhere to find it.
  char *empty = ccb_path_join(BASE, "empty");
  ccb_mkdir_p(empty);
  found = ccb_bench_script_path(NULL, empty);
  CHECK(found == NULL);
  free(found);
  free(empty);
  free(exe);
  free(bindir);
  free(script);
  free(benchdir);
  free(root);
}

// ---------- CLI fixtures ----------

// Manifest for the fixture: steps map + file hashes for every file
// under src/main/kotlin and src/main/res. bogus_rel (or NULL) gets a
// wrong hash instead of its real one, to simulate a changed input.
static char *fixture_manifest(const char *proj, const char *bogus_rel) {
  ccb_str s;
  ccb_str_init(&s);
  ccb_str_append(&s,
    "{\n  \"version\": 1,\n  \"tools\": \"test-tools-fp\",\n"
    "  \"steps\": {\n"
    "    \"compile-code\": \"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\n"
    "    \"compile-res\": \"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\",\n"
    "    \"dex\": \"cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc\",\n"
    "    \"link\": \"dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd\"\n"
    "  },\n  \"files\": {");
  static const char *dirs[] = {
    "src/main/kotlin", "src/main/res",
  };
  int first = 1;
  for (size_t d = 0; d < sizeof(dirs) / sizeof(*dirs); d++) {
    char *dir = ccb_path_join(proj, dirs[d]);
    char **files = NULL;
    size_t nfiles = 0;
    if (ccb_collect_files(dir, NULL, &files, &nfiles) != CCB_OK) {
      free(dir);
      continue;
    }
    for (size_t i = 0; i < nfiles; i++) {
      char *rel = files[i] + strlen(proj) + 1;
      char *hash = NULL;
      if (bogus_rel != NULL && strcmp(rel, bogus_rel) == 0) {
        hash = ccb_xstrdup(
          "0000000000000000000000000000000000000000000000000000000000000000");
      } else {
        hash = ccb_cache_hash_file(files[i]);
      }
      if (hash == NULL) {
        continue;
      }
      if (!first) {
        ccb_str_append(&s, ",");
      }
      first = 0;
      ccb_str_append(&s, "\n    ");
      ccb_json_escape(&s, rel);
      ccb_str_append(&s, ": ");
      ccb_json_escape(&s, hash);
      free(hash);
    }
    ccb_free_str_array(files, nfiles);
    free(dir);
  }
  ccb_str_append(&s, "\n  }\n}\n");
  return ccb_str_steal(&s);
}

static const char *LAST_BUILD =
  "{\"event\":\"build_summary\",\"tasks\":["
  "{\"id\":\"config\",\"state\":\"done\",\"duration_ms\":41,"
  "\"skipped\":false,\"skip_reason\":null},"
  "{\"id\":\"deps\",\"state\":\"done\",\"duration_ms\":3,"
  "\"skipped\":false,\"skip_reason\":null},"
  "{\"id\":\"libraries\",\"state\":\"done\",\"duration_ms\":1,"
  "\"skipped\":false,\"skip_reason\":null},"
  "{\"id\":\"merge-manifest\",\"state\":\"done\",\"duration_ms\":9,"
  "\"skipped\":false,\"skip_reason\":null},"
  "{\"id\":\"compile-res\",\"state\":\"done\",\"duration_ms\":30,"
  "\"skipped\":false,\"skip_reason\":null},"
  "{\"id\":\"link\",\"state\":\"done\",\"duration_ms\":5,"
  "\"skipped\":true,\"skip_reason\":\"link inputs unchanged\"},"
  "{\"id\":\"compile-code\",\"state\":\"done\",\"duration_ms\":5211,"
  "\"skipped\":false,\"skip_reason\":null},"
  "{\"id\":\"dex\",\"state\":\"done\",\"duration_ms\":12,"
  "\"skipped\":true,\"skip_reason\":\"dex inputs unchanged\"},"
  "{\"id\":\"dexcheck\",\"state\":\"done\",\"duration_ms\":2,"
  "\"skipped\":false,\"skip_reason\":null},"
  "{\"id\":\"native\",\"state\":\"done\",\"duration_ms\":1,"
  "\"skipped\":false,\"skip_reason\":null},"
  "{\"id\":\"package\",\"state\":\"done\",\"duration_ms\":40,"
  "\"skipped\":false,\"skip_reason\":null},"
  "{\"id\":\"align\",\"state\":\"done\",\"duration_ms\":4,"
  "\"skipped\":false,\"skip_reason\":null},"
  "{\"id\":\"sign\",\"state\":\"done\",\"duration_ms\":60,"
  "\"skipped\":false,\"skip_reason\":null},"
  "{\"id\":\"verify\",\"state\":\"done\",\"duration_ms\":3,"
  "\"skipped\":false,\"skip_reason\":null}],"
  "\"changed_files\":[\"src/main/kotlin/com/example/hello/MainActivity.kt\"],"
  "\"steps_run\":2,\"steps_skipped\":8,\"up_to_date\":false,"
  "\"aab\":false}\n";

static int run_ccb(char *bin, const char *proj, const char *arg1,
    const char *arg2, const char *arg3, ccb_proc_result *r) {
  char *argv[] = { bin, (char *)arg1, (char *)arg2, (char *)arg3,
    NULL };
  // Drop trailing NULL args: argv must end at the last non-NULL.
  int n = 1;
  if (arg1 != NULL) {
    n++;
  }
  if (arg2 != NULL) {
    n++;
  }
  if (arg3 != NULL) {
    n++;
  }
  argv[n] = NULL;
  return ccb_proc_run(argv, proj, NULL, r) == CCB_OK;
}

static void test_cli(char *bin, const char *hello_src) {
  char *proj = ccb_path_join(BASE, "hello");
  char *argv[] = { "/usr/bin/cp", "-a", (char *)hello_src, proj, NULL };
  ccb_proc_result r;
  memset(&r, 0, sizeof(r));
  CHECK(ccb_proc_run(argv, NULL, NULL, &r) == CCB_OK);
  CHECK(r.exit_code == 0);
  ccb_proc_result_free(&r);
  char *build = ccb_path_join(proj, "build");
  ccb_mkdir_p(build);
  char *lb = ccb_path_join(build, "ccb-last-build.json");
  CHECK(ccb_write_file(lb, LAST_BUILD, strlen(LAST_BUILD))
    == CCB_OK);
  char *manifest = fixture_manifest(proj, NULL);
  char *mp = ccb_path_join(build, "ccb-cache.json");
  CHECK(ccb_write_file(mp, manifest, strlen(manifest)) == CCB_OK);
  free(manifest);

  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "explain", "compile-code", NULL, &r));
  CHECK(r.exit_code == 0);
  CHECK(contains(r.out,
    "compile-code: ran on the last build (5211 ms)"));
  CHECK(contains(r.out, "MainActivity.kt"));
  CHECK(contains(r.out, "step 'compile-code' fingerprint"));
  ccb_proc_result_free(&r);

  // A trailing --json flag does not confuse the parser: explain
  // without a task is still a usage error.
  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "explain", "--json", NULL, &r));
  CHECK(r.exit_code == 2);
  ccb_proc_result_free(&r);

  // JSON explain needs the flag before the command; use the
  // argv-level form: bin --json explain compile-code.
  char *jargv[] = { bin, "--json", "explain", "compile-code", NULL };
  memset(&r, 0, sizeof(r));
  CHECK(ccb_proc_run(jargv, proj, NULL, &r) == CCB_OK);
  CHECK(r.exit_code == 0);
  CHECK(contains(r.out, "\"event\":\"explain\""));
  CHECK(contains(r.out,
    "\"changed_inputs\":[\"src/main/kotlin/com/example/hello/MainActivity.kt\"]"));
  ccb_proc_result_free(&r);

  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "explain", "dex", NULL, &r));
  CHECK(r.exit_code == 0);
  CHECK(contains(r.out,
    "dex: skipped on the last build (dex inputs unchanged)"));
  ccb_proc_result_free(&r);

  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "explain", "nosuch", NULL, &r));
  CHECK(r.exit_code == 2);
  CHECK(contains(r.err, "unknown task"));
  ccb_proc_result_free(&r);

  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "explain", NULL, NULL, &r));
  CHECK(r.exit_code == 2);
  ccb_proc_result_free(&r);

  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "explain", "--why",
    "src/main/kotlin/com/example/hello/MainActivity.kt", &r));
  CHECK(r.exit_code == 0);
  CHECK(contains(r.out, "tasks fed by"));
  CHECK(contains(r.out, "compile-code"));
  ccb_proc_result_free(&r);

  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "explain", "--why", "nope.txt", &r));
  CHECK(r.exit_code == 0);
  CHECK(contains(r.out, "no tasks feed on nope.txt"));
  ccb_proc_result_free(&r);

  // Cache explain: fingerprint recorded, inputs unchanged. The
  // cached/would-rebuild verdict is not asserted: it depends on
  // whether the toolchain resolves in this environment.
  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "cache", "explain", "compile-code", &r));
  CHECK(r.exit_code == 0);
  CHECK(contains(r.out, "step 'compile-code': fingerprint"));
  CHECK(contains(r.out, "inputs: unchanged"));
  ccb_proc_result_free(&r);

  // A changed res input is blamed on compile-res.
  manifest = fixture_manifest(proj, "src/main/res/values/strings.xml");
  CHECK(ccb_write_file(mp, manifest, strlen(manifest)) == CCB_OK);
  free(manifest);
  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "cache", "explain", "compile-res", &r));
  CHECK(r.exit_code == 0);
  CHECK(contains(r.out, "1 changed"));
  CHECK(contains(r.out, "strings.xml"));
  ccb_proc_result_free(&r);

  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "cache", "explain", "dexcheck", &r));
  CHECK(r.exit_code == 0);
  CHECK(contains(r.out, "always runs"));
  ccb_proc_result_free(&r);

  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "cache", "explain", "nosuch", &r));
  CHECK(r.exit_code == 2);
  CHECK(contains(r.err, "unknown task"));
  ccb_proc_result_free(&r);

  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "cache", NULL, NULL, &r));
  CHECK(r.exit_code == 2);
  ccb_proc_result_free(&r);

  // Bench usage errors run nothing.
  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "bench", "bogus", NULL, &r));
  CHECK(r.exit_code == 2);
  CHECK(contains(r.err, "unknown bench target"));
  ccb_proc_result_free(&r);

  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "bench", "modules", NULL, &r));
  CHECK(r.exit_code == 2);
  ccb_proc_result_free(&r);

  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj, "bench", "modules", "abc", &r));
  CHECK(r.exit_code == 2);
  ccb_proc_result_free(&r);

  // No last-build record: explain reports it instead of guessing.
  char *proj2 = ccb_path_join(BASE, "hello2");
  char *argv2[] = { "/usr/bin/cp", "-a", (char *)hello_src, proj2, NULL };
  memset(&r, 0, sizeof(r));
  CHECK(ccb_proc_run(argv2, NULL, NULL, &r) == CCB_OK);
  ccb_proc_result_free(&r);
  memset(&r, 0, sizeof(r));
  CHECK(run_ccb(bin, proj2, "explain", "compile-code", NULL, &r));
  CHECK(r.exit_code == 1);
  CHECK(contains(r.err, "no build recorded"));
  ccb_proc_result_free(&r);
  free(proj2);
  free(mp);
  free(lb);
  free(build);
  free(proj);
}

int main(int argc, char **argv) {
  ccb_test_tmpdir(BASE, sizeof(BASE), "profiler");
  test_profile_render();
  test_classpath_size();
  test_last_build();
  test_changed_inputs();
  test_step_keys();
  test_bench_path();
  char *bin = find_binary(argc, argv);
  if (bin == NULL) {
    fprintf(stderr, "note: no ccb binary, skipping profiler CLI tests\n");
    TEST_MAIN_END();
  }
  char *hello = proj_dir("/../examples/hello", "examples/hello");
  CHECK(hello != NULL);
  if (hello != NULL) {
    test_cli(bin, hello);
  }
  free(hello);
  free(bin);
  TEST_MAIN_END();
}
