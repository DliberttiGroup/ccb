// ccb_panel: the Phase C interactive panel. Rendering and key
// handling are pure over ccb_panel_data; the event loop at the
// bottom owns the engine data and refreshes it after builds/checks.
#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_analyze.h"
#include "ccb_config.h"
#include "ccb_diag.h"
#include "ccb_fs.h"
#include "ccb_graph.h"
#include "ccb_json.h"
#include "ccb_log.h"
#include "ccb_pipeline.h"
#include "ccb_pipeline_graph.h"
#include "ccb_str.h"
#include "ccb_tui_style.h"
#include "ccb_tui_term.h"
#include "ccb_panel.h"
#include "ccb_cli_internal.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

void ccb_panel_data_init(ccb_panel_data *d) {
  memset(d, 0, sizeof(*d));
  d->view = CCB_PANEL_TASKS;
  d->diag_filter = CCB_PANEL_FILTER_ALL;
  d->cache_bytes = -1;
  d->cache_mtime = -1;
}

static const char *panel_view_names[CCB_PANEL_COUNT] = {
  "Tasks", "Diagnostics", "Modules", "Dependencies", "Cache",
};

const char *ccb_panel_view_name(ccb_panel_view v) {
  if (v < 0 || v >= CCB_PANEL_COUNT) {
    return "?";
  }
  return panel_view_names[v];
}

// ---- Diagnostics: one sequence over both lists ----

static size_t panel_diag_count(const ccb_panel_data *d) {
  size_t n = 0;
  if (d->diags != NULL) {
    n += d->diags->count;
  }
  if (d->graph_diags != NULL) {
    n += d->graph_diags->count;
  }
  return n;
}

static const ccb_diag *panel_diag_at(const ccb_panel_data *d, size_t i) {
  size_t first = d->diags != NULL ? d->diags->count : 0;
  if (i < first) {
    return &d->diags->items[i];
  }
  if (d->graph_diags != NULL && i - first < d->graph_diags->count) {
    return &d->graph_diags->items[i - first];
  }
  return NULL;
}

static int panel_diag_shown(const ccb_panel_data *d, const ccb_diag *dg) {
  if (d->diag_filter == CCB_PANEL_FILTER_ALL) {
    return 1;
  }
  if (dg->code == NULL) {
    return 0;
  }
  if (d->diag_filter == CCB_PANEL_FILTER_PROJECT) {
    return strncmp(dg->code, "CCB-P", 5) == 0;
  }
  return strncmp(dg->code, "CCB-E", 5) == 0;
}

static size_t panel_diag_visible_count(const ccb_panel_data *d) {
  size_t n = 0;
  size_t total = panel_diag_count(d);
  for (size_t i = 0; i < total; i++) {
    if (panel_diag_shown(d, panel_diag_at(d, i))) {
      n++;
    }
  }
  return n;
}

// The row-th visible diagnostic, or NULL.
static const ccb_diag *panel_diag_visible_at(const ccb_panel_data *d,
    size_t row) {
  size_t total = panel_diag_count(d);
  size_t seen = 0;
  for (size_t i = 0; i < total; i++) {
    const ccb_diag *dg = panel_diag_at(d, i);
    if (!panel_diag_shown(d, dg)) {
      continue;
    }
    if (seen == row) {
      return dg;
    }
    seen++;
  }
  return NULL;
}

// ---- Dependencies: top-level (direct) Maven entries only ----

static size_t panel_dep_top_count(const ccb_panel_data *d) {
  if (d->maven == NULL || d->cfg == NULL) {
    return 0;
  }
  if (d->cfg->maven_count < d->maven->entries_count) {
    return d->cfg->maven_count;
  }
  return d->maven->entries_count;
}

static const ccb_maven_entry *panel_dep_at(const ccb_panel_data *d,
    size_t row) {
  if (row >= panel_dep_top_count(d)) {
    return NULL;
  }
  return &d->maven->entries[row];
}

// ---- Modules: the module task and its fan-in ----

static ccb_task *panel_module_task(const ccb_panel_data *d,
    const char *name) {
  ccb_str id;
  ccb_task *found = NULL;
  ccb_str_init(&id);
  ccb_str_appendf(&id, "module-%s", name);
  for (size_t i = 0; i < d->tasks_count; i++) {
    if (strcmp(d->tasks[i]->id, id.buf) == 0) {
      found = d->tasks[i];
      break;
    }
  }
  ccb_str_free(&id);
  return found;
}

// Tasks that depend on this module's task (direct dependents).
static size_t panel_module_fan_in(const ccb_panel_data *d,
    const char *name) {
  ccb_str id;
  size_t n = 0;
  ccb_str_init(&id);
  ccb_str_appendf(&id, "module-%s", name);
  for (size_t i = 0; i < d->tasks_count; i++) {
    ccb_task *t = d->tasks[i];
    if (strcmp(t->id, id.buf) == 0) {
      continue;
    }
    for (size_t k = 0; k < t->deps_count; k++) {
      if (strcmp(t->deps[k], id.buf) == 0) {
        n++;
        break;
      }
    }
  }
  ccb_str_free(&id);
  return n;
}

size_t ccb_panel_row_count(const ccb_panel_data *d) {
  size_t n = 0;
  switch (d->view) {
    case CCB_PANEL_TASKS:
      n = d->tasks_count;
      break;
    case CCB_PANEL_DIAGS:
      n = panel_diag_visible_count(d);
      break;
    case CCB_PANEL_MODULES:
      n = d->cfg != NULL ? d->cfg->modules_count : 0;
      break;
    case CCB_PANEL_DEPS:
      n = panel_dep_top_count(d);
      break;
    case CCB_PANEL_CACHE:
      n = d->cache != NULL ? 5 : 1;
      break;
    default:
      n = 0;
      break;
  }
  return n == 0 ? 1 : n;
}

// ---- One row per view, as text ----

static void panel_task_line(const ccb_task *t, ccb_str *out) {
  const char *state = t->skipped ? "skipped"
    : ccb_task_state_name(t->state);
  if (t->duration_ms >= 0) {
    ccb_str_appendf(out, "%-22s %-9s %6ldms", t->id, state,
      t->duration_ms);
  } else {
    ccb_str_appendf(out, "%-22s %-9s %6s", t->id, state, "-");
  }
  if (t->skipped && t->skip_reason != NULL) {
    ccb_str_append(out, "  ");
    ccb_str_append(out, t->skip_reason);
  }
}

static void panel_diag_line(const ccb_diag *dg, ccb_str *out) {
  ccb_str_append(out, dg->code != NULL ? dg->code : "?");
  if (dg->file != NULL) {
    ccb_str_append(out, "  ");
    ccb_str_append(out, dg->file);
    if (dg->line > 0) {
      ccb_str_appendf(out, ":%ld", dg->line);
    }
  }
  if (dg->message != NULL) {
    ccb_str_append(out, "  ");
    ccb_str_append(out, dg->message);
  }
}

static void panel_module_line(const ccb_panel_data *d,
    const ccb_module *m, ccb_str *out) {
  ccb_task *t = panel_module_task(d, m->name);
  ccb_str_appendf(out, "%-20s %-30s %-9s fan-in:%zu", m->name,
    m->package != NULL ? m->package : "-",
    t != NULL ? ccb_task_state_name(t->state) : "-",
    panel_module_fan_in(d, m->name));
}

static void panel_dep_line(const ccb_maven_entry *e, ccb_str *out) {
  ccb_str_appendf(out, "%s:%s:%s  %s", e->group, e->artifact,
    e->version, e->packaging);
}

static void panel_time_str(long mtime, ccb_str *out) {
  time_t t = (time_t)mtime;
  struct tm tmv;
  char buf[32];
  if (mtime < 0 || localtime_r(&t, &tmv) == NULL) {
    ccb_str_append(out, "unknown");
    return;
  }
  if (strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tmv) == 0) {
    ccb_str_append(out, "unknown");
    return;
  }
  ccb_str_append(out, buf);
}

// Cache rows, in order: steps, files, size, last validation, tool
// fingerprint. "Last validation" is the manifest file's mtime: the
// manifest is rewritten (atomically) by every build that validates
// the cache, so its mtime is the last validation.
static void panel_cache_line(const ccb_panel_data *d, size_t row,
    ccb_str *out) {
  if (d->cache == NULL) {
    ccb_str_append(out,
      "no cache manifest - build once to create build/ccb-cache.json");
    return;
  }
  switch (row) {
    case 0:
      ccb_str_appendf(out, "steps: %zu entries",
        d->cache->steps.count);
      break;
    case 1:
      ccb_str_appendf(out, "files: %zu entries",
        d->cache->files.count);
      break;
    case 2:
      ccb_str_appendf(out, "size: %ld bytes", d->cache_bytes);
      break;
    case 3:
      ccb_str_append(out, "last validation: ");
      panel_time_str(d->cache_mtime, out);
      break;
    default:
      ccb_str_append(out, "tool fingerprint: ");
      ccb_str_append(out, d->cache->tool_fingerprint != NULL
        ? d->cache->tool_fingerprint : "-");
      break;
  }
}

static void panel_row_line(const ccb_panel_data *d, size_t row,
    ccb_str *out) {
  switch (d->view) {
    case CCB_PANEL_TASKS:
      if (row < d->tasks_count) {
        panel_task_line(d->tasks[row], out);
      } else {
        ccb_str_append(out, "no tasks in the graph");
      }
      break;
    case CCB_PANEL_DIAGS: {
      const ccb_diag *dg = panel_diag_visible_at(d, row);
      if (dg != NULL) {
        panel_diag_line(dg, out);
      } else {
        ccb_str_append(out, "no diagnostics");
      }
      break;
    }
    case CCB_PANEL_MODULES:
      if (d->cfg != NULL && row < d->cfg->modules_count) {
        panel_module_line(d, &d->cfg->modules[row], out);
      } else {
        ccb_str_append(out,
          "no library modules - single-module project");
      }
      break;
    case CCB_PANEL_DEPS: {
      const ccb_maven_entry *e = panel_dep_at(d, row);
      if (e != NULL) {
        panel_dep_line(e, out);
      } else if (d->cfg != NULL && d->cfg->maven_count == 0) {
        ccb_str_append(out, "no Maven dependencies declared");
      } else {
        ccb_str_append(out,
          "Maven dependencies not resolved - run ccb check");
      }
      break;
    }
    case CCB_PANEL_CACHE:
    default:
      panel_cache_line(d, row, out);
      break;
  }
}

// Engine diagnostics render in the error style; everything else
// uses the default style (the selected row overrides both).
static ccb_tui_style panel_row_style(const ccb_panel_data *d, size_t row,
    ccb_tui_style def, ccb_tui_style err) {
  const ccb_diag *dg = NULL;
  if (d->view != CCB_PANEL_DIAGS) {
    return def;
  }
  dg = panel_diag_visible_at(d, row);
  if (dg == NULL || dg->code == NULL) {
    return def;
  }
  return strncmp(dg->code, "CCB-E", 5) == 0 ? err : def;
}

// ---- Frame ----

ccb_tui_screen *ccb_panel_render(const ccb_panel_data *d, int w, int h) {
  ccb_tui_screen *s = ccb_tui_screen_new(w, h);
  ccb_tui_style def = ccb_tui_style_default();
  ccb_tui_style sel = ccb_tui_style_resolve(CCB_TUI_STYLE_SELECTED);
  ccb_tui_style dim = ccb_tui_style_resolve(CCB_TUI_STYLE_DIMMED);
  ccb_tui_style err = ccb_tui_style_resolve(CCB_TUI_STYLE_ERROR);
  size_t count = 0;
  size_t selrow = 0;
  size_t off = 0;
  int visible = 0;
  int x = 0;
  ccb_str sub;
  if (s == NULL) {
    return NULL;
  }
  for (int v = 0; v < CCB_PANEL_COUNT; v++) {
    ccb_tui_style st = v == (int)d->view ? sel : def;
    x += ccb_tui_screen_put_text(s, x, 0,
      ccb_panel_view_name((ccb_panel_view)v), st);
    if (v + 1 < CCB_PANEL_COUNT) {
      x += ccb_tui_screen_put_text(s, x, 0, " | ", def);
    }
  }
  ccb_str_init(&sub);
  ccb_str_append(&sub, d->cfg != NULL && d->cfg->name != NULL
    ? d->cfg->name : "?");
  ccb_str_append(&sub, " - ");
  ccb_str_append(&sub, ccb_panel_view_name(d->view));
  count = ccb_panel_row_count(d);
  ccb_str_appendf(&sub, " (%zu)", count);
  if (d->view == CCB_PANEL_DIAGS
      && d->diag_filter == CCB_PANEL_FILTER_PROJECT) {
    ccb_str_append(&sub, " [project]");
  }
  if (d->view == CCB_PANEL_DIAGS
      && d->diag_filter == CCB_PANEL_FILTER_ENGINE) {
    ccb_str_append(&sub, " [engine]");
  }
  if (d->status != NULL && d->status[0] != '\0') {
    ccb_str_append(&sub, " - ");
    ccb_str_append(&sub, d->status);
  }
  ccb_tui_screen_put_text(s, 0, 1, sub.buf, dim);
  ccb_str_free(&sub);
  visible = h - 3;
  if (visible < 1) {
    visible = 1;
  }
  selrow = d->sel[d->view] < count ? d->sel[d->view] : count - 1;
  if (selrow >= (size_t)visible) {
    off = selrow - (size_t)visible + 1;
  }
  for (int y = 0; y < visible && off + (size_t)y < count; y++) {
    size_t row = off + (size_t)y;
    ccb_str line;
    ccb_tui_style st = row == selrow ? sel
      : panel_row_style(d, row, def, err);
    ccb_str_init(&line);
    panel_row_line(d, row, &line);
    ccb_tui_screen_put_text(s, 0, 2 + y, line.buf, st);
    ccb_str_free(&line);
  }
  ccb_tui_screen_put_text(s, 0, h - 1,
    "j/k move - tab switch view - b build - c check - f filter - q quit",
    dim);
  return s;
}

// ---- Keys ----

ccb_panel_action ccb_panel_handle_key(ccb_panel_data *d,
    const ccb_tui_event *ev) {
  size_t count = 0;
  if (ev == NULL || ev->kind != CCB_TUI_EV_KEY) {
    return CCB_PANEL_ACT_NONE;
  }
  if (ev->key == CCB_TUI_KEY_TAB) {
    d->view = (ccb_panel_view)((d->view + 1) % CCB_PANEL_COUNT);
    return CCB_PANEL_ACT_NONE;
  }
  if (ev->key == CCB_TUI_KEY_DOWN
      || (ev->key == CCB_TUI_KEY_CHAR && ev->ch == 'j'
        && ev->mods == 0)) {
    count = ccb_panel_row_count(d);
    if (d->sel[d->view] + 1 < count) {
      d->sel[d->view]++;
    }
    return CCB_PANEL_ACT_NONE;
  }
  if (ev->key == CCB_TUI_KEY_UP
      || (ev->key == CCB_TUI_KEY_CHAR && ev->ch == 'k'
        && ev->mods == 0)) {
    if (d->sel[d->view] > 0) {
      d->sel[d->view]--;
    }
    return CCB_PANEL_ACT_NONE;
  }
  if (ev->key != CCB_TUI_KEY_CHAR || ev->mods != 0) {
    return CCB_PANEL_ACT_NONE;
  }
  switch (ev->ch) {
    case 'q':
      return CCB_PANEL_ACT_QUIT;
    case 'b':
      return CCB_PANEL_ACT_BUILD;
    case 'c':
      return CCB_PANEL_ACT_CHECK;
    case 'f':
      d->diag_filter = (d->diag_filter + 1) % 3;
      return CCB_PANEL_ACT_NONE;
    default:
      return CCB_PANEL_ACT_NONE;
  }
}

// ---- Build summary ----

static int panel_state_from_name(const char *name, ccb_task_state *out) {
  static const char *names[] = {
    "waiting", "ready", "running", "done", "failed", "cancelled",
  };
  for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
    if (strcmp(name, names[i]) == 0) {
      *out = (ccb_task_state)i;
      return 1;
    }
  }
  return 0;
}

int ccb_panel_apply_summary(ccb_panel_data *d, const char *summary_json,
    ccb_arena *arena) {
  ccb_json_value *root = NULL;
  char *err = NULL;
  int applied = 0;
  if (d == NULL || summary_json == NULL || arena == NULL) {
    return -1;
  }
  root = ccb_json_parse(ccb_slice_from(summary_json), &err);
  free(err);
  if (root == NULL || root->type != CCB_JSON_ARR) {
    ccb_json_free(root);
    return -1;
  }
  for (size_t i = 0; i < root->count; i++) {
    const ccb_json_value *item = root->items[i];
    const ccb_json_value *idv = NULL;
    const ccb_json_value *stv = NULL;
    const ccb_json_value *duv = NULL;
    const ccb_json_value *skv = NULL;
    const ccb_json_value *srv = NULL;
    ccb_task *t = NULL;
    if (item == NULL || item->type != CCB_JSON_OBJ) {
      continue;
    }
    idv = ccb_json_obj_get(item, "id");
    if (idv == NULL || idv->type != CCB_JSON_STR) {
      continue;
    }
    for (size_t k = 0; k < d->tasks_count; k++) {
      if (strcmp(d->tasks[k]->id, idv->str) == 0) {
        t = d->tasks[k];
        break;
      }
    }
    if (t == NULL) {
      continue;
    }
    stv = ccb_json_obj_get(item, "state");
    if (stv != NULL && stv->type == CCB_JSON_STR) {
      ccb_task_state s = CCB_TASK_WAITING;
      if (panel_state_from_name(stv->str, &s)) {
        t->state = s;
      }
    }
    duv = ccb_json_obj_get(item, "duration_ms");
    if (duv != NULL && duv->type == CCB_JSON_NUM) {
      t->duration_ms = (long)duv->num;
    }
    skv = ccb_json_obj_get(item, "skipped");
    if (skv != NULL && skv->type == CCB_JSON_BOOL) {
      t->skipped = skv->boolean ? 1 : 0;
    }
    srv = ccb_json_obj_get(item, "skip_reason");
    if (srv != NULL && srv->type == CCB_JSON_STR) {
      t->skip_reason = ccb_arena_strdup(arena, srv->str);
    }
    applied++;
  }
  ccb_json_free(root);
  return applied;
}

// ---- Event loop: owns the engine data ----

typedef struct {
  char *root;
  char *config_path;
  ccb_config *cfg;
  ccb_graph *graph;
  ccb_task **order;
  size_t order_count;
  ccb_diag_list graph_diags;
  an_analysis *analysis;
  ccb_maven_result maven;
  int have_maven;
  ccb_cache *cache;
  ccb_arena *arena;
  ccb_tui_term *term;
  ccb_panel_data data;
  ccb_str status;
} panel_state;

static void panel_set_status(panel_state *st, const char *text) {
  ccb_str_free(&st->status);
  ccb_str_init(&st->status);
  if (text != NULL) {
    ccb_str_append(&st->status, text);
  }
  st->data.status = text != NULL ? st->status.buf : NULL;
}

static void panel_refresh_cache(panel_state *st) {
  char *path = NULL;
  struct stat sb;
  if (st->cache != NULL) {
    ccb_cache_free(st->cache);
    st->cache = NULL;
  }
  st->data.cache = NULL;
  st->data.cache_bytes = -1;
  st->data.cache_mtime = -1;
  path = ccb_path_join(st->cfg->build_dir, "ccb-cache.json");
  if (path == NULL) {
    return;
  }
  if (stat(path, &sb) == 0) {
    st->data.cache_bytes = (long)sb.st_size;
    st->data.cache_mtime = (long)sb.st_mtime;
    if (ccb_cache_load(path, &st->cache) == CCB_OK) {
      st->data.cache = st->cache;
    }
  }
  free(path);
}

// (Re)run the analysis. Projects without [preview] have no
// diagnostics; a failed load leaves the list empty, not stale.
static void panel_load_analysis(panel_state *st) {
  ccb_diag_list diags;
  an_analysis *analysis = NULL;
  if (st->analysis != NULL) {
    an_project_free(st->analysis);
    st->analysis = NULL;
  }
  st->data.diags = NULL;
  if (!an_preview_applicable(st->cfg)) {
    return;
  }
  ccb_diag_list_init(&diags);
  if (ccb_analyze_project(st->cfg, &diags, &analysis) != CCB_OK
      || analysis == NULL) {
    ccb_diag_list_free(&diags);
    an_project_free(analysis);
    return;
  }
  (void)an_project_diagnose(analysis);
  st->analysis = analysis;
  st->data.diags = &st->analysis->diags;
}

static void panel_load_maven(panel_state *st) {
  ccb_diag_list diags;
  st->have_maven = 0;
  st->data.maven = NULL;
  if (st->cfg->maven_count == 0) {
    return;
  }
  ccb_diag_list_init(&diags);
  memset(&st->maven, 0, sizeof(st->maven));
  if (ccb_maven_resolve(st->cfg, 0, 0, 1, &st->maven, &diags)
      == CCB_OK) {
    st->have_maven = 1;
  } else {
    ccb_maven_result_free(&st->maven);
  }
  ccb_diag_list_free(&diags);
  st->data.maven = st->have_maven ? &st->maven : NULL;
}

static void panel_count_diags(panel_state *st, long *errors,
    long *warnings) {
  *errors = 0;
  *warnings = 0;
  if (st->data.diags == NULL) {
    return;
  }
  for (size_t i = 0; i < st->data.diags->count; i++) {
    const ccb_diag *dg = &st->data.diags->items[i];
    if (dg->code != NULL && an_diag_is_error(dg->code)) {
      (*errors)++;
    } else {
      (*warnings)++;
    }
  }
}

static void panel_do_check(panel_state *st) {
  long errors = 0;
  long warnings = 0;
  ccb_str msg;
  panel_load_analysis(st);
  panel_count_diags(st, &errors, &warnings);
  ccb_str_init(&msg);
  ccb_str_appendf(&msg, "check: %ld error%s, %ld warning%s", errors,
    errors == 1 ? "" : "s", warnings, warnings == 1 ? "" : "s");
  panel_set_status(st, msg.buf);
  ccb_str_free(&msg);
}

// Suspend the terminal, run the CLI build, apply its summary to
// the task list, reload the cache, reopen the terminal. Returns 0
// on success, 1 when the terminal cannot be reopened.
static int panel_do_build(panel_state *st) {
  ccb_build_opts opts;
  ccb_build_result result;
  ccb_diag_list diags;
  ccb_status rc = CCB_OK;
  ccb_tui_term_opts topts;
  memset(&opts, 0, sizeof(opts));
  opts.config_path = st->config_path;
  opts.workdir = st->root;
  ccb_tui_term_close(st->term);
  st->term = NULL;
  ccb_diag_list_init(&diags);
  memset(&result, 0, sizeof(result));
  rc = ccb_pipeline_build(&opts, &result, &diags);
  if (rc != CCB_OK) {
    ccb_print_diags_human(&diags);
    panel_set_status(st, "build failed");
  } else {
    ccb_str msg;
    ccb_str_init(&msg);
    if (result.up_to_date) {
      ccb_str_appendf(&msg, "up to date: %s", result.apk_path);
    } else {
      ccb_str_appendf(&msg, "built %s", result.apk_path);
    }
    panel_set_status(st, msg.buf);
    ccb_str_free(&msg);
  }
  if (result.task_summary != NULL) {
    ccb_panel_apply_summary(&st->data, result.task_summary, st->arena);
  }
  ccb_build_result_free(&result);
  ccb_diag_list_free(&diags);
  panel_refresh_cache(st);
  ccb_tui_term_opts_default(&topts);
  if (ccb_tui_term_open(&topts, &st->term) != CCB_OK) {
    fprintf(stderr, "error: panel cannot reopen the terminal\n");
    return 1;
  }
  return 0;
}

static int panel_state_load(panel_state *st, const char *root,
    const char *config_path) {
  ccb_diag_list diags;
  ccb_diag_list_init(&diags);
  st->root = ccb_xstrdup(root);
  st->config_path = ccb_xstrdup(config_path);
  if (ccb_config_load(config_path, NULL, &st->cfg, &diags) != CCB_OK) {
    ccb_print_diags_human(&diags);
    ccb_diag_list_free(&diags);
    return 2;
  }
  ccb_diag_list_free(&diags);
  ccb_diag_list_init(&st->graph_diags);
  st->graph = ccb_pipeline_graph_build(st->cfg, 0, &st->graph_diags);
  if (st->graph != NULL
      && ccb_graph_plan(st->graph, &st->order, &st->order_count)
        != CCB_OK) {
    free(st->order);
    st->order = NULL;
    st->order_count = 0;
  }
  ccb_panel_data_init(&st->data);
  st->data.cfg = st->cfg;
  st->data.tasks = st->order;
  st->data.tasks_count = st->order_count;
  st->data.graph_diags = &st->graph_diags;
  panel_load_analysis(st);
  panel_load_maven(st);
  panel_refresh_cache(st);
  ccb_str_init(&st->status);
  st->data.status = NULL;
  return 0;
}

static void panel_state_free(panel_state *st) {
  ccb_tui_term_close(st->term);
  free(st->root);
  free(st->config_path);
  ccb_config_free(st->cfg);
  ccb_graph_free(st->graph);
  free(st->order);
  ccb_diag_list_free(&st->graph_diags);
  an_project_free(st->analysis);
  ccb_maven_result_free(&st->maven);
  ccb_cache_free(st->cache);
  if (st->arena != NULL) {
    ccb_arena_destroy(st->arena);
  }
  ccb_str_free(&st->status);
}

int ccb_panel_run(const char *root, const char *config_path) {
  panel_state st;
  ccb_tui_term_opts opts;
  int rc = 0;
  memset(&st, 0, sizeof(st));
  st.arena = ccb_arena_create();
  if (root == NULL || config_path == NULL) {
    panel_state_free(&st);
    return 2;
  }
  if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
    fprintf(stderr, "error: panel requires a terminal: "
      "stdin and stdout must both be TTYs\n");
    panel_state_free(&st);
    return 2;
  }
  rc = panel_state_load(&st, root, config_path);
  if (rc != 0) {
    panel_state_free(&st);
    return rc;
  }
  ccb_tui_term_opts_default(&opts);
  if (ccb_tui_term_open(&opts, &st.term) != CCB_OK) {
    fprintf(stderr, "error: panel requires a terminal: "
      "stdin and stdout must both be TTYs\n");
    panel_state_free(&st);
    return 2;
  }
  for (;;) {
    ccb_tui_screen *frame = ccb_panel_render(&st.data,
      ccb_tui_term_cols(st.term), ccb_tui_term_rows(st.term));
    ccb_tui_event ev;
    ccb_panel_action act = CCB_PANEL_ACT_NONE;
    if (frame != NULL) {
      ccb_tui_term_present(st.term, frame);
      ccb_tui_screen_free(frame);
    }
    memset(&ev, 0, sizeof(ev));
    if (ccb_tui_term_poll_event(st.term, -1, &ev) != CCB_OK) {
      rc = 1;
      break;
    }
    if (ev.kind == CCB_TUI_EV_PASTE) {
      free(ev.paste);
      continue;
    }
    if (ev.kind == CCB_TUI_EV_INTERRUPT || ev.kind == CCB_TUI_EV_EOF) {
      break;
    }
    if (ev.kind == CCB_TUI_EV_RESIZE) {
      (void)ccb_tui_term_query_size(st.term);
      continue;
    }
    if (ev.kind != CCB_TUI_EV_KEY) {
      continue;
    }
    act = ccb_panel_handle_key(&st.data, &ev);
    if (act == CCB_PANEL_ACT_QUIT) {
      break;
    }
    if (act == CCB_PANEL_ACT_BUILD && panel_do_build(&st) != 0) {
      rc = 1;
      break;
    }
    if (act == CCB_PANEL_ACT_CHECK) {
      panel_do_check(&st);
    }
  }
  panel_state_free(&st);
  return rc;
}
