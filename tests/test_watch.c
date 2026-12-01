// Tests for `ccb watch` (Phase D): the watched roots, the
// changed-path to declared-input mapping, and the affected-task
// calculation. Pure graph work on a pipeline-built graph: no SDK,
// no real build, fast. The rebuild itself (fingerprints deciding
// what runs) is covered by test_watch_build.c, which runs real
// builds. The change-detection loop is covered by
// test_analyze_watch.c.
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_fs.h"
#include "ccb_config.h"
#include "ccb_graph.h"
#include "ccb_pipeline_graph.h"
#include "ccb_cli_watch.h"

static char BASE[256];

static void write_text(const char *path, const char *text) {
  CHECK(ccb_write_file(path, text, strlen(text)) == CCB_OK);
}

static int has_str(char **list, size_t n, const char *s) {
  size_t i = 0;
  for (i = 0; i < n; i++) {
    if (strcmp(list[i], s) == 0) {
      return 1;
    }
  }
  return 0;
}

static long index_of(char **list, size_t n, const char *s) {
  size_t i = 0;
  for (i = 0; i < n; i++) {
    if (strcmp(list[i], s) == 0) {
      return (long)i;
    }
  }
  return -1;
}

// Same shape as test_graph.c's fake_config: relative paths, no SDK.
static ccb_config *fake_config(void) {
  ccb_config *c = ccb_xcalloc(1, sizeof(*c));
  c->manifest = ccb_xstrdup("src/main/AndroidManifest.xml");
  c->res = ccb_xstrdup("src/main/res");
  c->kotlin_dir = ccb_xstrdup("src/main/kotlin");
  c->java_dir = ccb_xstrdup("src/main/java");
  return c;
}

static ccb_graph *build_graph(ccb_config *cfg) {
  ccb_diag_list diags;
  ccb_graph *g = NULL;
  ccb_diag_list_init(&diags);
  g = ccb_pipeline_graph_build(cfg, 0, &diags);
  CHECK(g != NULL);
  CHECK(diags.count == 0);
  ccb_diag_list_free(&diags);
  return g;
}

int main(void) {
  ccb_test_tmpdir(BASE, sizeof BASE, "watch");
  ccb_config *cfg = NULL;
  ccb_graph *g = NULL;
  char **roots = NULL;
  size_t nroots = 0;
  char **inputs = NULL;
  size_t ninputs = 0;
  char **ids = NULL;
  size_t nids = 0;

  cfg = fake_config();
  g = build_graph(cfg);
  if (g == NULL) {
    ccb_config_free(cfg);
    CHECK(ccb_remove_recursive(BASE) == CCB_OK);
    TEST_MAIN_END();
  }

  // ---------- roots: every distinct SOURCE input ----------
  CHECK(ccb_watch_roots(g, &roots, &nroots) == CCB_OK);
  CHECK(nroots == 5);
  CHECK(has_str(roots, nroots, "ccb.toml"));
  CHECK(has_str(roots, nroots, "src/main/AndroidManifest.xml"));
  CHECK(has_str(roots, nroots, "src/main/res"));
  CHECK(has_str(roots, nroots, "src/main/kotlin"));
  CHECK(has_str(roots, nroots, "src/main/java"));
  // GENERATED inputs are never roots: a logical name is not a file.
  CHECK(!has_str(roots, nroots, "project-model"));
  CHECK(!has_str(roots, nroots, "toolchain"));
  ccb_free_str_array(roots, nroots);
  roots = NULL;
  nroots = 0;
  CHECK(ccb_watch_roots(NULL, &roots, &nroots) == CCB_ERR_USAGE);
  CHECK(ccb_watch_roots(g, NULL, &nroots) == CCB_ERR_USAGE);

  // ---------- map: file -> declared input ----------
  {
    const char *kt[] = { "src/main/kotlin/com/example/hello/MainActivity.kt" };
    CHECK(ccb_watch_map_inputs(g, kt, 1, &inputs, &ninputs) == CCB_OK);
    CHECK(ninputs == 1);
    CHECK(has_str(inputs, ninputs, "src/main/kotlin"));
    ccb_free_str_array(inputs, ninputs);
    inputs = NULL;
    ninputs = 0;
  }
  {
    const char *layout[] = { "src/main/res/layout/activity_main.xml" };
    CHECK(ccb_watch_map_inputs(g, layout, 1, &inputs,
      &ninputs) == CCB_OK);
    CHECK(ninputs == 1);
    CHECK(has_str(inputs, ninputs, "src/main/res"));
    ccb_free_str_array(inputs, ninputs);
    inputs = NULL;
    ninputs = 0;
  }
  {
    const char *both[] = { "src/main/kotlin/Main.kt",
      "src/main/res/values/strings.xml" };
    CHECK(ccb_watch_map_inputs(g, both, 2, &inputs,
      &ninputs) == CCB_OK);
    CHECK(ninputs == 2);
    CHECK(has_str(inputs, ninputs, "src/main/kotlin"));
    CHECK(has_str(inputs, ninputs, "src/main/res"));
    ccb_free_str_array(inputs, ninputs);
    inputs = NULL;
    ninputs = 0;
  }
  {
    // A bare prefix is not a match: res2 is not under res.
    const char *sibling[] = { "src/main/res2/layout/x.xml" };
    CHECK(ccb_watch_map_inputs(g, sibling, 1, &inputs,
      &ninputs) == CCB_OK);
    CHECK(ninputs == 0);
    ccb_free_str_array(inputs, ninputs);
    inputs = NULL;
    ninputs = 0;
  }
  {
    const char *outside[] = { "/tmp/somewhere-else.txt" };
    CHECK(ccb_watch_map_inputs(g, outside, 1, &inputs,
      &ninputs) == CCB_OK);
    CHECK(ninputs == 0);
    ccb_free_str_array(inputs, ninputs);
    inputs = NULL;
    ninputs = 0;
  }
  CHECK(ccb_watch_map_inputs(g, NULL, 0, &inputs,
    &ninputs) == CCB_OK);
  CHECK(ninputs == 0);
  ccb_free_str_array(inputs, ninputs);
  inputs = NULL;
  ninputs = 0;

  // ---------- affected: kotlin change ----------
  // compile-code and everything downstream; the resource tasks and
  // the config task are untouched.
  {
    const char *kt[] = { "src/main/kotlin/com/example/hello/MainActivity.kt" };
    CHECK(ccb_watch_affected(g, kt, 1, &ids, &nids) == CCB_OK);
    CHECK(nids == 8);
    CHECK(index_of(ids, nids, "compile-code") == 0);
    CHECK(index_of(ids, nids, "verify") == (long)nids - 1);
    CHECK(has_str(ids, nids, "dex"));
    CHECK(has_str(ids, nids, "dexcheck"));
    CHECK(!has_str(ids, nids, "compile-res"));
    CHECK(!has_str(ids, nids, "link"));
    CHECK(!has_str(ids, nids, "config"));
    CHECK(!has_str(ids, nids, "merge-manifest"));
    ccb_free_str_array(ids, nids);
    ids = NULL;
    nids = 0;
  }

  // ---------- affected: layout change ----------
  // compile-res and everything downstream through the chain,
  // including compile-code (it consumes link's r-java). The
  // up-front tasks are untouched.
  {
    const char *layout[] = { "src/main/res/layout/activity_main.xml" };
    CHECK(ccb_watch_affected(g, layout, 1, &ids, &nids) == CCB_OK);
    CHECK(nids == 10);
    CHECK(index_of(ids, nids, "compile-res") == 0);
    CHECK(has_str(ids, nids, "link"));
    CHECK(has_str(ids, nids, "compile-code"));
    CHECK(has_str(ids, nids, "verify"));
    CHECK(!has_str(ids, nids, "config"));
    CHECK(!has_str(ids, nids, "deps"));
    CHECK(!has_str(ids, nids, "merge-manifest"));
    ccb_free_str_array(ids, nids);
    ids = NULL;
    nids = 0;
  }

  // ---------- affected: manifest change ----------
  // The manifest feeds the config task too (stage 0 verifies the
  // manifest package), so it invalidates the whole graph like a
  // config change: every task consumes the config task's outputs.
  {
    const char *man[] = { "src/main/AndroidManifest.xml" };
    CHECK(ccb_watch_affected(g, man, 1, &ids, &nids) == CCB_OK);
    CHECK(nids == g->count);
    CHECK(has_str(ids, nids, "config"));
    CHECK(has_str(ids, nids, "deps"));
    CHECK(has_str(ids, nids, "merge-manifest"));
    CHECK(has_str(ids, nids, "verify"));
    ccb_free_str_array(ids, nids);
    ids = NULL;
    nids = 0;
  }

  // ---------- affected: ccb.toml change invalidates all ----------
  // Every task consumes project-model, which the config task
  // produces from ccb.toml.
  {
    const char *toml[] = { "ccb.toml" };
    CHECK(ccb_watch_affected(g, toml, 1, &ids, &nids) == CCB_OK);
    CHECK(nids == g->count);
    CHECK(has_str(ids, nids, "config"));
    CHECK(has_str(ids, nids, "verify"));
    ccb_free_str_array(ids, nids);
    ids = NULL;
    nids = 0;
  }

  // ---------- affected: outside change, empty change ----------
  {
    const char *outside[] = { "/tmp/somewhere-else.txt" };
    CHECK(ccb_watch_affected(g, outside, 1, &ids, &nids) == CCB_OK);
    CHECK(nids == 0);
    ccb_free_str_array(ids, nids);
    ids = NULL;
    nids = 0;
  }
  CHECK(ccb_watch_affected(g, NULL, 0, &ids, &nids) == CCB_OK);
  CHECK(nids == 0);
  ccb_free_str_array(ids, nids);
  ids = NULL;
  nids = 0;
  CHECK(ccb_watch_affected(NULL, NULL, 0, &ids, &nids) ==
    CCB_ERR_USAGE);

  ccb_graph_free(g);
  ccb_config_free(cfg);
  g = NULL;
  cfg = NULL;

  // ---------- real config: resolved absolute roots ----------
  // A loaded config resolves every path against the project root,
  // so the roots are absolute and the toml path is the discovered
  // one — the form the watch loop actually watches.
  {
    char *proj = ccb_path_join(BASE, "hello");
    char *kt_dir = ccb_path_join(proj,
      "src/main/kotlin/com/example/hello");
    char *layout_dir = ccb_path_join(proj, "src/main/res/layout");
    char *values_dir = ccb_path_join(proj, "src/main/res/values");
    char *toml = NULL;
    char *man = NULL;
    char *layout = NULL;
    char *kt = NULL;
    ccb_diag_list diags;
    ccb_config *rcfg = NULL;
    ccb_graph *rg = NULL;
    CHECK(ccb_mkdir_p(kt_dir) == CCB_OK);
    CHECK(ccb_mkdir_p(layout_dir) == CCB_OK);
    CHECK(ccb_mkdir_p(values_dir) == CCB_OK);
    toml = ccb_path_join(proj, "ccb.toml");
    write_text(toml, "ccb_version = 1\n\n[project]\nname = \"hello\"\n"
      "package = \"com.example.hello\"\nversion = \"1.0\"\n"
      "version_code = 1\nmin_sdk = 26\ntarget_sdk = 35\n"
      "compile_sdk = 35\n\n[paths]\n"
      "manifest = \"src/main/AndroidManifest.xml\"\n"
      "res = \"src/main/res\"\nkotlin = \"src/main/kotlin\"\n");
    man = ccb_path_join(proj, "src/main/AndroidManifest.xml");
    write_text(man, "<manifest package=\"com.example.hello\" />\n");
    layout = ccb_path_join(proj,
      "src/main/res/layout/activity_main.xml");
    write_text(layout, "<LinearLayout />\n");
    kt = ccb_path_join(proj,
      "src/main/kotlin/com/example/hello/MainActivity.kt");
    write_text(kt, "class MainActivity\n");
    ccb_diag_list_init(&diags);
    CHECK(ccb_config_load(toml, NULL, &rcfg, &diags) == CCB_OK);
    CHECK(diags.count == 0);
    ccb_diag_list_free(&diags);
    rg = build_graph(rcfg);
    if (rg != NULL) {
      char *kotlin_root = NULL;
      char *res_root = NULL;
      CHECK(ccb_watch_roots(rg, &roots, &nroots) == CCB_OK);
      CHECK(nroots == 4);
      CHECK(has_str(roots, nroots, toml));
      CHECK(has_str(roots, nroots, man));
      {
        size_t ri = 0;
        int all_abs = nroots > 0;
        for (ri = 0; ri < nroots; ri++) {
          if (roots[ri] == NULL || roots[ri][0] != '/') {
            all_abs = 0;
          }
        }
        CHECK(all_abs);
      }
      kotlin_root = ccb_path_join(proj, "src/main/kotlin");
      res_root = ccb_path_join(proj, "src/main/res");
      CHECK(has_str(roots, nroots, kotlin_root));
      CHECK(has_str(roots, nroots, res_root));
      ccb_free_str_array(roots, nroots);
      roots = NULL;
      nroots = 0;
      {
        const char *chg[] = { (const char *)kt };
        CHECK(ccb_watch_affected(rg, chg, 1, &ids,
          &nids) == CCB_OK);
        CHECK(has_str(ids, nids, "compile-code"));
        CHECK(!has_str(ids, nids, "compile-res"));
        ccb_free_str_array(ids, nids);
        ids = NULL;
        nids = 0;
      }
      {
        const char *chg[] = { (const char *)layout };
        CHECK(ccb_watch_affected(rg, chg, 1, &ids,
          &nids) == CCB_OK);
        CHECK(has_str(ids, nids, "compile-res"));
        CHECK(has_str(ids, nids, "link"));
        ccb_free_str_array(ids, nids);
        ids = NULL;
        nids = 0;
      }
      free(kotlin_root);
      free(res_root);
      ccb_graph_free(rg);
    }
    ccb_config_free(rcfg);
    free(proj);
    free(kt_dir);
    free(layout_dir);
    free(values_dir);
    free(toml);
    free(man);
    free(layout);
    free(kt);
  }

  CHECK(ccb_remove_recursive(BASE) == CCB_OK);
  TEST_MAIN_END();
}
