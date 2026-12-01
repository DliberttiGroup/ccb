// Tests for Slice 1 click-handler edges (docs/preview.md): inline
// onClick lambdas, named handlers via a helper call, and
// startActivity class literals. Identifier receivers
// (setOnClickListener / onClick assignment) have no binding table
// any more, so they warn CCB-P1019 and record no edge. Each unknown
// case asserts an unknown edge or the unbound warning, never a
// guessed destination. The checked-in fixture lives under
// tests/fixtures/preview/handlers/; the remaining cases use scratch
// projects (mkdtemp) so every handler variation is self-contained.
// All paths derive from __FILE__ for the fixture; scratch tests
// never depend on the working dir.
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

static char *fixture_toml_path(void) {
  ccb_str dir;
  ccb_str path;
  FILE *f = NULL;
  ccb_str_init(&dir);
  test_dir(&dir);
  ccb_str_init(&path);
  ccb_str_append(&path, dir.buf != NULL ? dir.buf : ".");
  ccb_str_append(&path, "/fixtures/preview/handlers/ccb.toml");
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
  return ccb_xstrdup("tests/fixtures/preview/handlers/ccb.toml");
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

// True when the screen has an edge from `from` to `target`
// (target NULL matches an unknown edge).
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

// True when the screen has an edge from `from` to `target` whose
// branch annotation is exactly `branch` (NULL matches an
// unconditional edge).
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

// Build a scratch project: flow text only. Returns the malloc'd
// project dir, or NULL.
static char *make_scratch(const char *flow) {
  char buf[64];
  ccb_test_tmpdir(buf, sizeof buf, "hand");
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
    "manifest = \"src/main/AndroidManifest.xml\"\n");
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
  return dir;
}

static an_analysis *load_scratch(char *dir) {
  char *toml = join2(dir, "ccb.toml");
  an_analysis *p = load_project(toml);
  free(toml);
  return p;
}

// Every scratch flow below declares Detail/Form targets so a
// missing-target error never masks the handler assertion.
static const char *k_targets =
  "fun Detail() { Column { Text(\"Detail\") } }\n"
  "fun Form() { Column { Text(\"Form\") } }\n";

int main(void) {
  // --- Checked-in fixture: inline onClick lambdas for the
  // declared edges, identifier handlers (unbound now: no binding
  // table) for the named handler, the startActivity literal, and
  // the stray receiver. The named handler fun is NOT a screen.
  {
    char *toml = fixture_toml_path();
    an_analysis *p = load_project(toml);
    an_screen *home = NULL;
    ccb_str tree;
    ccb_str json;
    long errors = 0;
    CHECK(p != NULL);
    if (p != NULL) {
      errors = an_project_diagnose(p);
      CHECK(errors == 0);
      CHECK(p->nscreens == 4);
      CHECK(find_screen(p, "onOpenClick") == NULL);
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 2);
        CHECK(has_edge(home, "Open note", "Detail"));
        CHECK(has_edge(home, "Detail button", "Form"));
        CHECK(!has_edge_from(home, "strayButton"));
      }
      // Three unbound-handler warnings, one per receiver.
      CHECK(diag_count(p, "CCB-P1019") == 3);
      CHECK(diag_message_contains(p, "CCB-P1019", "namedButton"));
      CHECK(diag_message_contains(p, "CCB-P1019", "activityButton"));
      CHECK(diag_message_contains(p, "CCB-P1019", "strayButton"));
      // Derived edges render exactly like declared ones: the tree
      // line and the JSON edge carry no derived marker.
      ccb_str_init(&tree);
      an_render_logic_tree(&tree, p);
      CHECK(ccb_test_contains(tree.buf, "-> Detail via \"Open note\""));
      ccb_str_free(&tree);
      ccb_str_init(&json);
      an_project_json(&json, p);
      CHECK(ccb_test_contains(json.buf, "\"from\":\"Open note\",\"target\":\"Detail\""));
      CHECK(!ccb_test_contains(json.buf, "derived"));
      ccb_str_free(&json);
      an_project_free(p);
    }
    free(toml);
  }
  // --- CCB-P1019 stays a warning, never an error.
  {
    char *toml = fixture_toml_path();
    an_analysis *p = load_project(toml);
    long errors = 0;
    CHECK(p != NULL);
    if (p != NULL) {
      errors = an_project_diagnose(p);
      CHECK(errors == 0);
      CHECK(diag_count(p, "CCB-P1019") == 3);
      CHECK(an_diag_is_error("CCB-P1019") == 0);
      CHECK(an_diag_is_error("CCB-P1020") == 0);
      an_project_free(p);
    }
    free(toml);
  }
  // --- (b) Parenthesized listener form, plus a chained receiver
  // (binding.views.openButton resolves to the last identifier).
  // No binding table exists any more, so both attachments are
  // unbound: one P1019, deduped by (screen, receiver), no edges.
  {
    char *dir = make_scratch(
      "fun Home() {\n"
      "  Column { Button(\"Open note\") Button(\"Chained\") }\n"
      "  openButton.setOnClickListener({ nav(\"Detail\") })\n"
      "  views.openButton.setOnClickListener { nav(\"Form\") }\n"
      "}\n");
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    // Append the target screens to the flow file for this case.
    {
      char *path = join2(dir, "flow/Home.kt");
      FILE *f = fopen(path, "ab");
      if (f != NULL) {
        fwrite(k_targets, 1, strlen(k_targets), f);
        fclose(f);
      }
      free(path);
    }
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 0);
      }
      CHECK(diag_count(p, "CCB-P1019") == 1);
      CHECK(diag_message_contains(p, "CCB-P1019", "openButton"));
      an_project_free(p);
    }
    free(dir);
  }
  // --- (f) Computed destination: an unknown edge, no guessed target.
  {
    char *dir = make_scratch(
      "fun Home() {\n"
      "  Column { Button(\"Open note\", onClick = { nav(target) }) }\n"
      "}\n");
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    {
      char *path = join2(dir, "flow/Home.kt");
      FILE *f = fopen(path, "ab");
      if (f != NULL) {
        fwrite(k_targets, 1, strlen(k_targets), f);
        fclose(f);
      }
      free(path);
    }
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 1);
        CHECK(has_edge(home, "Open note", NULL));
        CHECK(home->edges[0].unknown == 1);
      }
      an_project_free(p);
    }
    free(dir);
  }
  // --- (g) Nav nested in a lambda/callback inside an inline
  // onClick lambda: the declared scan is flat, so the nav is still
  // found (unconditional). Only the handler-body scan suppresses
  // nested navs, and that needs a bound receiver.
  {
    char *dir = make_scratch(
      "fun Home() {\n"
      "  Column { Button(\"A\", onClick = { launch { nav(\"Detail\") } }) Button(\"B\", onClick = { fetch { r -> nav(\"Detail\") } }) }\n"
      "}\n");
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    {
      char *path = join2(dir, "flow/Home.kt");
      FILE *f = fopen(path, "ab");
      if (f != NULL) {
        fwrite(k_targets, 1, strlen(k_targets), f);
        fclose(f);
      }
      free(path);
    }
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 2);
        CHECK(has_edge(home, "A", "Detail"));
        CHECK(has_edge(home, "B", "Detail"));
      }
      an_project_free(p);
    }
    free(dir);
  }
  // --- (h) Conditional nav inside an inline onClick lambda
  // (braced if, braceless if, when block): the declared scan is
  // flat, so each nav becomes an unconditional edge. Branch
  // annotation needs a bound handler; see the real-mode branch
  // case in test_analyze_phase2.c.
  {
    char *dir = make_scratch(
      "fun Home() {\n"
      "  Column { Button(\"A\", onClick = { if (ready) { nav(\"Detail\") } }) Button(\"B\", onClick = { if (ready) nav(\"Detail\") }) Button(\"C\", onClick = { when (state) { is Loaded -> nav(\"Detail\") } }) }\n"
      "}\n");
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    {
      char *path = join2(dir, "flow/Home.kt");
      FILE *f = fopen(path, "ab");
      if (f != NULL) {
        fwrite(k_targets, 1, strlen(k_targets), f);
        fclose(f);
      }
      free(path);
    }
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 3);
        CHECK(has_edge_branch(home, "A", "Detail", NULL));
        CHECK(has_edge_branch(home, "B", "Detail", NULL));
        CHECK(has_edge_branch(home, "C", "Detail", NULL));
      }
      an_project_free(p);
    }
    free(dir);
  }
  // --- (i) Chunk B: a helper call inside an inline onClick
  // lambda is NOT followed by the declared scan: no edge. Chunk
  // C: the helper fun is still referenced from the lambda, so it
  // is a handler, not a screen. Helper-follow edges need a bound
  // handler; see the real-mode cases in test_analyze_phase2.c.
  {
    char *dir = make_scratch(
      "fun Home() {\n"
      "  Column { Button(\"Open note\", onClick = { openDetail() }) }\n"
      "}\n"
      "fun openDetail() { nav(\"Detail\") }\n");
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    {
      char *path = join2(dir, "flow/Home.kt");
      FILE *f = fopen(path, "ab");
      if (f != NULL) {
        fwrite(k_targets, 1, strlen(k_targets), f);
        fclose(f);
      }
      free(path);
    }
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 0);
        CHECK(!has_edge_from(home, "Open note"));
      }
      CHECK(find_screen(p, "openDetail") == NULL);
      an_project_free(p);
    }
    free(dir);
  }
  // --- (j) Chunk B: variable-held method reference: the plain
  // `val handler = ::onOpenClick` shape resolves, but with no
  // binding table the attachment is unbound: P1019, no edge.
  // Chunk C: the fun is referenced via `::` in the screen body,
  // so it is a handler, not a screen.
  {
    char *dir = make_scratch(
      "fun Home() {\n"
      "  Column { Button(\"Open note\") }\n"
      "  val handler = ::onOpenClick\n"
      "  openButton.setOnClickListener(handler)\n"
      "}\n"
      "fun onOpenClick(v: View) { nav(\"Detail\") }\n");
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    {
      char *path = join2(dir, "flow/Home.kt");
      FILE *f = fopen(path, "ab");
      if (f != NULL) {
        fwrite(k_targets, 1, strlen(k_targets), f);
        fclose(f);
      }
      free(path);
    }
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 0);
      }
      CHECK(diag_count(p, "CCB-P1019") == 1);
      CHECK(diag_message_contains(p, "CCB-P1019", "openButton"));
      CHECK(find_screen(p, "onOpenClick") == NULL);
      an_project_free(p);
    }
    free(dir);
  }
  // --- (k) Unbound named handler: CCB-P1019, no edge.
  {
    char *dir = make_scratch(
      "fun Home() {\n"
      "  Column { Button(\"Named\") }\n"
      "  namedButton.setOnClickListener(::onOpenClick)\n"
      "}\n"
      "fun onOpenClick(v: View) { nav(\"Detail\") }\n");
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    {
      char *path = join2(dir, "flow/Home.kt");
      FILE *f = fopen(path, "ab");
      if (f != NULL) {
        fwrite(k_targets, 1, strlen(k_targets), f);
        fclose(f);
      }
      free(path);
    }
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 0);
      }
      CHECK(diag_count(p, "CCB-P1019") == 1);
      CHECK(diag_message_contains(p, "CCB-P1019", "namedButton"));
      CHECK(find_screen(p, "onOpenClick") == NULL);
      an_project_free(p);
    }
    free(dir);
  }
  // --- (l) Declared edge plus an unbound identifier handler for
  // the same destination: exactly one edge, P1019 for the
  // unbound handler, no P1020 (nothing derived to disagree with).
  {
    char *dir = make_scratch(
      "fun Home() {\n"
      "  Column { Button(\"Open note\", onClick = { nav(\"Detail\") }) }\n"
      "  openButton.setOnClickListener { nav(\"Detail\") }\n"
      "}\n");
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    {
      char *path = join2(dir, "flow/Home.kt");
      FILE *f = fopen(path, "ab");
      if (f != NULL) {
        fwrite(k_targets, 1, strlen(k_targets), f);
        fclose(f);
      }
      free(path);
    }
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 1);
        CHECK(has_edge(home, "Open note", "Detail"));
      }
      CHECK(diag_count(p, "CCB-P1019") == 1);
      CHECK(diag_count(p, "CCB-P1020") == 0);
      an_project_free(p);
    }
    free(dir);
  }
  // --- (m) Declared edge plus an unbound identifier handler for a
  // different destination: declared edge stands, no P1020 (the
  // derived handler is unbound, so there is no derived edge).
  {
    char *dir = make_scratch(
      "fun Home() {\n"
      "  Column { Button(\"Open note\", onClick = { nav(\"Form\") }) }\n"
      "  openButton.setOnClickListener { nav(\"Detail\") }\n"
      "}\n");
    an_analysis *p = NULL;
    an_screen *home = NULL;
    CHECK(dir != NULL);
    {
      char *path = join2(dir, "flow/Home.kt");
      FILE *f = fopen(path, "ab");
      if (f != NULL) {
        fwrite(k_targets, 1, strlen(k_targets), f);
        fclose(f);
      }
      free(path);
    }
    p = load_scratch(dir);
    CHECK(p != NULL);
    if (p != NULL) {
      home = find_screen(p, "Home");
      CHECK(home != NULL);
      if (home != NULL) {
        CHECK(home->nedges == 1);
        CHECK(has_edge(home, "Open note", "Form"));
        CHECK(!has_edge(home, "Open note", "Detail"));
      }
      CHECK(diag_count(p, "CCB-P1019") == 1);
      CHECK(diag_count(p, "CCB-P1020") == 0);
      an_project_free(p);
    }
    free(dir);
  }
  TEST_MAIN_END();
}
