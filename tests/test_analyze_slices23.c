// Tests for CCB preview Slices 2 and 3 (docs/preview.md): conditional
// nav -> branch-annotated edges, literal arguments on handler edges,
// XML android:onClick handlers, and NavController navigate() through
// a nav graph. Unknown cases assert an unknown edge or a warning,
// never a guessed destination. Checked-in fixtures live under
// tests/fixtures/preview/{branches,litargs,onclick,navgraph}/; the
// remaining cases use scratch projects (mkdtemp). All paths derive
// from __FILE__ for fixtures; scratch tests never depend on the
// working dir.
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_analyze.h"
#include "ccb_config.h"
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

static int write_all(const char *path, const char *data) {
  FILE *f = fopen(path, "wb");
  if (f == NULL) {
    return -1;
  }
  if (fwrite(data, 1, strlen(data), f) != strlen(data)) {
    fclose(f);
    return -1;
  }
  return fclose(f) == 0 ? 0 : -1;
}

static char *join2(const char *a, const char *b) {
  ccb_str s;
  char *out = NULL;
  ccb_str_init(&s);
  ccb_str_append(&s, a);
  ccb_str_append(&s, "/");
  ccb_str_append(&s, b);
  out = ccb_xstrdup(s.buf);
  ccb_str_free(&s);
  return out;
}

static char *fixture_toml_path(const char *subdir) {
  ccb_str dir;
  ccb_str path;
  FILE *f = NULL;
  ccb_str_init(&dir);
  test_dir(&dir);
  ccb_str_init(&path);
  ccb_str_append(&path, dir.buf != NULL ? dir.buf : ".");
  ccb_str_append(&path, "/fixtures/preview/");
  ccb_str_append(&path, subdir);
  ccb_str_append(&path, "/ccb.toml");
  f = fopen(path.buf != NULL ? path.buf : "", "rb");
  if (f != NULL) {
    fclose(f);
    {
      char *out = ccb_xstrdup(path.buf);
      ccb_str_free(&path);
      ccb_str_free(&dir);
      return out;
    }
  }
  ccb_str_free(&path);
  ccb_str_free(&dir);
  {
    ccb_str fallback;
    ccb_str_init(&fallback);
    ccb_str_append(&fallback, "tests/fixtures/preview/");
    ccb_str_append(&fallback, subdir);
    ccb_str_append(&fallback, "/ccb.toml");
    {
      char *out = ccb_xstrdup(fallback.buf);
      ccb_str_free(&fallback);
      return out;
    }
  }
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
  for (i = 0; i < p->nscreens; i++) {
    if (p->screens[i]->name != NULL &&
        strcmp(p->screens[i]->name, name) == 0) {
      return p->screens[i];
    }
  }
  return NULL;
}

static int has_edge(an_screen *s, const char *from, const char *target) {
  size_t i = 0;
  if (s == NULL) {
    return 0;
  }
  for (i = 0; i < s->nedges; i++) {
    an_edge *e = &s->edges[i];
    int same_target = (target == NULL && e->target == NULL) ||
      (target != NULL && e->target != NULL &&
       strcmp(e->target, target) == 0);
    if (strcmp(e->from, from) == 0 && same_target) {
      return 1;
    }
  }
  return 0;
}

static int has_edge_branch(an_screen *s, const char *from,
    const char *target, const char *branch) {
  size_t i = 0;
  if (s == NULL) {
    return 0;
  }
  for (i = 0; i < s->nedges; i++) {
    an_edge *e = &s->edges[i];
    int same_target = (target == NULL && e->target == NULL) ||
      (target != NULL && e->target != NULL &&
       strcmp(e->target, target) == 0);
    int same_branch = (branch == NULL && e->branch == NULL) ||
      (branch != NULL && e->branch != NULL &&
       strcmp(e->branch, branch) == 0);
    if (strcmp(e->from, from) == 0 && same_target && same_branch) {
      return 1;
    }
  }
  return 0;
}

// True when the edge from `from` to `target` (first match) has the
// given unknown flag.
static int edge_unknown_is(an_screen *s, const char *from,
    const char *target, int want) {
  size_t i = 0;
  if (s == NULL) {
    return 0;
  }
  for (i = 0; i < s->nedges; i++) {
    an_edge *e = &s->edges[i];
    int same_target = (target == NULL && e->target == NULL) ||
      (target != NULL && e->target != NULL &&
       strcmp(e->target, target) == 0);
    if (strcmp(e->from, from) == 0 && same_target) {
      return e->unknown == want;
    }
  }
  return 0;
}

static int has_edge_from(an_screen *s, const char *from) {
  size_t i = 0;
  if (s == NULL) {
    return 0;
  }
  for (i = 0; i < s->nedges; i++) {
    if (strcmp(s->edges[i].from, from) == 0) {
      return 1;
    }
  }
  return 0;
}

// The edge from `from` to `target` (first match) carries exactly
// these args: count + per-arg literal-or-NULL equality.
static int edge_args_is(an_screen *s, const char *from,
    const char *target, const char **args, size_t nargs) {
  size_t i = 0;
  size_t k = 0;
  if (s == NULL) {
    return 0;
  }
  for (i = 0; i < s->nedges; i++) {
    an_edge *e = &s->edges[i];
    int same_target = (target == NULL && e->target == NULL) ||
      (target != NULL && e->target != NULL &&
       strcmp(e->target, target) == 0);
    if (strcmp(e->from, from) != 0 || !same_target) {
      continue;
    }
    if (e->nargs != nargs) {
      return 0;
    }
    for (k = 0; k < nargs; k++) {
      int same = (args[k] == NULL && e->args[k] == NULL) ||
        (args[k] != NULL && e->args[k] != NULL &&
         strcmp(e->args[k], args[k]) == 0);
      if (!same) {
        return 0;
      }
    }
    return 1;
  }
  return 0;
}

// Build a scratch project: flow text, an optional layout XML file,
// and an optional nav-graph XML file. Layout and graph live under
// res/ and are found via [paths] res. Returns the malloc'd project
// dir, or NULL.
static char *make_scratch2(const char *flow,
    const char *layout, const char *graph) {
  char buf[64];
  ccb_test_tmpdir(buf, sizeof buf, "s23");
  char *sub = NULL;
  char *path = NULL;
  ccb_str toml;
  char *dir = ccb_xstrdup(buf);
  sub = join2(dir, "flow");
  mkdir(sub, 0777);
  free(sub);
  sub = join2(dir, "styles");
  mkdir(sub, 0777);
  free(sub);
  sub = join2(dir, "res");
  mkdir(sub, 0777);
  free(sub);
  sub = join2(dir, "res/layout");
  mkdir(sub, 0777);
  free(sub);
  sub = join2(dir, "res/navigation");
  mkdir(sub, 0777);
  free(sub);
  sub = join2(dir, "src");
  mkdir(sub, 0777);
  free(sub);
  sub = join2(dir, "src/main");
  mkdir(sub, 0777);
  free(sub);
  ccb_str_init(&toml);
  ccb_str_append(&toml,
    "ccb_version = 1\n"
    "[project]\n"
    "name = \"scratch\"\n"
    "package = \"com.example.scratch\"\n"
    "version = \"1.0\"\n"
    "version_code = 1\n"
    "min_sdk = 26\n"
    "target_sdk = 35\n"
    "compile_sdk = 35\n"
    "[paths]\n"
    "manifest = \"src/main/AndroidManifest.xml\"\n"
    "res = \"res\"\n");
  path = join2(dir, "ccb.toml");
  if (write_all(path, toml.buf) != 0) {
    free(path);
    ccb_str_free(&toml);
    return dir;
  }
  free(path);
  ccb_str_free(&toml);
  path = join2(dir, "src/main/AndroidManifest.xml");
  if (write_all(path, "<manifest />\n") != 0) {
    free(path);
    return dir;
  }
  free(path);
  path = join2(dir, "flow/Home.kt");
  if (write_all(path, flow) != 0) {
    free(path);
    return dir;
  }
  free(path);
  path = join2(dir, "styles/common.css");
  if (write_all(path, "screen { padding: 0px; }\n") != 0) {
    free(path);
    return dir;
  }
  free(path);
  if (layout != NULL) {
    path = join2(dir, "res/layout/activity_main.xml");
    if (write_all(path, layout) != 0) {
      free(path);
      return dir;
    }
    free(path);
  }
  if (graph != NULL) {
    path = join2(dir, "res/navigation/nav_graph.xml");
    if (write_all(path, graph) != 0) {
      free(path);
      return dir;
    }
    free(path);
  }
  return dir;
}

static an_analysis *load_scratch(char *dir) {
  char *toml = join2(dir, "ccb.toml");
  an_analysis *p = load_project(toml);
  free(toml);
  return p;
}

static void append_targets(char *dir) {
  char *path = join2(dir, "flow/Home.kt");
  FILE *f = fopen(path, "ab");
  if (f != NULL) {
    fwrite("fun Detail() { Column { Text(\"Detail\") } }\n"
      "fun Form() { Column { Text(\"Form\") } }\n"
      "fun DetailActivity() { Column { Text(\"Detail activity\") } }\n",
      1, strlen("fun Detail() { Column { Text(\"Detail\") } }\n"
      "fun Form() { Column { Text(\"Form\") } }\n"
      "fun DetailActivity() { Column { Text(\"Detail activity\") } }\n"),
      f);
    fclose(f);
  }
  free(path);
}

static const char *k_graph =
  "<navigation xmlns:android=\"http://schemas.android.com/apk/res/android\">\n"
  "  <fragment android:id=\"@+id/detail\" android:name=\"com.example.Detail\" />\n"
  "  <fragment android:id=\"@+id/form\" android:name=\"com.example.Form\" />\n"
  "</navigation>\n";

int main(void) {
  // --- Fixture: conditional branches (if/else, when, else-if
  // chain, startActivity in a branch, named handler with a branch).
  // The declared scan is flat: every direct nav() inside an
  // inline onClick lambda becomes an unconditional edge, so the
  // conditions are not annotated here; the startActivity and the
  // helper call produce no edge. Branch annotation lives in the
  // real-mode case in test_analyze_phase2.c.
  {
    char *toml = fixture_toml_path("branches");
    an_analysis *p = load_project(toml);
    an_screen *home = NULL;
    ccb_str tree;
    ccb_str json;
    CHECK(p != NULL);
    if (p != NULL) {
      (void)an_project_diagnose(p);
      CHECK(p->nscreens == 4);
      CHECK(find_screen(p, "onNamed") == NULL);
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 7);
        CHECK(has_edge_branch(home, "Cond", "Detail", NULL));
        CHECK(has_edge_branch(home, "Cond", "Form", NULL));
        CHECK(has_edge_branch(home, "When", "Detail", NULL));
        CHECK(has_edge_branch(home, "When", "Form", NULL));
        CHECK(has_edge_branch(home, "Chain", "Detail", NULL));
        CHECK(has_edge_branch(home, "Chain", "Form", NULL));
        CHECK(has_edge_branch(home, "Nested", "Detail", NULL));
        CHECK(!has_edge_from(home, "Act"));
        CHECK(!has_edge_from(home, "Named"));
      }
      ccb_str_init(&tree);
      an_render_logic_tree(&tree, p);
      CHECK(ccb_test_contains(tree.buf,
        "-> Detail via \"Cond\""));
      CHECK(ccb_test_contains(tree.buf,
        "-> Form via \"When\""));
      ccb_str_free(&tree);
      ccb_str_init(&json);
      an_project_json(&json, p);
      CHECK(ccb_test_contains(json.buf, "\"from\":\"Cond\",\"target\":\"Detail\""));
      CHECK(ccb_test_contains(json.buf, "\"from\":\"When\",\"target\":\"Form\""));
      ccb_str_free(&json);
      an_project_free(p);
    }
    free(toml);
  }
  // --- Fixture: literal arguments on handler edges.
  {
    char *toml = fixture_toml_path("litargs");
    an_analysis *p = load_project(toml);
    an_screen *home = NULL;
    ccb_str tree;
    const char *a_args[] = { "note-42" };
    const char *b_args[] = { "id = 7" };
    const char *c_args[] = { NULL };
    const char *d_args[] = { "note-42" };
    CHECK(p != NULL);
    if (p != NULL) {
      (void)an_project_diagnose(p);
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 4);
        CHECK(edge_args_is(home, "A", "Detail", a_args, 1));
        CHECK(edge_args_is(home, "B", "Detail", b_args, 1));
        CHECK(edge_args_is(home, "C", "Detail", c_args, 1));
        CHECK(edge_args_is(home, "D", NULL, d_args, 1));
        CHECK(edge_unknown_is(home, "A", "Detail", 0));
        CHECK(edge_unknown_is(home, "D", NULL, 1));
      }
      ccb_str_init(&tree);
      an_render_logic_tree(&tree, p);
      CHECK(ccb_test_contains(tree.buf, "-> Detail(\"note-42\") via \"A\""));
      CHECK(ccb_test_contains(tree.buf, "-> Detail(id = 7) via \"B\""));
      CHECK(ccb_test_contains(tree.buf, "-> Detail(unknown) via \"C\""));
      CHECK(ccb_test_contains(tree.buf, "-> unknown(\"note-42\") via \"D\""));
      ccb_str_free(&tree);
      an_project_free(p);
    }
    free(toml);
  }
  // --- Fixture: XML android:onClick (Button + AppCompatButton
  // suffix rule, @id/ and @+id/ forms, branch inside an onClick
  // handler, unbound button -> P1019, label in no screen -> P1021,
  // bound method with no fun -> silence, no-nav handler -> silence,
  // onClick on a non-Button element -> ignored entirely).
  {
    char *toml = fixture_toml_path("onclick");
    an_analysis *p = load_project(toml);
    an_screen *home = NULL;
    CHECK(p != NULL);
    if (p != NULL) {
      long errors = an_project_diagnose(p);
      CHECK(errors == 0);
      CHECK(p->nscreens == 3);
      CHECK(find_screen(p, "onOpenClick") == NULL);
      CHECK(find_screen(p, "onNewClick") == NULL);
      CHECK(find_screen(p, "onGhostClick") == NULL);
      CHECK(find_screen(p, "onSilentClick") == NULL);
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 2);
        CHECK(has_edge_branch(home, "Open note", "Detail", NULL));
        CHECK(has_edge_branch(home, "New note", "Form",
          "if ready: then"));
        CHECK(!has_edge_from(home, "Silent"));
        CHECK(!has_edge_from(home, "Missing button"));
      }
      CHECK(diag_count(p, "CCB-P1019") == 1);
      CHECK(diag_message_contains(p, "CCB-P1019", "stray_button"));
      CHECK(diag_count(p, "CCB-P1021") == 1);
      CHECK(diag_message_contains(p, "CCB-P1021", "onGhostClick"));
      CHECK(diag_message_contains(p, "CCB-P1021", "Missing button"));
      CHECK(an_diag_is_error("CCB-P1021") == 0);
      an_project_free(p);
    }
    free(toml);
  }
  // --- Fixture: NavController navigate() through a nav graph.
  // The declared scan only handles nav()/navigateTo(), so
  // navigate() inside inline onClick lambdas records no edge;
  // the graph is exercised through bound real-mode handlers
  // (see the real-mode case in test_analyze_phase2.c). The
  // navigate() outside a handler is still not an edge.
  {
    char *toml = fixture_toml_path("navgraph");
    an_analysis *p = load_project(toml);
    an_screen *home = NULL;
    CHECK(p != NULL);
    if (p != NULL) {
      long errors = an_project_diagnose(p);
      CHECK(errors == 0);
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 0);
        CHECK(!has_edge_from(home, "A"));
        CHECK(!has_edge_from(home, "B"));
        CHECK(!has_edge_from(home, "C"));
        CHECK(!has_edge_from(home, "D"));
        CHECK(!has_edge_from(home, "E"));
        CHECK(!has_edge_from(home, "Home"));
      }
      an_project_free(p);
    }
    free(toml);
  }
  // --- Scratch: navigate() inside an inline onClick lambda is
  // not a declared nav (the declared scan only handles nav() /
  // navigateTo()): no edge, never a guess, no crash — with or
  // without a graph file. Graph navigation needs a bound handler;
  // see the real-mode case in test_analyze_phase2.c.
  {
    char *dir = make_scratch2(
      "fun Home() {\n"
      "  Column { Button(\"A\", onClick = { navController.navigate(R.id.detail) }) }\n"
      "}\n",
      NULL, NULL);
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    append_targets(dir);
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 0);
      }
      an_project_free(p);
    }
    free(dir);
  }
  // --- Scratch: navigate() with a non-literal destination, and
  // navigate() with literal arguments, through a graph file: still
  // no declared edge.
  {
    char *dir = make_scratch2(
      "fun Home() {\n"
      "  Column { Button(\"A\", onClick = { navController.navigate(destId) }) Button(\"B\", onClick = { navController.navigate(R.id.detail, \"note-42\") }) }\n"
      "}\n",
      NULL, k_graph);
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    append_targets(dir);
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 0);
      }
      an_project_free(p);
    }
    free(dir);
  }
  // --- Scratch: nav graph present under [paths] res, navigate()
  // still not a declared edge.
  {
    char *dir = make_scratch2(
      "fun Home() {\n"
      "  Column { Button(\"A\", onClick = { navController.navigate(R.id.form) }) }\n"
      "}\n",
      NULL, k_graph);
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    append_targets(dir);
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 0);
      }
      an_project_free(p);
    }
    free(dir);
  }
  // --- Scratch: nested conditionals in inline onClick lambdas:
  // the declared scan is flat, so each direct nav() becomes an
  // unconditional edge (labels compound only in the handler-body
  // scan; see the real-mode case in test_analyze_phase2.c).
  {
    char *dir = make_scratch2(
      "fun Home() {\n"
      "  Column { Button(\"A\", onClick = { if (x) { if (y) { nav(\"Detail\") } } }) Button(\"B\", onClick = { if (x) nav(\"Detail\") else nav(\"Form\") }) Button(\"C\", onClick = { when (s) { is Ready -> run { nav(\"Detail\") } } }) }\n"
      "}\n",
      NULL, NULL);
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    append_targets(dir);
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 4);
        CHECK(has_edge_branch(home, "A", "Detail", NULL));
        CHECK(has_edge_branch(home, "B", "Detail", NULL));
        CHECK(has_edge_branch(home, "B", "Form", NULL));
        CHECK(has_edge_branch(home, "C", "Detail", NULL));
      }
      an_project_free(p);
    }
    free(dir);
  }
  // --- Scratch: declared edges plus unbound identifier handlers
  // for branch edges: the declared edges stand, no P1020 (the
  // derived handlers are unbound, so there are no derived edges),
  // one P1019 per unbound receiver.
  {
    char *dir = make_scratch2(
      "fun Home() {\n"
      "  Column { Button(\"Same\", onClick = { nav(\"Detail\") }) Button(\"Diff\", onClick = { nav(\"Form\") }) }\n"
      "  sameButton.setOnClickListener { if (ready) { nav(\"Detail\") } }\n"
      "  diffButton.setOnClickListener { if (ready) { nav(\"Detail\") } }\n"
      "}\n",
      NULL, NULL);
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    append_targets(dir);
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 2);
        CHECK(has_edge(home, "Same", "Detail"));
        CHECK(has_edge(home, "Diff", "Form"));
        CHECK(!has_edge(home, "Diff", "Detail"));
      }
      CHECK(diag_count(p, "CCB-P1019") == 2);
      CHECK(diag_count(p, "CCB-P1020") == 0);
      an_project_free(p);
    }
    free(dir);
  }
  // --- Scratch: layout comment containing a Button tag is not
  // parsed, and an onClick handler with no nav is silent.
  {
    char *dir = make_scratch2(
      "fun Home() {\n"
      "  Column { Button(\"Open note\") Button(\"Quiet\") }\n"
      "}\n"
      "fun onOpenClick(v: View) { nav(\"Detail\") }\n"
      "fun onQuietClick(v: View) { }\n"
      "fun onCommentClick(v: View) { nav(\"Form\") }\n",
      "<LinearLayout xmlns:android=\"http://schemas.android.com/apk/res/android\">\n"
      "  <!-- <Button android:id=\"@+id/comment_button\" android:onClick=\"onCommentClick\" /> -->\n"
      "  <Button android:id=\"@+id/open_button\" android:onClick=\"onOpenClick\" android:text=\"Open note\" />\n"
      "  <Button android:id=\"@+id/quiet_button\" android:onClick=\"onQuietClick\" android:text=\"Quiet\" />\n"
      "</LinearLayout>\n",
      NULL);
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    append_targets(dir);
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 1);
        CHECK(has_edge(home, "Open note", "Detail"));
        CHECK(!has_edge(home, "Open note", "Form"));
        CHECK(!has_edge_from(home, "Quiet"));
      }
      CHECK(diag_count(p, "CCB-P1019") == 0);
      CHECK(diag_count(p, "CCB-P1021") == 0);
      an_project_free(p);
    }
    free(dir);
  }
  TEST_MAIN_END();
}
