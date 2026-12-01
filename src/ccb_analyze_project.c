// ccb_analyze_project: load, free, and the diagnostics pass.

#include "ccb_common.h"
#include "ccb_analyze.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_diag.h"
#include "ccb_json.h"
#include "ccb_analyze_internal.h"
#include "ccb_analyze_real_internal.h"

// Append one name to an arena-owned name set (deduped).
void an_name_set_add(ccb_arena *arena, char ***arr_io, size_t *n_io,
    const char *name, size_t nlen) {
  size_t u = 0;
  char **next = NULL;
  if (arena == NULL || arr_io == NULL || n_io == NULL ||
      name == NULL) {
    return;
  }
  for (u = 0; u < *n_io; u++) {
    if (strlen((*arr_io)[u]) == nlen &&
        memcmp((*arr_io)[u], name, nlen) == 0) {
      return;
    }
  }
  next = ccb_arena_alloc(arena, (*n_io + 1) * sizeof(*next));
  for (u = 0; u < *n_io; u++) {
    next[u] = (*arr_io)[u];
  }
  next[*n_io] = ccb_arena_strndup(arena, name, nlen);
  *arr_io = next;
  (*n_io)++;
}

// Append one string name to the analysis's used set (deduped).
void an_used_add(ccb_arena *arena, an_analysis *p, const char *name,
    size_t nlen) {
  if (arena == NULL || p == NULL || name == NULL) {
    return;
  }
  an_name_set_add(arena, &p->used_strings, &p->nused_strings, name,
    nlen);
}

void an_used_layout_add(ccb_arena *arena, an_analysis *p,
    const char *name, size_t nlen) {
  if (arena == NULL || p == NULL || name == NULL) {
    return;
  }
  an_name_set_add(arena, &p->used_layouts, &p->nused_layouts, name,
    nlen);
}

void an_used_drawable_add(ccb_arena *arena, an_analysis *p,
    const char *name, size_t nlen) {
  if (arena == NULL || p == NULL || name == NULL) {
    return;
  }
  an_name_set_add(arena, &p->used_drawables, &p->nused_drawables,
    name, nlen);
}

char *an_res_root(const ccb_config *cfg) {
  if (cfg == NULL) {
    return NULL;
  }
  if (cfg->res != NULL) {
    return ccb_xstrdup(cfg->res);
  }
  return NULL;
}

// Collect "@<kind>/<name>" uses from one text into the matching
// used set. A plain text scan: the prefix only ever appears as a
// reference, and a use in a comment only costs a suppressed
// warning, never a false one — except the unresolved check, which
// can warn on a commented-out reference; that is the documented
// cost of the scan (see docs/check.md).
static void an_collect_at_ref(ccb_arena *arena, const char *text,
    an_analysis *p, const char *needle, an_ref_add_fn add) {
  size_t nlen = strlen(needle);
  const char *scan = text;
  if (arena == NULL || text == NULL || p == NULL) {
    return;
  }
  while ((scan = strstr(scan, needle)) != NULL) {
    const char *name = scan + nlen;
    size_t end = 0;
    if (!an_is_id_start(name[0])) {
      scan = name;
      continue;
    }
    end = an_ident_end(name, strlen(name), 0);
    add(arena, p, name, end);
    scan = name + end;
  }
}

static void an_collect_at_refs(ccb_arena *arena, const char *text,
    an_analysis *p) {
  static const struct {
    const char *prefix;
    an_ref_add_fn add;
  } refs[] = {
    { "@string/", an_used_add },
    { "@layout/", an_used_layout_add },
    { "@drawable/", an_used_drawable_add },
  };
  size_t i = 0;
  for (i = 0; i < sizeof(refs) / sizeof(*refs); i++) {
    an_collect_at_ref(arena, text, p, refs[i].prefix, refs[i].add);
  }
}

void an_collect_resource_refs(const ccb_config *cfg,
    ccb_arena *arena, an_analysis *p) {
  char *res_root = NULL;
  char **xml_files = NULL;
  size_t nxml = 0;
  size_t xi = 0;
  if (cfg == NULL || arena == NULL || p == NULL) {
    return;
  }
  if (cfg->manifest != NULL) {
    char *text = NULL;
    size_t len = 0;
    if (ccb_read_file(cfg->manifest, &text, &len) == CCB_OK) {
      an_collect_at_refs(arena, text, p);
      free(text);
    }
  }
  res_root = an_res_root(cfg);
  if (res_root != NULL) {
    if (ccb_collect_files(res_root, ".xml", &xml_files, &nxml) ==
        CCB_OK) {
      for (xi = 0; xi < nxml; xi++) {
        char *text = NULL;
        size_t len = 0;
        if (ccb_read_file(xml_files[xi], &text, &len) == CCB_OK) {
          an_collect_at_refs(arena, text, p);
          free(text);
        }
      }
      ccb_free_str_array(xml_files, nxml);
    }
    free(res_root);
  }
}

ccb_status an_project_load(const ccb_config *cfg,
    ccb_diag_list *diags, an_analysis **out) {
  ccb_diag_list own_diags;
  ccb_diag_list *dl = NULL;
  an_analysis *p = NULL;
  ccb_arena *arena = NULL;
  char **flow_files = NULL;
  size_t nflow = 0;
  size_t i = 0;
  an_screen **screens = NULL;
  size_t nscreens = 0;
  an_pending_edge **pending = NULL;
  size_t npending = 0;
  // Chunk A: graph values are function-scoped (not scan-block
  // scoped) so an_project_assemble can create nodes for graph
  // destinations with no flow screen. The arrays are arena-owned
  // by the scan, so they outlive the block either way.
  char **graph_vals = NULL;
  size_t ngraph = 0;
  // Phase 2: the manifest launcher activity, as a stripped screen
  // name ("Main" for MainActivity). Set by the real-code load
  // below; after assemble, the launcher moves to index 0 when no
  // screen is named "Home".
  char *launcher = NULL;
  if (out == NULL) {
    return CCB_ERR_CONFIG;
  }
  *out = NULL;
  if (cfg == NULL || !an_preview_applicable(cfg)) {
    return CCB_ERR_CONFIG;
  }
  if (diags != NULL) {
    dl = diags;
  } else {
    ccb_diag_list_init(&own_diags);
    dl = &own_diags;
  }
  arena = ccb_arena_create();
  p = ccb_arena_alloc(arena, sizeof(*p));
  memset(p, 0, sizeof(*p));
  p->arena = arena;
  {
    char **graph_keys = NULL;
    char **onclick_methods = NULL;
    char **onclick_labels = NULL;
    size_t nonclick = 0;
    an_preview_scan_xml(cfg, arena, &graph_keys, &graph_vals,
      &ngraph, &onclick_methods, &onclick_labels, &nonclick, dl);
    // Flow first: screens must exist before the real-code merge.
    // Chunk B: all flow texts are read first so the whole-project
    // function index can be built before any file is parsed; the
    // texts outlive every parse that uses the index. The kept
    // arrays borrow their paths from flow_files (still owned by
    // it) and own their texts. Flow sketches carry no bindings:
    // identifier handlers are unbound (CCB-P1019).
    char *flow_dir = an_flow_dir(cfg);
    if (flow_dir != NULL) {
      if (ccb_collect_files(flow_dir, ".kt", &flow_files,
          &nflow) == CCB_OK) {
        char **kept_files = ccb_xcalloc(nflow == 0 ? 1 : nflow,
          sizeof(*kept_files));
        char **kept_texts = ccb_xcalloc(nflow == 0 ? 1 : nflow,
          sizeof(*kept_texts));
        size_t nkept = 0;
        an_fun_index *index = NULL;
        for (i = 0; i < nflow; i++) {
          char *text = NULL;
          size_t len = 0;
          if (ccb_read_file(flow_files[i], &text, &len) != CCB_OK) {
            continue;
          }
          kept_files[nkept] = flow_files[i];
          kept_texts[nkept] = text;
          nkept++;
        }
        index = an_fun_index_build(arena, kept_files, kept_texts, nkept);
        for (i = 0; i < nkept; i++) {
          an_flow_parse_indexed(arena, kept_texts[i], kept_files[i], dl,
            &screens, &nscreens, NULL, NULL, 0,
            onclick_methods, onclick_labels, nonclick,
            graph_keys, graph_vals, ngraph, &pending, &npending, index);
        }
        // Chunk C: warn for every nav call no parse attributed to
        // an edge, before the index texts are freed.
        an_sweep_unattributed_navs(index, dl);
        for (i = 0; i < nkept; i++) {
          free(kept_texts[i]);
        }
        free(kept_files);
        free(kept_texts);
        an_fun_index_free(index);
        ccb_free_str_array(flow_files, nflow);
      }
    }
    free(flow_dir);
    // Phase 2: real-code screens/edges merge into the sketch
    // screens (or stand alone when there is no flow/). Runs after
    // the sketch parse so the merge can dedup against it, and
    // before assemble so pending onClick edges distribute with the
    // sketch's.
    {
      an_screen **real_screens = NULL;
      size_t nreal = 0;
      an_pending_edge **real_pending = NULL;
      size_t nreal_pending = 0;
      an_real_load(cfg, arena, dl, graph_keys, graph_vals, ngraph,
        onclick_methods, onclick_labels, nonclick,
        &real_screens, &nreal, &real_pending, &nreal_pending,
        &launcher, p);
      an_merge_real_screens(arena, &screens, &nscreens, &pending,
        &npending, real_screens, nreal, real_pending, nreal_pending,
        launcher, cfg->package, dl);
      // real_screens / real_pending are arena-grown by the real
      // parse (see an_screen_add / an_pending_add): never freed.
      // Phase 2: the nav graph's "Home" destination IS the
      // launcher screen — the same launcher↔Home equivalence as
      // the merge above. Without this, assemble would create an
      // empty graph-only "Home" node beside the real launcher
      // screen, and the entry rule would pick that empty node.
      // Only when no sketch screen is named "Home": with a
      // sketch, the graph destination already matches it.
      if (launcher != NULL) {
        size_t g = 0;
        int has_home = 0;
        for (i = 0; i < nscreens; i++) {
          if (strcmp(screens[i]->name, "Home") == 0) {
            has_home = 1;
            break;
          }
        }
        if (!has_home) {
          for (g = 0; g < ngraph; g++) {
            if (strcmp(graph_vals[g], "Home") == 0) {
              graph_vals[g] = launcher;
            }
          }
        }
      }
    }
  }
  // "@string/" uses from the manifest and res XML (see
  // an_collect_resource_refs): the used set must be complete
  // before assembly records the defined strings and the checks run.
  an_collect_resource_refs(cfg, arena, p);
  // Manifest activities for the P1005 scope, parsed from the
  // configured manifest (none when unconfigured or unreadable —
  // analysis never fails on the manifest).
  {
    char **manifest_acts = NULL;
    size_t nmanifest_acts = 0;
    char *res_root = an_res_root(cfg);
    an_manifest_activities(arena, cfg->manifest, cfg->package,
      &manifest_acts, &nmanifest_acts);
    {
      char *values_dir = an_values_dir(cfg);
      an_project_assemble(p, screens, nscreens, pending, npending,
        values_dir, res_root, dl, graph_vals, ngraph,
        manifest_acts, nmanifest_acts, cfg->package);
      free(values_dir);
    }
    free(res_root);
    // The checks run once, here, over the assembled analysis (the
    // LSP server calls the same runner after its own assembly, so
    // both surfaces see the same diagnostics).
    (void)ccb_analyze_run_checks(p, &p->diags);
  }
  // Phase 2: the launcher is the entry screen when no sketch names
  // a screen "Home" — the entry rule is Home else screens[0], so
  // the launcher moves to index 0 (assemble appends graph-only
  // nodes after the real screens, so the move sees them all).
  if (launcher != NULL) {
    an_move_launcher_first(p, launcher);
    free(launcher);
  }
  *out = p;
  return CCB_OK;
}

void an_project_free(an_analysis *p) {
  if (p == NULL) {
    return;
  }
  ccb_diag_list_free(&p->diags);
  if (p->arena != NULL) {
    ccb_arena_destroy(p->arena);
  }
}

int an_diag_is_error(const char *code) {
  if (code == NULL) {
    return 0;
  }
  if (strcmp(code, "CCB-P1005") == 0 ||
      strcmp(code, "CCB-P1008") == 0) {
    return 1;
  }
  return 0;
}

long an_project_diagnose(an_analysis *p) {
  an_screen *entry = NULL;
  size_t entry_idx = 0;
  size_t i = 0;
  size_t j = 0;
  long errors = 0;
  int changed = 0;
  if (p == NULL) {
    return 0;
  }
  if (p->nscreens == 0) {
    an_diag(&p->diags, "CCB-P1011", "no screens found", NULL, -1);
    return 0;
  }
  entry = p->screens[0];
  entry_idx = 0;
  for (i = 0; i < p->nscreens; i++) {
    if (p->screens[i]->name != NULL &&
        strcmp(p->screens[i]->name, "Home") == 0) {
      entry = p->screens[i];
      entry_idx = i;
      break;
    }
  }
  for (i = 0; i < p->nscreens; i++) {
    p->screens[i]->reachable = 0;
  }
  entry->reachable = 1;
  // BFS from the entry over known (non-unknown) edges, by screen
  // name, to a fixed point. Unknown edges never traverse. Chunk A:
  // the target resolves through an_screen_find, so an edge to
  // DetailActivity marks the Detail screen reachable.
  do {
    changed = 0;
    for (i = 0; i < p->nscreens; i++) {
      an_screen *screen = p->screens[i];
      size_t e = 0;
      if (!screen->reachable) {
        continue;
      }
      for (e = 0; e < screen->nedges; e++) {
        an_edge *edge = &screen->edges[e];
        an_screen *target = NULL;
        if (edge->unknown || edge->target == NULL) {
          continue;
        }
        target = an_screen_find(p, edge->target);
        if (target != NULL && !target->reachable) {
          target->reachable = 1;
          changed = 1;
        }
      }
    }
  } while (changed);
  // Missing-target edges: one error per edge. Chunk A: a target is
  // known when it matches a screen (normalized, suffix-aware), a
  // nav-graph destination (now a node, so matched above), or a
  // manifest activity. Anything else is CCB-P1005.
  for (i = 0; i < p->nscreens; i++) {
    an_screen *screen = p->screens[i];
    size_t e = 0;
    for (e = 0; e < screen->nedges; e++) {
      an_edge *edge = &screen->edges[e];
      ccb_str msg;
      if (edge->unknown || edge->target == NULL) {
        continue;
      }
      if (an_screen_find(p, edge->target) != NULL ||
          an_manifest_has(p, edge->target)) {
        continue;
      }
      ccb_str_init(&msg);
      ccb_str_append(&msg, "navigation to unknown screen '");
      ccb_str_append(&msg, edge->target);
      ccb_str_append(&msg, "'");
      an_diag(&p->diags, "CCB-P1005", msg.buf != NULL ? msg.buf : "",
        NULL, -1);
      ccb_str_free(&msg);
    }
  }
  // Duplicate screen names: the 2nd and later occurrences are errors.
  for (i = 0; i < p->nscreens; i++) {
    int dup = 0;
    ccb_str msg;
    if (p->screens[i]->name == NULL) {
      continue;
    }
    for (j = 0; j < i; j++) {
      if (p->screens[j]->name != NULL &&
          strcmp(p->screens[j]->name, p->screens[i]->name) == 0) {
        dup = 1;
        break;
      }
    }
    if (!dup) {
      continue;
    }
    ccb_str_init(&msg);
    ccb_str_append(&msg, "duplicate screen '");
    ccb_str_append(&msg, p->screens[i]->name);
    ccb_str_append(&msg, "'");
    an_diag(&p->diags, "CCB-P1008", msg.buf != NULL ? msg.buf : "",
      NULL, -1);
    ccb_str_free(&msg);
  }
  // Unreachable non-entry screens, and empty screens.
  for (i = 0; i < p->nscreens; i++) {
    an_screen *screen = p->screens[i];
    ccb_str msg;
    if (!screen->reachable && i != entry_idx) {
      ccb_str_init(&msg);
      ccb_str_append(&msg, "unreachable screen '");
      ccb_str_append(&msg, screen->name != NULL ? screen->name : "?");
      ccb_str_append(&msg, "'");
      an_diag(&p->diags, "CCB-P1006", msg.buf != NULL ? msg.buf : "",
        NULL, -1);
      ccb_str_free(&msg);
    }
    if (!screen->graph_only &&
        (screen->root == NULL || screen->root->nchildren == 0)) {
      ccb_str_init(&msg);
      ccb_str_append(&msg, "empty screen '");
      ccb_str_append(&msg, screen->name != NULL ? screen->name : "?");
      ccb_str_append(&msg, "'");
      an_diag(&p->diags, "CCB-P1007", msg.buf != NULL ? msg.buf : "",
        NULL, -1);
      ccb_str_free(&msg);
    }
  }
  // Error count: missing-target and duplicate-screen are errors.
  // Everything else in the list is a warning.
  for (i = 0; i < p->diags.count; i++) {
    const char *code = p->diags.items[i].code;
    if (code == NULL) {
      continue;
    }
    if (strcmp(code, "CCB-P1005") == 0 ||
        strcmp(code, "CCB-P1008") == 0) {
      errors++;
    }
  }
  return errors;
}
