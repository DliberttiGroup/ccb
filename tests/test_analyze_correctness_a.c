// Tests for Chunk A of the preview correctness plan (Phase 1):
// fallback existence checks, package-aware normalization, graph
// destinations as nodes, manifest activities as P1005 exemptions,
// and the P1 fallback repro. All paths derive from __FILE__;
// scratch tests never depend on the working directory.
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_cli.h"
#include "ccb_config.h"
#include "ccb_analyze.h"
#include "ccb_str.h"
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

// ---------- helpers ----------

static char *join2(const char *a, const char *b) {
  ccb_str s;
  char *out = NULL;
  ccb_str_init(&s);
  ccb_str_append(&s, a);
  ccb_str_append(&s, "/");
  ccb_str_append(&s, b);
  out = ccb_xstrdup(s.buf != NULL ? s.buf : "");
  ccb_str_free(&s);
  return out;
}

static void mkdir_one(const char *path) {
  (void)mkdir(path, 0777);
}

static int write_all(const char *path, const char *text) {
  FILE *f = fopen(path, "w");
  if (f == NULL) {
    return -1;
  }
  fputs(text, f);
  fclose(f);
  return 0;
}

// Write text to dir/name, freeing the joined path (LSan-clean).
static int write_joined(const char *dir, const char *name,
    const char *text) {
  char *path = join2(dir, name);
  int rc = write_all(path, text);
  free(path);
  return rc;
}

// Create dir/name, freeing the joined path (LSan-clean).
static void mkdir_joined(const char *dir, const char *name) {
  char *path = join2(dir, name);
  mkdir_one(path);
  free(path);
}

static an_analysis *load_project(const char *toml_path) {
  ccb_diag_list diags;
  ccb_config *cfg = NULL;
  an_analysis *p = NULL;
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
  if (an_project_load(cfg, NULL, &p) != CCB_OK) {
    ccb_config_free(cfg);
    return NULL;
  }
  ccb_config_free(cfg);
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

static int diag_message_contains(an_analysis *p, const char *code,
    const char *needle) {
  size_t i = 0;
  for (i = 0; i < p->diags.count; i++) {
    if (strcmp(p->diags.items[i].code, code) == 0 &&
        p->diags.items[i].message != NULL &&
        strstr(p->diags.items[i].message, needle) != NULL) {
      return 1;
    }
  }
  return 0;
}

static an_screen *find_screen(an_analysis *p, const char *name) {
  size_t i = 0;
  if (p == NULL || name == NULL) {
    return NULL;
  }
  for (i = 0; i < p->nscreens; i++) {
    if (p->screens[i]->name != NULL &&
        strcmp(p->screens[i]->name, name) == 0) {
      return p->screens[i];
    }
  }
  return NULL;
}

static an_edge *find_edge(an_screen *screen, const char *from) {
  size_t i = 0;
  if (screen == NULL || from == NULL) {
    return NULL;
  }
  for (i = 0; i < screen->nedges; i++) {
    if (screen->edges[i].from != NULL &&
        strcmp(screen->edges[i].from, from) == 0) {
      return &screen->edges[i];
    }
  }
  return NULL;
}

int main(void) {
  // (1) Fallback existence checks on the path functions directly.
  {
    char dir[64];
    ccb_test_tmpdir(dir, sizeof dir, "ca");
    char *res = NULL;
    char *layout = NULL;
    char *nav = NULL;
    char *values = NULL;
    ccb_config cfg;
    char *p = NULL;
    res = join2(dir, "res");
    layout = join2(res, "layout");
    nav = join2(res, "navigation");
    values = join2(res, "values");
    mkdir_one(res);
    mkdir_one(layout);
    mkdir_one(nav);
    mkdir_one(values);
    // Res set: layout and nav found under it, values derived.
    memset(&cfg, 0, sizeof(cfg));
    cfg.res = res;
    p = an_preview_layout_path(&cfg);
    CHECK(p != NULL && strcmp(p, layout) == 0);
    free(p);
    p = an_preview_nav_path(&cfg);
    CHECK(p != NULL && strcmp(p, nav) == 0);
    free(p);
    p = an_values_dir(&cfg);
    CHECK(p != NULL && strcmp(p, values) == 0);
    free(p);
    // Layout missing: layout NULL, nav still found.
    {
      char *res2 = join2(dir, "res2");
      char *nav2 = join2(res2, "navigation");
      mkdir_one(res2);
      mkdir_one(nav2);
      memset(&cfg, 0, sizeof(cfg));
      cfg.res = res2;
      CHECK(an_preview_layout_path(&cfg) == NULL);
      p = an_preview_nav_path(&cfg);
      CHECK(p != NULL && strcmp(p, nav2) == 0);
      free(p);
      free(res2);
      free(nav2);
    }
    // Navigation missing: nav NULL, layout still found.
    {
      char *res3 = join2(dir, "res3");
      char *layout3 = join2(res3, "layout");
      mkdir_one(res3);
      mkdir_one(layout3);
      memset(&cfg, 0, sizeof(cfg));
      cfg.res = res3;
      p = an_preview_layout_path(&cfg);
      CHECK(p != NULL && strcmp(p, layout3) == 0);
      free(p);
      CHECK(an_preview_nav_path(&cfg) == NULL);
      free(res3);
      free(layout3);
    }
    // Nothing configured: NULL.
    memset(&cfg, 0, sizeof(cfg));
    CHECK(an_preview_layout_path(&cfg) == NULL);
    CHECK(an_preview_nav_path(&cfg) == NULL);
    CHECK(an_values_dir(&cfg) == NULL);
    free(res);
    free(layout);
    free(nav);
    free(values);
  }

  // (2) Package-aware normalization and suffix-aware matching.
  {
    const char *pkg = "com.example.notes";
    char *n = NULL;
    n = an_normalize_class(pkg, "com.example.notes.DetailActivity");
    CHECK(n != NULL && strcmp(n, "DetailActivity") == 0);
    free(n);
    n = an_normalize_class(pkg, ".DetailActivity");
    CHECK(n != NULL && strcmp(n, "DetailActivity") == 0);
    free(n);
    n = an_normalize_class(pkg, "DetailActivity");
    CHECK(n != NULL && strcmp(n, "DetailActivity") == 0);
    free(n);
    n = an_normalize_class(pkg, "com.other.DetailActivity");
    CHECK(n != NULL && strcmp(n, "DetailActivity") == 0);
    free(n);
    n = an_normalize_class(NULL, ".MainActivity");
    CHECK(n != NULL && strcmp(n, "MainActivity") == 0);
    free(n);
    CHECK(an_normalize_class(pkg, NULL) == NULL);
    CHECK(an_names_match(pkg, "DetailActivity", "Detail") == 1);
    CHECK(an_names_match(pkg, "Detail", "DetailActivity") == 1);
    CHECK(an_names_match(pkg, "DetailActivity", "DetailFragment") == 0);
    CHECK(an_names_match(pkg, "Detail", "Settings") == 0);
    CHECK(an_names_match(pkg, "Detail", "Detail") == 1);
    CHECK(an_names_match(pkg, "com.example.DetailActivity",
      "Detail") == 1);
    CHECK(an_names_match(pkg, "Fragment", "Fragment") == 1);
    CHECK(an_names_match(pkg, "DetailFragment", "Detail") == 1);
  }

  // (3) Graph nodes, fully qualified destinations, manifest
  // exemption, and P1005 still firing for a true unknown — as a
  // real-code project: navigate() only resolves through bound
  // real listeners now.
  {
    char scratch[64];
    ccb_test_tmpdir(scratch, sizeof scratch, "ca");
    char *proj = NULL;
    char *toml = NULL;
    char *layoutdir = NULL;
    char *navdir = NULL;
    char *srcdir = NULL;
    char *ktdir = NULL;
    char *pkgdir = NULL;
    an_analysis *p = NULL;
    an_screen *main_screen = NULL;
    an_screen *extra = NULL;
    an_edge *e = NULL;
    long errors = 0;
    proj = join2(scratch, "proj");
    layoutdir = join2(proj, "res/layout");
    navdir = join2(proj, "res/navigation");
    srcdir = join2(proj, "src/main");
    ktdir = join2(proj, "src/main/kotlin");
    pkgdir = join2(ktdir, "com/example/app");
    mkdir_one(proj);
    mkdir_joined(proj, "res");
    mkdir_one(layoutdir);
    mkdir_one(navdir);
    mkdir_joined(proj, "src");
    mkdir_one(srcdir);
    mkdir_one(ktdir);
    mkdir_joined(ktdir, "com");
    mkdir_joined(ktdir, "com/example");
    mkdir_one(pkgdir);
    toml = join2(proj, "ccb.toml");
    CHECK(write_all(toml,
      "ccb_version = 1\n"
      "[project]\n"
      "name = \"chunk-a\"\n"
      "package = \"com.example.app\"\n"
      "version = \"1.0\"\n"
      "version_code = 1\n"
      "min_sdk = 26\n"
      "target_sdk = 35\n"
      "compile_sdk = 35\n"
      "[paths]\n"
      "res = \"res\"\n"
      "kotlin = \"src/main/kotlin\"\n"
      "manifest = \"src/main/AndroidManifest.xml\"\n") == 0);
    CHECK(write_joined(pkgdir, "MainActivity.kt",
      "package com.example.app\n"
      "import android.app.Activity\n"
      "import android.os.Bundle\n"
      "import android.widget.Button\n"
      "class MainActivity : Activity() {\n"
      "  override fun onCreate(savedInstanceState: Bundle?) {\n"
      "    super.onCreate(savedInstanceState)\n"
      "    setContentView(R.layout.activity_main)\n"
      "    findViewById<Button>(R.id.open_button).setOnClickListener { nav(\"DetailActivity\") }\n"
      "    findViewById<Button>(R.id.main_button).setOnClickListener { nav(\"MainActivity\") }\n"
      "    findViewById<Button>(R.id.bad_button).setOnClickListener { nav(\"Nope\") }\n"
      "    findViewById<Button>(R.id.extra_button).setOnClickListener { navController.navigate(R.id.extra) }\n"
      "    findViewById<Button>(R.id.fq_button).setOnClickListener { navController.navigate(R.id.fq) }\n"
      "  }\n"
      "}\n") == 0);
    CHECK(write_joined(pkgdir, "DetailActivity.kt",
      "package com.example.app\n"
      "import android.app.Activity\n"
      "import android.os.Bundle\n"
      "class DetailActivity : Activity() {\n"
      "  override fun onCreate(savedInstanceState: Bundle?) {\n"
      "    super.onCreate(savedInstanceState)\n"
      "    setContentView(R.layout.activity_detail)\n"
      "  }\n"
      "}\n") == 0);
    CHECK(write_joined(layoutdir, "activity_main.xml",
      "<LinearLayout "
      "xmlns:android=\"http://schemas.android.com/apk/res/android\">\n"
      "  <Button android:id=\"@+id/open_button\" "
      "android:text=\"Open\" />\n"
      "  <Button android:id=\"@+id/main_button\" "
      "android:text=\"Main\" />\n"
      "  <Button android:id=\"@+id/bad_button\" "
      "android:text=\"Bad\" />\n"
      "  <Button android:id=\"@+id/extra_button\" "
      "android:text=\"Go extra\" />\n"
      "  <Button android:id=\"@+id/fq_button\" "
      "android:text=\"Go fq\" />\n"
      "</LinearLayout>\n") == 0);
    CHECK(write_joined(layoutdir, "activity_detail.xml",
      "<LinearLayout "
      "xmlns:android=\"http://schemas.android.com/apk/res/android\">\n"
      "  <TextView android:text=\"Detail\" />\n"
      "</LinearLayout>\n") == 0);
    CHECK(write_joined(navdir, "nav_graph.xml",
      "<navigation "
      "xmlns:android=\"http://schemas.android.com/apk/res/android\">\n"
      "  <fragment android:id=\"@+id/extra\" "
      "android:name=\"com.example.Extra\" />\n"
      "  <fragment android:id=\"@+id/fq\" "
      "android:name=\"com.example.DetailActivity\" />\n"
      "</navigation>\n") == 0);
    CHECK(write_joined(srcdir, "AndroidManifest.xml",
      "<manifest "
      "xmlns:android=\"http://schemas.android.com/apk/res/android\"\n"
      "  package=\"com.example.app\">\n"
      "  <application>\n"
      "    <activity android:name=\".MainActivity\">\n"
      "      <intent-filter>\n"
      "        <action android:name=\"android.intent.action.MAIN\" />\n"
      "        <category android:name=\"android.intent.category.LAUNCHER\" />\n"
      "      </intent-filter>\n"
      "    </activity>\n"
      "    <activity android:name=\".DetailActivity\" />\n"
      "  </application>\n"
      "</manifest>\n") == 0);
    p = load_project(toml);
    CHECK(p != NULL);
    if (p != NULL) {
      ccb_str tree;
      ccb_str json;
      errors = an_project_diagnose(p);
      // Main + Detail + one node for Extra; the fq destination
      // matches the Detail screen and adds no node, and the
      // manifest MainActivity adds no node either.
      CHECK(p->nscreens == 3);
      extra = find_screen(p, "Extra");
      CHECK(extra != NULL && extra->graph_only == 1);
      CHECK(extra != NULL && extra->nedges == 0);
      CHECK(find_screen(p, "MainActivity") == NULL);
      // Exactly one P1005, for the true unknown "Nope"; the
      // suffix-matched, graph-matched, and manifest-matched
      // targets all pass.
      CHECK(diag_count(p, "CCB-P1005") == 1);
      CHECK(diag_message_contains(p, "CCB-P1005", "Nope") == 1);
      CHECK(errors == 1);
      // No empty-screen warning for the graph node, and no
      // unreachable warning: every screen is reachable.
      CHECK(diag_count(p, "CCB-P1007") == 0);
      CHECK(diag_count(p, "CCB-P1006") == 0);
      main_screen = find_screen(p, "Main");
      CHECK(main_screen != NULL);
      e = find_edge(main_screen, "Open");
      CHECK(e != NULL && e->target != NULL &&
        strcmp(e->target, "DetailActivity") == 0);
      e = find_edge(main_screen, "Go extra");
      CHECK(e != NULL && e->target != NULL &&
        strcmp(e->target, "Extra") == 0);
      e = find_edge(main_screen, "Go fq");
      CHECK(e != NULL && e->target != NULL &&
        strcmp(e->target, "DetailActivity") == 0);
      ccb_str_init(&tree);
      an_render_logic_tree(&tree, p);
      CHECK(ccb_test_contains(tree.buf, "Extra [graph]"));
      ccb_str_free(&tree);
      ccb_str_init(&json);
      an_project_json(&json, p);
      CHECK(ccb_test_contains(json.buf, "\"graph_only\":true"));
      CHECK(ccb_test_contains(json.buf, "\"name\":\"Extra\""));
      ccb_str_free(&json);
      an_project_free(p);
    }
    free(proj);
    free(toml);
    free(layoutdir);
    free(navdir);
    free(srcdir);
    free(ktdir);
    free(pkgdir);
  }

  // (4) Fallback discovery end-to-end: a set res root must still
  // find the layout onClick and the nav-graph destination.
  {
    char scratch[64];
    ccb_test_tmpdir(scratch, sizeof scratch, "ca");
    char *proj = NULL;
    char *toml = NULL;
    char *flowdir = NULL;
    char *stylesdir = NULL;
    char *layoutdir = NULL;
    char *navdir = NULL;
    char *valuesdir = NULL;
    char *srcdir = NULL;
    an_analysis *p = NULL;
    an_screen *home = NULL;
    an_edge *e = NULL;
    long errors = 0;
    proj = join2(scratch, "proj");
    flowdir = join2(proj, "flow");
    stylesdir = join2(proj, "styles");
    layoutdir = join2(proj, "res/layout");
    navdir = join2(proj, "res/navigation");
    valuesdir = join2(proj, "res/values");
    srcdir = join2(proj, "src/main");
    mkdir_one(proj);
    mkdir_one(flowdir);
    mkdir_one(stylesdir);
    mkdir_joined(proj, "res");
    mkdir_one(layoutdir);
    mkdir_one(navdir);
    mkdir_one(valuesdir);
    mkdir_joined(proj, "src");
    mkdir_one(srcdir);
    toml = join2(proj, "ccb.toml");
    CHECK(write_all(toml,
      "ccb_version = 1\n"
      "[project]\n"
      "name = \"chunk-a-fb\"\n"
      "package = \"com.example.fb\"\n"
      "version = \"1.0\"\n"
      "version_code = 1\n"
      "min_sdk = 26\n"
      "target_sdk = 35\n"
      "compile_sdk = 35\n"
      "[paths]\n"
      "res = \"res\"\n"
      "manifest = \"src/main/AndroidManifest.xml\"\n") == 0);
    CHECK(write_joined(flowdir, "Home.kt",
      "fun Home() {\n"
      "  Column { Button(\"Open detail\") Button(\"Graph\") }\n"
      "}\n"
      "fun openDetail(v: View) { nav(\"Detail\") }\n"
      "fun openGraph(v: View) { navController.navigate(R.id.detail) }\n"
      "fun Detail() {\n"
      "  Column { Text(\"Detail\") }\n"
      "}\n") == 0);
    CHECK(write_joined(layoutdir, "activity_main.xml",
      "<LinearLayout "
      "xmlns:android=\"http://schemas.android.com/apk/res/android\">\n"
      "  <Button android:id=\"@+id/detailButton\" "
      "android:onClick=\"openDetail\" android:text=\"Open detail\" />\n"
      "  <Button android:id=\"@+id/gButton\" "
      "android:onClick=\"openGraph\" android:text=\"Graph\" />\n"
      "</LinearLayout>\n") == 0);
    CHECK(write_joined(navdir, "nav_graph.xml",
      "<navigation "
      "xmlns:android=\"http://schemas.android.com/apk/res/android\">\n"
      "  <fragment android:id=\"@+id/detail\" "
      "android:name=\"Detail\" />\n"
      "</navigation>\n") == 0);
    CHECK(write_joined(valuesdir, "strings.xml",
      "<resources><string name=\"app_name\">Fallback</string>"
      "</resources>\n") == 0);
    CHECK(write_joined(srcdir, "AndroidManifest.xml",
      "<manifest />\n") == 0);
    CHECK(write_joined(stylesdir, "common.css",
      "screen { padding: 0px; }\n") == 0);
    p = load_project(toml);
    CHECK(p != NULL);
    if (p != NULL) {
      errors = an_project_diagnose(p);
      CHECK(p->nscreens == 2);
      CHECK(errors == 0);
      CHECK(diag_count(p, "CCB-P1005") == 0);
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      // The layout fallback supplied the onClick edge; the
      // graph fallback supplied the navigate(R.id.detail) edge.
      e = find_edge(home, "Open detail");
      CHECK(errors == 0);
      CHECK(diag_count(p, "CCB-P1005") == 0);
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      // The layout fallback supplied the onClick edge; the
      // graph fallback supplied the navigate(R.id.detail) edge.
      e = find_edge(home, "Open detail");
      CHECK(e != NULL && e->target != NULL &&
        strcmp(e->target, "Detail") == 0);
      e = find_edge(home, "Graph");
      CHECK(e != NULL && e->target != NULL &&
        strcmp(e->target, "Detail") == 0);
      an_project_free(p);
    }
    free(proj);
    free(toml);
    free(flowdir);
    free(stylesdir);
    free(layoutdir);
    free(navdir);
    free(valuesdir);
    free(srcdir);
  }

  // (5) An @string button label resolves the same way for the
  // wireframe box and the onClick edge: the edge still attaches
  // on the resolved text, with no P1021. Before the fix the
  // wireframe label stayed raw while the edge stayed raw too;
  // resolving one side only would drop the edge.
  {
    char scratch[64];
    ccb_test_tmpdir(scratch, sizeof scratch, "ca");
    char *proj = NULL;
    char *toml = NULL;
    char *flowdir = NULL;
    char *stylesdir = NULL;
    char *layoutdir = NULL;
    char *navdir = NULL;
    char *valuesdir = NULL;
    char *srcdir = NULL;
    an_analysis *p = NULL;
    an_screen *home = NULL;
    an_edge *e = NULL;
    long errors = 0;
    proj = join2(scratch, "proj");
    flowdir = join2(proj, "flow");
    stylesdir = join2(proj, "styles");
    layoutdir = join2(proj, "res/layout");
    navdir = join2(proj, "res/navigation");
    valuesdir = join2(proj, "res/values");
    srcdir = join2(proj, "src/main");
    mkdir_one(proj);
    mkdir_one(flowdir);
    mkdir_one(stylesdir);
    mkdir_joined(proj, "res");
    mkdir_one(layoutdir);
    mkdir_one(navdir);
    mkdir_one(valuesdir);
    mkdir_joined(proj, "src");
    mkdir_one(srcdir);
    toml = join2(proj, "ccb.toml");
    CHECK(write_all(toml,
      "ccb_version = 1\n"
      "[project]\n"
      "name = \"chunk-a-label\"\n"
      "package = \"com.example.lb\"\n"
      "version = \"1.0\"\n"
      "version_code = 1\n"
      "min_sdk = 26\n"
      "target_sdk = 35\n"
      "compile_sdk = 35\n"
      "[paths]\n"
      "res = \"res\"\n"
      "manifest = \"src/main/AndroidManifest.xml\"\n") == 0);
    CHECK(write_joined(flowdir, "Home.kt",
      "fun Home() {\n"
      "  Column { Button(\"Open detail\") }\n"
      "}\n"
      "fun openDetail(v: View) { nav(\"Detail\") }\n"
      "fun Detail() {\n"
      "  Column { Text(\"Detail\") }\n"
      "}\n") == 0);
    CHECK(write_joined(layoutdir, "activity_main.xml",
      "<LinearLayout "
      "xmlns:android=\"http://schemas.android.com/apk/res/android\">\n"
      "  <Button android:id=\"@+id/detailButton\" "
      "android:onClick=\"openDetail\" android:text=\"@string/open\" />\n"
      "</LinearLayout>\n") == 0);
    CHECK(write_joined(navdir, "nav_graph.xml",
      "<navigation "
      "xmlns:android=\"http://schemas.android.com/apk/res/android\">\n"
      "  <fragment android:id=\"@+id/detail\" "
      "android:name=\"Detail\" />\n"
      "</navigation>\n") == 0);
    CHECK(write_joined(valuesdir, "strings.xml",
      "<resources><string name=\"app_name\">Labels</string>"
      "<string name=\"open\">Open detail</string>"
      "</resources>\n") == 0);
    CHECK(write_joined(srcdir, "AndroidManifest.xml",
      "<manifest />\n") == 0);
    CHECK(write_joined(stylesdir, "common.css",
      "screen { padding: 0px; }\n") == 0);
    p = load_project(toml);
    CHECK(p != NULL);
    if (p != NULL) {
      errors = an_project_diagnose(p);
      CHECK(p->nscreens == 2);
      CHECK(errors == 0);
      CHECK(diag_count(p, "CCB-P1021") == 0);
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      // The onClick edge attaches on the resolved label, not the
      // raw "@string/open" reference.
      e = find_edge(home, "Open detail");
      CHECK(e != NULL && e->target != NULL &&
        strcmp(e->target, "Detail") == 0);
      e = find_edge(home, "@string/open");
      CHECK(e == NULL);
      an_project_free(p);
    }
    free(proj);
    free(toml);
    free(flowdir);
    free(stylesdir);
    free(layoutdir);
    free(navdir);
    free(valuesdir);
    free(srcdir);
  }

  TEST_MAIN_END();
}
