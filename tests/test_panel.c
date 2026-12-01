// Panel tests: headless frame dumps from fixture data and from a
// real project (tests/fixtures/preview/check-demo), key handling,
// diagnostics filtering, and build-summary application. No pty, no
// toolchain, no build: fast. The live panel on a real terminal is
// verified on the phone, not here.
// All paths derive from __FILE__; never depends on the working
// directory.
#include "ccb_common.h"
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_analyze.h"
#include "ccb_config.h"
#include "ccb_diag.h"
#include "ccb_graph.h"
#include "ccb_panel.h"
#include "ccb_pipeline_graph.h"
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

// Resolve a path: __FILE__-relative first, then the repo-relative
// fallback. Returns a malloc'd path, or NULL.
static char *proj_path(const char *rel, const char *fallback) {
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

static int str_contains(const char *hay, const char *needle) {
  return hay != NULL && needle != NULL && strstr(hay, needle) != NULL;
}

// Dump one view at 80x24 into a fresh ccb_str.
static void dump_view(ccb_panel_data *d, ccb_panel_view v, ccb_str *out) {
  ccb_tui_screen *s = NULL;
  d->view = v;
  s = ccb_panel_render(d, 80, 24);
  CHECK(s != NULL);
  if (s == NULL) {
    return;
  }
  ccb_tui_screen_dump(s, out);
  ccb_tui_screen_free(s);
}

static ccb_tui_event key_char(char ch) {
  ccb_tui_event ev;
  memset(&ev, 0, sizeof(ev));
  ev.kind = CCB_TUI_EV_KEY;
  ev.key = CCB_TUI_KEY_CHAR;
  ev.ch = (uint32_t)ch;
  ev.mods = 0;
  return ev;
}

static ccb_tui_event key_special(ccb_tui_key key) {
  ccb_tui_event ev;
  memset(&ev, 0, sizeof(ev));
  ev.kind = CCB_TUI_EV_KEY;
  ev.key = key;
  return ev;
}

static void push_diag(ccb_diag_list *l, const char *code,
    const char *message) {
  ccb_diag d = ccb_diag_make(code, "analyze", message);
  ccb_diag_list_push(l, &d);
}

int main(void) {
  ccb_panel_data d;
  ccb_graph *g = NULL;
  ccb_diag_list diags;
  ccb_str out;
  ccb_arena *arena = NULL;
  ccb_tui_event ev;

  // Fixture graph: two tasks, one skipped with a reason.
  g = ccb_graph_create();
  CHECK(g != NULL);
  {
    ccb_diag_list gdiags;
    ccb_diag_list_init(&gdiags);
    ccb_task *compile = ccb_graph_add_task(g, "compile-code",
      "kotlin", CCB_TASK_CACHE_FINGERPRINT, NULL, &gdiags);
    ccb_task *dex = ccb_graph_add_task(g, "dex", "dex",
      CCB_TASK_CACHE_FINGERPRINT, NULL, &gdiags);
    CHECK(compile != NULL);
    CHECK(dex != NULL);
    compile->state = CCB_TASK_DONE;
    compile->duration_ms = 120;
    dex->state = CCB_TASK_DONE;
    dex->duration_ms = 5;
    dex->skipped = 1;
    dex->skip_reason = "inputs unchanged";
    ccb_task_add_dep(dex, "compile-code");
    ccb_diag_list_free(&gdiags);
  }
  ccb_diag_list_init(&diags);
  push_diag(&diags, "CCB-P1003", "views overlap");
  push_diag(&diags, "CCB-E1012", "duplicate task id");
  push_diag(&diags, "CCB-P1009", "label clipped");
  arena = ccb_arena_create();
  CHECK(arena != NULL);

  ccb_panel_data_init(&d);
  d.tasks = g->tasks;
  d.tasks_count = g->count;
  d.diags = &diags;

  // Tasks view: states, durations, skip_reason.
  ccb_str_init(&out);
  dump_view(&d, CCB_PANEL_TASKS, &out);
  CHECK(str_contains(out.buf, "Tasks"));
  CHECK(str_contains(out.buf, "compile-code"));
  CHECK(str_contains(out.buf, "done"));
  CHECK(str_contains(out.buf, "120ms"));
  CHECK(str_contains(out.buf, "skipped"));
  CHECK(str_contains(out.buf, "inputs unchanged"));
  ccb_str_free(&out);

  // Diagnostics view: all three codes, unfiltered.
  ccb_str_init(&out);
  dump_view(&d, CCB_PANEL_DIAGS, &out);
  CHECK(str_contains(out.buf, "CCB-P1003"));
  CHECK(str_contains(out.buf, "CCB-E1012"));
  CHECK(str_contains(out.buf, "CCB-P1009"));
  ccb_str_free(&out);

  // Filter `f`: project checks only, then engine only, then all.
  ev = key_char('f');
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  CHECK(d.diag_filter == CCB_PANEL_FILTER_PROJECT);
  ccb_str_init(&out);
  dump_view(&d, CCB_PANEL_DIAGS, &out);
  CHECK(str_contains(out.buf, "CCB-P1003"));
  CHECK(str_contains(out.buf, "CCB-P1009"));
  CHECK(!str_contains(out.buf, "CCB-E1012"));
  ccb_str_free(&out);
  ev = key_char('f');
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  CHECK(d.diag_filter == CCB_PANEL_FILTER_ENGINE);
  ccb_str_init(&out);
  dump_view(&d, CCB_PANEL_DIAGS, &out);
  CHECK(str_contains(out.buf, "CCB-E1012"));
  CHECK(!str_contains(out.buf, "CCB-P1003"));
  ccb_str_free(&out);
  ev = key_char('f');
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  CHECK(d.diag_filter == CCB_PANEL_FILTER_ALL);

  // Modules view: hand-built config, one module, fan-in 2.
  {
    ccb_config *cfg = NULL;
    ccb_module *mod = NULL;
    ccb_graph *mg = NULL;
    ccb_diag_list mgdiags;
    ccb_diag_list_init(&mgdiags);
    cfg = calloc(1, sizeof(*cfg));
    CHECK(cfg != NULL);
    cfg->name = ccb_xstrdup("fixture");
    cfg->modules = calloc(1, sizeof(*cfg->modules));
    CHECK(cfg->modules != NULL);
    cfg->modules_count = 1;
    mod = &cfg->modules[0];
    mod->name = ccb_xstrdup("core");
    mod->package = ccb_xstrdup("com.example.core");
    mod->dir = ccb_xstrdup("/tmp/core");
    mg = ccb_graph_create();
    CHECK(mg != NULL);
    {
      ccb_task *mt = ccb_graph_add_task(mg, "module-core", "module",
        CCB_TASK_CACHE_FINGERPRINT, NULL, &mgdiags);
      ccb_task *cc = ccb_graph_add_task(mg, "compile-code", "kotlin",
        CCB_TASK_CACHE_FINGERPRINT, NULL, &mgdiags);
      ccb_task *mm = ccb_graph_add_task(mg, "merge-manifest",
        "manifest", CCB_TASK_CACHE_FINGERPRINT, NULL, &mgdiags);
      CHECK(mt != NULL);
      CHECK(cc != NULL);
      CHECK(mm != NULL);
      mt->state = CCB_TASK_DONE;
      ccb_task_add_dep(cc, "module-core");
      ccb_task_add_dep(mm, "module-core");
    }
    d.cfg = cfg;
    d.tasks = mg->tasks;
    d.tasks_count = mg->count;
    ccb_str_init(&out);
    dump_view(&d, CCB_PANEL_MODULES, &out);
    CHECK(str_contains(out.buf, "core"));
    CHECK(str_contains(out.buf, "com.example.core"));
    CHECK(str_contains(out.buf, "fan-in:2"));
    ccb_str_free(&out);
    d.cfg = NULL;
    d.tasks = g->tasks;
    d.tasks_count = g->count;
    ccb_graph_free(mg);
    ccb_diag_list_free(&mgdiags);
    free(mod->name);
    free(mod->package);
    free(mod->dir);
    free(cfg->modules);
    free(cfg->name);
    free(cfg);
  }

  // Dependencies and Cache views with nothing resolved: empty states.
  // (No config here, so the panel cannot know whether Maven deps are
  // declared; the declared-none case is covered by the real project
  // below.)
  ccb_str_init(&out);
  dump_view(&d, CCB_PANEL_DEPS, &out);
  CHECK(str_contains(out.buf, "Maven dependencies not resolved"));
  ccb_str_free(&out);
  ccb_str_init(&out);
  dump_view(&d, CCB_PANEL_CACHE, &out);
  CHECK(str_contains(out.buf, "no cache manifest"));
  ccb_str_free(&out);

  // Keys: tab cycles views, j/k move and clamp, q/b/c/x.
  d.view = CCB_PANEL_TASKS;
  d.sel[CCB_PANEL_TASKS] = 0;
  ev = key_special(CCB_TUI_KEY_TAB);
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  CHECK(d.view == CCB_PANEL_DIAGS);
  ev = key_special(CCB_TUI_KEY_TAB);
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  CHECK(d.view == CCB_PANEL_MODULES);
  d.view = CCB_PANEL_CACHE;
  ev = key_special(CCB_TUI_KEY_TAB);
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  CHECK(d.view == CCB_PANEL_TASKS);
  d.view = CCB_PANEL_TASKS;
  ev = key_char('j');
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  CHECK(d.sel[CCB_PANEL_TASKS] == 1);
  ev = key_char('j');
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  CHECK(d.sel[CCB_PANEL_TASKS] == 1); // clamps at the last row
  ev = key_special(CCB_TUI_KEY_DOWN);
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  CHECK(d.sel[CCB_PANEL_TASKS] == 1);
  ev = key_char('k');
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  CHECK(d.sel[CCB_PANEL_TASKS] == 0);
  ev = key_char('k');
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  CHECK(d.sel[CCB_PANEL_TASKS] == 0); // clamps at the first row
  ev = key_special(CCB_TUI_KEY_UP);
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  CHECK(d.sel[CCB_PANEL_TASKS] == 0);
  ev = key_char('q');
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_QUIT);
  ev = key_char('b');
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_BUILD);
  ev = key_char('c');
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_CHECK);
  ev = key_char('x');
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  memset(&ev, 0, sizeof(ev));
  ev.kind = CCB_TUI_EV_NONE;
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  // Per-view cursors persist across switches.
  d.view = CCB_PANEL_TASKS;
  d.sel[CCB_PANEL_TASKS] = 1;
  ev = key_special(CCB_TUI_KEY_TAB);
  CHECK(ccb_panel_handle_key(&d, &ev) == CCB_PANEL_ACT_NONE);
  CHECK(d.view == CCB_PANEL_DIAGS);
  CHECK(d.sel[CCB_PANEL_TASKS] == 1);

  // Build summary: states, durations, and skip_reason land on the
  // tasks; bad JSON is rejected.
  CHECK(ccb_panel_apply_summary(&d, "not json", arena) == -1);
  CHECK(ccb_panel_apply_summary(&d,
    "[{\"id\":\"compile-code\",\"state\":\"done\",\"duration_ms\":42,"
    "\"skipped\":false,\"skip_reason\":null},"
    "{\"id\":\"dex\",\"state\":\"done\",\"duration_ms\":7,"
    "\"skipped\":true,\"skip_reason\":\"fingerprint match\"}]",
    arena) == 2);
  CHECK(g->tasks[0]->state == CCB_TASK_DONE);
  CHECK(g->tasks[0]->duration_ms == 42);
  CHECK(g->tasks[1]->skipped == 1);
  CHECK(g->tasks[1]->skip_reason != NULL);
  CHECK(strcmp(g->tasks[1]->skip_reason, "fingerprint match") == 0);
  ccb_str_init(&out);
  dump_view(&d, CCB_PANEL_TASKS, &out);
  CHECK(str_contains(out.buf, "42ms"));
  CHECK(str_contains(out.buf, "fingerprint match"));
  ccb_str_free(&out);
  // Unknown task ids are skipped, not errors.
  CHECK(ccb_panel_apply_summary(&d,
    "[{\"id\":\"nope\",\"state\":\"done\",\"duration_ms\":1,"
    "\"skipped\":false,\"skip_reason\":null}]", arena) == 0);

  ccb_diag_list_free(&diags);
  ccb_graph_free(g);
  ccb_arena_destroy(arena);

  // Real project: check-demo renders all five views. No toolchain:
  // the graph builds from the config alone and the analysis runs
  // on the static project model.
  {
    char *cfg_path = proj_path("/fixtures/preview/check-demo/ccb.toml",
      "tests/fixtures/preview/check-demo/ccb.toml");
    ccb_config *cfg = NULL;
    ccb_diag_list diags2;
    ccb_diag_list gdiags2;
    ccb_graph *rg = NULL;
    ccb_task **order = NULL;
    size_t norder = 0;
    an_analysis *analysis = NULL;
    ccb_panel_data rd;
    CHECK(cfg_path != NULL);
    ccb_diag_list_init(&diags2);
    CHECK(ccb_config_load(cfg_path, NULL, &cfg, &diags2) == CCB_OK);
    ccb_diag_list_free(&diags2);
    ccb_diag_list_init(&gdiags2);
    rg = ccb_pipeline_graph_build(cfg, 0, &gdiags2);
    CHECK(rg != NULL);
    CHECK(ccb_graph_plan(rg, &order, &norder) == CCB_OK);
    CHECK(norder > 0);
    ccb_diag_list_init(&diags2);
    CHECK(ccb_analyze_project(cfg, &diags2, &analysis) == CCB_OK);
    CHECK(analysis != NULL);
    (void)an_project_diagnose(analysis);
    ccb_panel_data_init(&rd);
    rd.cfg = cfg;
    rd.tasks = order;
    rd.tasks_count = norder;
    rd.diags = &analysis->diags;
    rd.graph_diags = &gdiags2;
    ccb_str_init(&out);
    dump_view(&rd, CCB_PANEL_TASKS, &out);
    CHECK(str_contains(out.buf, "check-demo"));
    CHECK(str_contains(out.buf, "compile-code"));
    CHECK(str_contains(out.buf, "dex"));
    ccb_str_free(&out);
    ccb_str_init(&out);
    dump_view(&rd, CCB_PANEL_DIAGS, &out);
    CHECK(str_contains(out.buf, "CCB-P1003"));
    ccb_str_free(&out);
    ccb_str_init(&out);
    dump_view(&rd, CCB_PANEL_MODULES, &out);
    CHECK(str_contains(out.buf, "no library modules"));
    ccb_str_free(&out);
    ccb_str_init(&out);
    dump_view(&rd, CCB_PANEL_DEPS, &out);
    CHECK(str_contains(out.buf, "no Maven dependencies declared"));
    ccb_str_free(&out);
    ccb_str_init(&out);
    dump_view(&rd, CCB_PANEL_CACHE, &out);
    CHECK(str_contains(out.buf, "no cache manifest"));
    ccb_str_free(&out);
    free(order);
    an_project_free(analysis);
    ccb_diag_list_free(&diags2);
    ccb_graph_free(rg);
    ccb_diag_list_free(&gdiags2);
    ccb_config_free(cfg);
    free(cfg_path);
  }

  TEST_MAIN_END();
}
