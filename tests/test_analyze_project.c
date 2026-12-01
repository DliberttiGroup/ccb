// Tests for analysis orchestration: logic tree + JSON for the
// sample app, diagnostics fixtures, and the never-crash corpus.
// All paths derive from __FILE__; the tests never depend on the
// working directory.
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_analyze.h"
#include "ccb_config.h"
#include "ccb_str.h"
#include <stdio.h>

// ---------- path + file helpers ----------

// Directory containing this test file, without a trailing slash.
// Falls back to "." when __FILE__ has no directory part.
static void test_dir(ccb_str *out) {
  const char *file = __FILE__;
  const char *slash = strrchr(file, '/');
  if (slash != NULL && slash != file) {
    ccb_str_append_n(out, file, (size_t)(slash - file));
  } else {
    ccb_str_append(out, ".");
  }
}

// First candidate path (from a list of suffixes) that reads, or NULL.
static char *read_first(const char *suffixes[], size_t n, const char *rel) {
  size_t i = 0;
  ccb_str dir;
  ccb_str_init(&dir);
  test_dir(&dir);
  for (i = 0; i < n; i++) {
    ccb_str path;
    char *out = NULL;
    ccb_str_init(&path);
    ccb_str_append(&path, dir.buf != NULL ? dir.buf : ".");
    ccb_str_append(&path, suffixes[i]);
    ccb_str_append(&path, rel);
    out = ccb_test_try_read(path.buf != NULL ? path.buf : "");
    ccb_str_free(&path);
    if (out != NULL) {
      ccb_str_free(&dir);
      return out;
    }
  }
  ccb_str_free(&dir);
  return NULL;
}

static char *read_sample_toml(void) {
  static const char *suffixes[] = {
    "/../examples/preview-sample/",
    "/examples/preview-sample/",
  };
  char *out = read_first(suffixes, 2, "ccb.toml");
  if (out != NULL) {
    return out;
  }
  out = ccb_test_try_read("examples/preview-sample/ccb.toml");
  if (out != NULL) {
    return out;
  }
  return ccb_test_try_read("../examples/preview-sample/ccb.toml");
}

// The sample toml path itself (for ccb_config_load, which resolves
// relative paths against the toml's directory).
static char *sample_toml_path(void) {
  static const char *suffixes[] = {
    "/../examples/preview-sample/",
    "/examples/preview-sample/",
  };
  size_t i = 0;
  ccb_str dir;
  ccb_str_init(&dir);
  test_dir(&dir);
  for (i = 0; i < 2; i++) {
    ccb_str path;
    FILE *f = NULL;
    ccb_str_init(&path);
    ccb_str_append(&path, dir.buf != NULL ? dir.buf : ".");
    ccb_str_append(&path, suffixes[i]);
    ccb_str_append(&path, "ccb.toml");
    f = fopen(path.buf != NULL ? path.buf : "", "rb");
    if (f != NULL) {
      char *out = NULL;
      fclose(f);
      out = ccb_xstrdup(path.buf);
      ccb_str_free(&path);
      ccb_str_free(&dir);
      return out;
    }
    ccb_str_free(&path);
  }
  ccb_str_free(&dir);
  {
    char *probe = ccb_test_try_read("examples/preview-sample/ccb.toml");
    if (probe != NULL) {
      free(probe);
      return ccb_xstrdup("examples/preview-sample/ccb.toml");
    }
  }
  return ccb_xstrdup("../examples/preview-sample/ccb.toml");
}

static char *fixture_toml_path(const char *name) {
  static const char *suffixes[] = {
    "/fixtures/preview/",
    "/../tests/fixtures/preview/",
  };
  size_t i = 0;
  ccb_str dir;
  ccb_str_init(&dir);
  test_dir(&dir);
  for (i = 0; i < 2; i++) {
    ccb_str path;
    FILE *f = NULL;
    ccb_str_init(&path);
    ccb_str_append(&path, dir.buf != NULL ? dir.buf : ".");
    ccb_str_append(&path, suffixes[i]);
    ccb_str_append(&path, name);
    ccb_str_append(&path, "/ccb.toml");
    f = fopen(path.buf != NULL ? path.buf : "", "rb");
    if (f != NULL) {
      char *out = NULL;
      fclose(f);
      out = ccb_xstrdup(path.buf);
      ccb_str_free(&path);
      ccb_str_free(&dir);
      return out;
    }
    ccb_str_free(&path);
  }
  ccb_str_free(&dir);
  {
    ccb_str path;
    ccb_str_init(&path);
    ccb_str_append(&path, "tests/fixtures/preview/");
    ccb_str_append(&path, name);
    ccb_str_append(&path, "/ccb.toml");
    {
      char *probe = ccb_test_try_read(path.buf != NULL ? path.buf : "");
      if (probe != NULL) {
        char *out = NULL;
        free(probe);
        out = ccb_xstrdup(path.buf);
        ccb_str_free(&path);
        return out;
      }
    }
    ccb_str_free(&path);
  }
  {
    ccb_str path;
    ccb_str_init(&path);
    ccb_str_append(&path, "../tests/fixtures/preview/");
    ccb_str_append(&path, name);
    ccb_str_append(&path, "/ccb.toml");
    {
      char *out = ccb_xstrdup(path.buf);
      ccb_str_free(&path);
      return out;
    }
  }
}

// ---------- project loading ----------

// Load a project from a toml path. The config is freed inside; the
// project owns its arena + diag list and is freed with an_project_free.
static an_analysis *load_project(const char *toml_path) {
  ccb_diag_list diags;
  ccb_config *cfg = NULL;
  an_analysis *p = NULL;
  ccb_status rc = CCB_OK;
  ccb_diag_list_init(&diags);
  if (ccb_config_load(toml_path, NULL, &cfg, &diags) != CCB_OK) {
    size_t i = 0;
    fprintf(stderr, "config load failed for %s:\n", toml_path);
    for (i = 0; i < diags.count; i++) {
      fprintf(stderr, "  %s: %s\n", diags.items[i].code,
        diags.items[i].message);
    }
    ccb_diag_list_free(&diags);
    return NULL;
  }
  ccb_diag_list_free(&diags);
  rc = an_project_load(cfg, NULL, &p);
  ccb_config_free(cfg);
  if (rc != CCB_OK || p == NULL) {
    fprintf(stderr, "project load failed for %s (status %d)\n",
      toml_path, (int)rc);
    return NULL;
  }
  return p;
}

static int diag_count(an_analysis *p, const char *code) {
  size_t i = 0;
  int n = 0;
  for (i = 0; i < p->diags.count; i++) {
    if (strcmp(p->diags.items[i].code, code) == 0) {
      n++;
    }
  }
  return n;
}

static int diag_present(an_analysis *p, const char *code) {
  return diag_count(p, code) > 0;
}


// First box of a given type in a tree, depth-first, or NULL.

// Byte-compare actual against expected; on mismatch print the first
// differing line to stderr, then fail the check.


int main(void) {
  // --- Sample app: logic tree and JSON.
  {
    char *toml = sample_toml_path();
    an_analysis *p = load_project(toml);
    long errors = 0;
    CHECK(p != NULL);
    if (p != NULL) {
      errors = an_project_diagnose(p);
      CHECK(errors == 0);
      CHECK(p->nscreens == 5);
      {
        ccb_str out;
        ccb_str_init(&out);
        an_render_logic_tree(&out, p);
        CHECK(ccb_test_contains(out.buf != NULL ? out.buf : "", "Home"));
        CHECK(ccb_test_contains(out.buf != NULL ? out.buf : "", "Detail"));
        ccb_str_free(&out);
      }
      {
        ccb_str out;
        ccb_str out2;
        ccb_str_init(&out);
        an_project_json(&out, p);
        CHECK(ccb_test_contains(out.buf != NULL ? out.buf : "",
          "\"event\":\"analyze\""));
        CHECK(ccb_test_contains(out.buf != NULL ? out.buf : "",
          "\"version\":1"));
        CHECK(ccb_test_contains(out.buf != NULL ? out.buf : "",
          "\"name\":\"Home\""));
        // Deterministic: a second render is byte-identical.
        ccb_str_init(&out2);
        an_project_json(&out2, p);
        CHECK_STR_EQ(out.buf != NULL ? out.buf : "",
          out2.buf != NULL ? out2.buf : "");
        ccb_str_free(&out2);
        ccb_str_free(&out);
      }
      an_project_free(p);
    }
    free(toml);
  }
  // --- Golden helper sanity: the sample toml is readable at all.
  {
    char *text = read_sample_toml();
    CHECK(text != NULL);
    free(text);
  }
  // --- A project without a [preview] section loads fine: the flow
  // sketch at <project>/flow is found by convention.
  {
    char *toml = fixture_toml_path("no-preview");
    ccb_diag_list diags;
    ccb_config *cfg = NULL;
    an_analysis *p = NULL;
    ccb_diag_list_init(&diags);
    CHECK(ccb_config_load(toml, NULL, &cfg, &diags) == CCB_OK);
    ccb_diag_list_free(&diags);
    if (cfg != NULL) {
      CHECK(an_project_load(cfg, NULL, &p) == CCB_OK);
      CHECK(p != NULL);
      CHECK(ccb_analyze_find_screen(p, "Home") != NULL);
      an_project_free(p);
      ccb_config_free(cfg);
    }
    free(toml);
  }
  // --- Diagnostics fixtures.
  {
    char *toml = fixture_toml_path("missing-target");
    an_analysis *p = load_project(toml);
    long errors = 0;
    CHECK(p != NULL);
    if (p != NULL) {
      errors = an_project_diagnose(p);
      CHECK(errors > 0);
      CHECK(diag_present(p, "CCB-P1005"));
      an_project_free(p);
    }
    free(toml);
  }
  {
    char *toml = fixture_toml_path("duplicate-screen");
    an_analysis *p = load_project(toml);
    long errors = 0;
    CHECK(p != NULL);
    if (p != NULL) {
      errors = an_project_diagnose(p);
      CHECK(errors > 0);
      CHECK(diag_present(p, "CCB-P1008"));
      an_project_free(p);
    }
    free(toml);
  }
  {
    char *toml = fixture_toml_path("unreachable");
    an_analysis *p = load_project(toml);
    long errors = 0;
    CHECK(p != NULL);
    if (p != NULL) {
      errors = an_project_diagnose(p);
      CHECK(errors == 0);
      CHECK(diag_present(p, "CCB-P1006"));
      an_project_free(p);
    }
    free(toml);
  }
  {
    char *toml = fixture_toml_path("empty-screen");
    an_analysis *p = load_project(toml);
    long errors = 0;
    CHECK(p != NULL);
    if (p != NULL) {
      errors = an_project_diagnose(p);
      CHECK(errors == 0);
      CHECK(diag_present(p, "CCB-P1007"));
      an_project_free(p);
    }
    free(toml);
  }
  // --- Never-crash corpus: every file parses with CCB_OK.
  {
    static const char *kt_files[] = {
      "kt-truncated.kt", "kt-garbage.kt", "kt-empty.kt", "kt-deep.kt",
    };
    static const char *corpus_suffixes[] = {
      "/corpus/analyze/",
      "/../tests/corpus/analyze/",
    };
    size_t i = 0;
    for (i = 0; i < 4; i++) {
      CCB_AUTO_ARENA ccb_arena *a = ccb_arena_create();
      ccb_diag_list diags;
      an_screen **screens = NULL;
      size_t n = 0;
      char *text = read_first(corpus_suffixes, 2, kt_files[i]);
      CHECK(text != NULL);
      if (text != NULL) {
        ccb_diag_list_init(&diags);
        CHECK(an_flow_parse(a, text, kt_files[i], &diags, &screens,
          &n) == CCB_OK);
        ccb_diag_list_free(&diags);
        free(text);
      }
    }
  }
  TEST_MAIN_END();
}
