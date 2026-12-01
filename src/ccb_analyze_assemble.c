// ccb_analyze_assemble: analysis assembly (scan + merge + applicable).

#include "ccb_common.h"
#include "ccb_analyze.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_diag.h"
#include "ccb_json.h"
#include "ccb_analyze_internal.h"
#include "ccb_analyze_real_internal.h"

// Scan the nav-graph and layout XML inputs (see ccb_analyze.h).
// Code motion from an_project_load: the scan block moved verbatim, with dl renamed to diags and the pending-edge
// declarations left in the caller (pending belongs to flow
// parsing, not to the scan).
void an_preview_scan_xml(const ccb_config *cfg, ccb_arena *arena,
    char ***graph_keys_io, char ***graph_vals_io, size_t *ngraph_io,
    char ***onclick_methods_io, char ***onclick_labels_io,
    size_t *nonclick_io, ccb_diag_list *diags) {
  char **graph_keys = NULL;
  char **graph_vals = NULL;
  size_t ngraph = 0;
  char **onclick_methods = NULL;
  char **onclick_labels = NULL;
  size_t nonclick = 0;
    char *nav_path = an_preview_nav_path(cfg);
    char **nav_files = NULL;
    size_t nnav = 0;
    char *layout_path = an_preview_layout_path(cfg);
    char **layout_files = NULL;
    size_t nlayout = 0;
    char **lay_methods = NULL;
    char **lay_ids = NULL;
    char **lay_texts = NULL;
    size_t nlay = 0;
    char **warned_ids = NULL;
    size_t nwarned_ids = 0;
    size_t li = 0;
    size_t pi = 0;
    an_xml_inputs(nav_path, &nav_files, &nnav);
    free(nav_path);
    for (li = 0; li < nnav; li++) {
      char *text = NULL;
      size_t len = 0;
      an_graph_ctx gctx;
      if (ccb_read_file(nav_files[li], &text, &len) != CCB_OK) {
        continue;
      }
      gctx.arena = arena;
      gctx.package = cfg != NULL ? cfg->package : NULL;
      gctx.keys_io = &graph_keys;
      gctx.vals_io = &graph_vals;
      gctx.n_io = &ngraph;
      an_xml_scan_tags(text, len, an_graph_tag, &gctx);
      free(text);
    }
    ccb_free_str_array(nav_files, nnav);
    an_xml_inputs(layout_path, &layout_files, &nlayout);
    free(layout_path);
    for (li = 0; li < nlayout; li++) {
      char *text = NULL;
      size_t len = 0;
      an_layout_ctx lctx;
      if (ccb_read_file(layout_files[li], &text, &len) != CCB_OK) {
        continue;
      }
      lctx.methods_io = &lay_methods;
      lctx.ids_io = &lay_ids;
      lctx.texts_io = &lay_texts;
      lctx.n_io = &nlay;
      an_xml_scan_tags(text, len, an_layout_tag, &lctx);
      free(text);
    }
    ccb_free_str_array(layout_files, nlayout);
    // @string table for the onClick labels below: the same file
    // the wireframe labels resolve with in the real load, so the
    // edge `from` matches the button it names. A missing file is
    // an empty table; unresolvable references keep the raw text.
    an_strings strings;
    memset(&strings, 0, sizeof(strings));
    {
      char *res_dir = an_values_dir(cfg);
      if (res_dir != NULL) {
        char *spath = ccb_path_join(res_dir, "strings.xml");
        an_strings_parse_file(&strings, spath);
        free(spath);
        free(res_dir);
      }
    }
    for (pi = 0; pi < nlay; pi++) {
      const char *label = NULL;
      size_t w = 0;
      int warned = 0;
      const char *id_key = lay_ids[pi] != NULL ? lay_ids[pi] : "";
      for (w = 0; w < nwarned_ids; w++) {
        if (strcmp(warned_ids[w], id_key) == 0 &&
            strcmp(warned_ids[w] + strlen(id_key) + 1,
              lay_methods[pi]) == 0) {
          warned = 1;
          break;
        }
      }
      // The layout's own android:text names the button. An
      // "@string/..." reference resolves here, with the table
      // above; a button with no text warns P1019.
      label = lay_texts[pi];
      if (label != NULL && strncmp(label, "@string/", 8) == 0) {
        const char *value = an_strings_find(&strings, label + 8);
        if (value != NULL) {
          label = value;
        }
      }
      if (label == NULL) {
        ccb_str msg;
        if (!warned) {
          // Dedup key: "id\0method" in one malloc'd string.
          size_t kl = strlen(id_key) + 1 + strlen(lay_methods[pi]) + 1;
          char *key = ccb_xmalloc(kl);
          memcpy(key, id_key, strlen(id_key) + 1);
          memcpy(key + strlen(id_key) + 1, lay_methods[pi],
            strlen(lay_methods[pi]) + 1);
          warned_ids = ccb_xrealloc(warned_ids,
            (nwarned_ids + 1) * sizeof(*warned_ids));
          warned_ids[nwarned_ids] = key;
          nwarned_ids++;
        }
        if (!warned) {
          ccb_str_init(&msg);
          ccb_str_append(&msg,
            "handler found, button not bound: layout button '");
          ccb_str_append(&msg, id_key);
          ccb_str_append(&msg, "' (android:onClick '");
          ccb_str_append(&msg, lay_methods[pi]);
          ccb_str_append(&msg,
            "') has no label (no android:text); no edge recorded");
          an_diag(diags, "CCB-P1019", msg.buf != NULL ? msg.buf : "",
            NULL, -1);
          ccb_str_free(&msg);
        }
        continue;
      }
      {
        // Identical (method, label) pairs (e.g. a button declared
        // in two layout variants) collapse to one; distinct labels
        // for one method are all kept.
        size_t q = 0;
        int dup = 0;
        for (q = 0; q < nonclick; q++) {
          if (strcmp(onclick_methods[q], lay_methods[pi]) == 0 &&
              strcmp(onclick_labels[q], label) == 0) {
            dup = 1;
            break;
          }
        }
        if (!dup) {
          an_pair_add(arena, &onclick_methods, &onclick_labels,
            &nonclick, ccb_arena_strdup(arena, lay_methods[pi]),
            ccb_arena_strdup(arena, label), 0);
        }
      }
    }
    for (pi = 0; pi < nlay; pi++) {
      free(lay_methods[pi]);
      free(lay_ids[pi]);
      free(lay_texts[pi]);
    }
    free(lay_methods);
    free(lay_ids);
    free(lay_texts);
    for (pi = 0; pi < strings.n; pi++) {
      free(strings.items[pi].name);
      free(strings.items[pi].value);
    }
    free(strings.items);
    for (pi = 0; pi < nwarned_ids; pi++) {
      free(warned_ids[pi]);
    }
    free(warned_ids);
  if (graph_keys_io != NULL) {
    *graph_keys_io = graph_keys;
  }
  if (graph_vals_io != NULL) {
    *graph_vals_io = graph_vals;
  }
  if (ngraph_io != NULL) {
    *ngraph_io = ngraph;
  }
  if (onclick_methods_io != NULL) {
    *onclick_methods_io = onclick_methods;
  }
  if (onclick_labels_io != NULL) {
    *onclick_labels_io = onclick_labels;
  }
  if (nonclick_io != NULL) {
    *nonclick_io = nonclick;
  }
}

// True when the parent directory of path is named dir, or starts
// with dir + "-": a resource directory (layout, layout-land) or a
// qualifier variant, never a directory that merely shares the
// prefix.
static int an_res_in_dir(const char *path, const char *dir) {
  char *parent = NULL;
  char *base = NULL;
  size_t dl = 0;
  int hit = 0;
  if (path == NULL || dir == NULL) {
    return 0;
  }
  parent = ccb_dirname(path);
  base = ccb_basename(parent);
  free(parent);
  if (base == NULL) {
    return 0;
  }
  dl = strlen(dir);
  hit = strcmp(base, dir) == 0 ||
    (strncmp(base, dir, dl) == 0 && base[dl] == '-');
  free(base);
  return hit;
}

// Resource name of a file: the base name minus its extension. A
// ".9.png" drawable strips the whole ".9.png" suffix; anything
// else strips from the last dot. Malloc'd, caller frees.
static char *an_res_name(const char *path) {
  char *base = NULL;
  size_t n = 0;
  char *dot = NULL;
  if (path == NULL) {
    return NULL;
  }
  base = ccb_basename(path);
  n = strlen(base);
  if (n > 6 && strcmp(base + n - 6, ".9.png") == 0) {
    base[n - 6] = '\0';
    return base;
  }
  dot = strrchr(base, '.');
  if (dot != NULL) {
    *dot = '\0';
  }
  return base;
}

// Record the defined layouts and drawables on the analysis, from
// the res root: every file whose parent dir is layout or layout-*
// names a layout, every file whose parent dir is drawable or
// drawable-* names a drawable. ccb_collect_files returns sorted
// paths, so the sets are in file order. A name defined in two
// variants (layout and layout-land) records once.
static void an_record_defined_res(ccb_arena *arena, an_analysis *p,
    const char *res_root) {
  char **files = NULL;
  size_t nfiles = 0;
  size_t i = 0;
  if (arena == NULL || p == NULL || res_root == NULL) {
    return;
  }
  if (ccb_collect_files(res_root, NULL, &files, &nfiles) != CCB_OK) {
    return;
  }
  for (i = 0; i < nfiles; i++) {
    char *name = an_res_name(files[i]);
    if (name != NULL && name[0] != '\0') {
      if (an_res_in_dir(files[i], "layout")) {
        an_name_set_add(arena, &p->defined_layouts,
          &p->ndefined_layouts, name, strlen(name));
      } else if (an_res_in_dir(files[i], "drawable")) {
        an_name_set_add(arena, &p->defined_drawables,
          &p->ndefined_drawables, name, strlen(name));
      }
    }
    free(name);
  }
  ccb_free_str_array(files, nfiles);
}

// Move the launcher screen to index 0 when no screen is named
// "Home" (see ccb_analyze_internal.h). Runs after assembly: the
// graph-only nodes are appended there, so the move sees them all.
void an_move_launcher_first(an_analysis *p, const char *launcher) {
  size_t hi = 0;
  int has_home = 0;
  size_t li = 0;
  if (p == NULL || launcher == NULL) {
    return;
  }
  for (hi = 0; hi < p->nscreens; hi++) {
    if (p->screens[hi]->name != NULL &&
        strcmp(p->screens[hi]->name, "Home") == 0) {
      has_home = 1;
      break;
    }
  }
  if (has_home) {
    return;
  }
  for (li = 0; li < p->nscreens; li++) {
    if (an_names_match(p->package, p->screens[li]->name, launcher)) {
      an_screen *tmp = p->screens[li];
      memmove(&p->screens[1], &p->screens[0],
        li * sizeof(*p->screens));
      p->screens[0] = tmp;
      break;
    }
  }
}

// Assemble an analysis from pre-parsed inputs (see ccb_analyze.h).
// Distribution, reconciliation, resources, diag adopt, and checks.
void an_project_assemble(an_analysis *p, an_screen **screens,
    size_t nscreens, an_pending_edge **pending, size_t npending,
    const char *resources_dir, const char *res_root,
    ccb_diag_list *diags,
    char **graph_vals, size_t ngraph,
    char **manifest_activities, size_t nmanifest_activities,
    const char *package) {
  ccb_arena *arena = NULL;
  size_t i = 0;
  size_t pi = 0;
  an_screen **all = NULL;
  size_t nall = 0;
  size_t g = 0;
  if (p == NULL) {
    return;
  }
  arena = p->arena;
  // Chunk A: record the package + manifest activities for
  // an_project_diagnose (P1005 scope) before anything needs them.
  p->package = package != NULL ? ccb_arena_strdup(arena, package) : NULL;
  if (nmanifest_activities > 0) {
    p->manifest_activities = ccb_arena_alloc(arena,
      nmanifest_activities * sizeof(*p->manifest_activities));
    for (i = 0; i < nmanifest_activities; i++) {
      p->manifest_activities[i] =
        ccb_arena_strdup(arena, manifest_activities[i]);
    }
  } else {
    p->manifest_activities = NULL;
  }
  p->nmanifest_activities = nmanifest_activities;
  // Chunk A: one node per nav-graph destination with no matching
  // flow screen, appended after the flow screens so the entry rule
  // (Home, else first screen) never changes for a project that has
  // flow screens. Matching is an_names_match, so a DetailActivity
  // destination never duplicates a Detail screen, and two graph
  // ids naming the same destination yield one node. Nodes carry no
  // boxes, so distribution (label match) and the checks (root-NULL
  // guards) all skip them naturally.
  all = ccb_arena_alloc(arena,
    (nscreens + ngraph == 0 ? 1 : nscreens + ngraph) * sizeof(*all));
  for (i = 0; i < nscreens; i++) {
    all[nall++] = screens[i];
  }
  for (g = 0; g < ngraph; g++) {
    an_screen *node = NULL;
    int found = 0;
    if (graph_vals == NULL || graph_vals[g] == NULL) {
      continue;
    }
    for (i = 0; i < nall; i++) {
      if (all[i]->name != NULL &&
          an_names_match(package, all[i]->name, graph_vals[g])) {
        found = 1;
        break;
      }
    }
    if (found) {
      continue;
    }
    node = ccb_arena_alloc(arena, sizeof(*node));
    memset(node, 0, sizeof(*node));
    node->name = ccb_arena_strdup(arena, graph_vals[g]);
    node->graph_only = 1;
    all[nall++] = node;
  }
  screens = all;
  nscreens = nall;
  // The screens array is a fresh arena array of borrowed screen
  // pointers; the screens themselves stay caller-owned (the
  // load path parses them into this arena, the LSP server
  // deep-copies its staging fragments into it), except the
  // graph-only nodes above, which are arena-owned here.
  p->screens = ccb_arena_alloc(arena,
    (nscreens == 0 ? 1 : nscreens) * sizeof(*p->screens));
  for (i = 0; i < nscreens; i++) {
    p->screens[i] = screens[i];
  }
  p->nscreens = nscreens;
    // Slice 3 distribution: an onClick edge attaches to every screen
    // whose component tree contains a BUTTON with the bound label
    // (the button the layout declares). A label in no screen is
    // CCB-P1021 (warning, no edge): the edge has nowhere to attach,
    // and attaching it to an unrelated screen would be a guess. Distribution runs before
    // reconciliation, so declared edges still beat these derived
    // edges exactly as they beat Slice 1 derived edges. Note the
    // labels compared here are pre-@string-resolution, matching the
    // Slice 1 reconciliation comparison.
    for (pi = 0; pi < npending; pi++) {
      an_pending_edge *pe = pending[pi];
      int attached = 0;
      size_t si = 0;
      for (si = 0; si < p->nscreens; si++) {
        if (an_tree_has_label(p->screens[si]->root, pe->from)) {
          an_screen_edge_add(arena, p->screens[si], pe->from,
            pe->target, pe->unknown, pe->args, pe->nargs,
            pe->args_named, pe->branch);
          attached = 1;
        }
      }
      if (!attached) {
        ccb_str msg;
        ccb_str_init(&msg);
        ccb_str_append(&msg,
          "onClick handler '");
        ccb_str_append(&msg, pe->method);
        ccb_str_append(&msg, "' for button '");
        ccb_str_append(&msg, pe->from);
        ccb_str_append(&msg,
          "' matches no component in any screen; no edge recorded");
        an_diag(diags, "CCB-P1021", msg.buf != NULL ? msg.buf : "",
          NULL, -1);
        ccb_str_free(&msg);
      }
    }
  // Declared-beats-derived reconciliation, after all flow files.
  an_reconcile_derived(p, diags);
  // @string resolution, after flow parsing: labels resolve before
  // the clip check reads them. Label references are collected
  // before resolution replaces them, and defined names are
  // recorded on the analysis; the unused check runs later via
  // ccb_analyze_run_checks, over those two sets.
  if (resources_dir != NULL) {
    an_res_table strings;
    char *spath = NULL;
    size_t si = 0;
    memset(&strings, 0, sizeof(strings));
    spath = ccb_path_join(resources_dir, "strings.xml");
    an_res_parse_file(arena, spath, 0, diags, &strings);
    free(spath);
    for (si = 0; si < p->nscreens; si++) {
      if (p->screens[si]->root != NULL) {
        an_res_collect_refs(arena, p->screens[si]->root, p);
      }
    }
    if (strings.count > 0) {
      p->defined_strings = ccb_arena_alloc(arena,
        strings.count * sizeof(*p->defined_strings));
      for (si = 0; si < strings.count; si++) {
        p->defined_strings[si] =
          ccb_arena_strdup(arena, strings.items[si].name);
      }
      p->ndefined_strings = strings.count;
    }
    for (si = 0; si < p->nscreens; si++) {
      if (p->screens[si]->root != NULL) {
        an_res_resolve_labels(arena, p->screens[si]->root, &strings, diags);
      }
    }
    free(strings.items);
  }
  // Defined layouts and drawables, from the res root. The used
  // sets are already complete (R.* uses from the real-code load,
  // @* uses from the manifest and res XML, both before assembly),
  // so the checks run over finished sets.
  an_record_defined_res(arena, p, res_root);
  // Adopt the diag list: the checks run after assembly (see
  // ccb_analyze_run_checks), so the analysis must own the list by
  // then.
  if (diags != NULL) {
    p->diags = *diags;
    memset(diags, 0, sizeof(*diags));
  } else {
    ccb_diag_list_init(&p->diags);
  }
  // The analysis's screen array lives in the arena; the diag list
  // owns malloc'd strings and is freed by an_project_free.
  p->capscreens = p->nscreens;
}

// Analysis applies to a config with flow sketches (a flow/
// directory) or real Kotlin sources. A config with neither is
// "analysis not applicable".
int an_preview_applicable(const ccb_config *cfg) {
  char *flow = NULL;
  char *kdir = NULL;
  if (cfg == NULL) {
    return 0;
  }
  flow = an_flow_dir(cfg);
  if (flow != NULL) {
    free(flow);
    return 1;
  }
  kdir = an_real_kotlin_dir(cfg);
  if (kdir != NULL) {
    free(kdir);
    return 1;
  }
  return 0;
}

// Phase 2 merge: real-code screens merge into the sketch screens
// (or stand alone when there is no flow/). A real screen merges
// into a sketch screen of the same name (an_names_match), or a
// launcher real screen merges into a sketch screen named "Home"
// (the launcher IS the entry screen; sketches name it Home while
// real Activities are MainActivity). Edges append via
// an_screen_edge_add (silent dedup on the same button + target +
// args + branch); a conflicting destination for the same button
// warns CCB-P1020 and the real-code edge stands (PROJECT-FIRST:
// real code over sketch), applied in place so the sketch edge list
// keeps its order. A merged screen keeps the sketch root — the
// real root is synthetic Buttons (Chunk 1), so the sketch wireframe
// wins; a sketch screen with no root at all adopts the real one.
// Real screens that merge nowhere are appended as-is, and the
// real parse's pending onClick edges are appended to the caller's
// pending list, so assemble distributes them by label.
void an_merge_real_screens(ccb_arena *arena,
    an_screen ***screens_io, size_t *nscreens_io,
    an_pending_edge ***pending_io, size_t *npending_io,
    an_screen **real_screens, size_t nreal,
    an_pending_edge **real_pending, size_t nreal_pending,
    const char *launcher, const char *package,
    ccb_diag_list *diags) {
  size_t r = 0;
  size_t pi = 0;
  for (r = 0; r < nreal; r++) {
    an_screen *real = real_screens[r];
    an_screen *target = NULL;
    size_t i = 0;
    size_t e = 0;
    for (i = 0; i < *nscreens_io; i++) {
      if (an_names_match(package, (*screens_io)[i]->name,
          real->name)) {
        target = (*screens_io)[i];
        break;
      }
    }
    if (target == NULL && launcher != NULL &&
        an_names_match(package, real->name, launcher)) {
      for (i = 0; i < *nscreens_io; i++) {
        if (strcmp((*screens_io)[i]->name, "Home") == 0) {
          target = (*screens_io)[i];
          break;
        }
      }
    }
    if (target == NULL) {
      // Real-only screen: keep it (with its synthetic Button
      // roots, for now — Chunk 2 replaces those with a layout
      // wireframe). The screens array is arena-grown (see
      // an_screen_add), so append the same way, never xrealloc.
      an_screen **next = ccb_arena_alloc(arena,
        (*nscreens_io + 1) * sizeof(*next));
      size_t k = 0;
      for (k = 0; k < *nscreens_io; k++) {
        next[k] = (*screens_io)[k];
      }
      next[*nscreens_io] = real;
      *screens_io = next;
      (*nscreens_io)++;
      continue;
    }
    for (e = 0; e < real->nedges; e++) {
      an_edge *edge = &real->edges[e];
      size_t d = 0;
      int handled = 0;
      for (d = 0; d < target->nedges; d++) {
        an_edge *old = &target->edges[d];
        int same_branch = (old->branch == NULL && edge->branch == NULL) ||
          (old->branch != NULL && edge->branch != NULL &&
           strcmp(old->branch, edge->branch) == 0);
        if (old->from == NULL || edge->from == NULL ||
            strcmp(old->from, edge->from) != 0 || !same_branch) {
          continue;
        }
        if (old->target != NULL && edge->target != NULL &&
            an_names_match(package, old->target, edge->target)) {
          // Same destination (possibly spelled with/without the
          // Activity suffix, e.g. "Form" vs "FormActivity"): silent
          // dedup, keeping the sketch edge — it may carry args
          // the real call does not.
          handled = 1;
          break;
        }
        if (old->target != NULL && edge->target != NULL) {
          ccb_str msg;
          ccb_str_init(&msg);
          ccb_str_append(&msg,
            "conflicting navigation: button '");
          ccb_str_append(&msg, edge->from);
          ccb_str_append(&msg, "' on screen '");
          ccb_str_append(&msg, target->name);
          ccb_str_append(&msg, "' points to '");
          ccb_str_append(&msg, old->target);
          ccb_str_append(&msg, "' in the flow sketch and to '");
          ccb_str_append(&msg, edge->target);
          ccb_str_append(&msg, "' in the real code; the real-code "
            "destination is used");
          an_diag(diags, "CCB-P1020", msg.buf != NULL ? msg.buf : "",
            NULL, -1);
          ccb_str_free(&msg);
          old->target = edge->target;
          old->unknown = edge->unknown;
          old->args = edge->args;
          old->nargs = edge->nargs;
          old->args_named = edge->args_named;
          old->branch = edge->branch;
          old->derived = 1;
          handled = 1;
          break;
        }
        // One side unknown: the known destination stands; two
        // unknowns keep the first edge, silently.
        if (edge->target != NULL) {
          old->target = edge->target;
          old->unknown = edge->unknown;
          old->args = edge->args;
          old->nargs = edge->nargs;
          old->args_named = edge->args_named;
          old->branch = edge->branch;
          old->derived = 1;
        }
        handled = 1;
        break;
      }
      if (!handled) {
        an_screen_edge_add(arena, target, edge->from, edge->target,
          edge->unknown, edge->args, edge->nargs, edge->args_named,
          edge->branch);
      }
    }
    if (target->root == NULL && real->root != NULL) {
      target->root = real->root;
    }
  }
  if (nreal_pending > 0) {
    // Same arena rule as the screens array (see an_pending_add).
    an_pending_edge **next = ccb_arena_alloc(arena,
      (*npending_io + nreal_pending) * sizeof(*next));
    for (pi = 0; pi < *npending_io; pi++) {
      next[pi] = (*pending_io)[pi];
    }
    for (pi = 0; pi < nreal_pending; pi++) {
      next[*npending_io + pi] = real_pending[pi];
    }
    *pending_io = next;
    *npending_io += nreal_pending;
  }
}
