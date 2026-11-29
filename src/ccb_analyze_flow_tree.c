// ccb_analyze_flow_tree: logic-tree rendering.
// Split from ccb_analyze_flow.c.

#include "ccb_common.h"
#include "ccb_analyze.h"
#include <ctype.h>
#include "ccb_analyze_flow_internal.h"

// ---------- logic tree ----------

static void an_render_branches(ccb_str *out, an_box *box) {
  if (box->is_branch) {
    int has_trace_pick = 0;
    size_t i = 0;
    // A trace pick greys the entries it did not take — in plain
    // text, "greyed" is the [not taken] mark. The picked entry
    // keeps its [trace] mark and every entry still renders, so the
    // pick never hides structure.
    for (i = 0; i < box->nchildren; i++) {
      if (box->children[i]->trace_picked) {
        has_trace_pick = 1;
        break;
      }
    }
    ccb_str_append(out, "  branches: ");
    ccb_str_append(out, box->label != NULL ? box->label : "");
    ccb_str_append(out, " [");
    int first = 1;
    for (size_t i2 = 0; i2 < box->nchildren; i2++) {
      an_box *child = box->children[i2];
      if (child->label == NULL) {
        continue;
      }
      if (!first) {
        ccb_str_append(out, ", ");
      }
      ccb_str_append(out, child->label);
      if (child->trace_picked) {
        ccb_str_append(out, " [trace]");
      } else if (has_trace_pick) {
        ccb_str_append(out, " [not taken]");
      }
      first = 0;
    }
    ccb_str_append(out, "]\n");
  }
  for (size_t i = 0; i < box->nchildren; i++) {
    an_render_branches(out, box->children[i]);
  }
}

void an_render_edge_args(ccb_str *out, const an_edge *e) {
  size_t k = 0;
  if (out == NULL || e == NULL || e->nargs == 0) {
    return;
  }
  ccb_str_append(out, "(");
  for (k = 0; k < e->nargs; k++) {
    if (k > 0) {
      ccb_str_append(out, ", ");
    }
    if (e->args[k] != NULL) {
      if (e->args_named != NULL && e->args_named[k]) {
        // Named argument: shown as written, never evaluated.
        ccb_str_append(out, e->args[k]);
      } else {
        ccb_str_append(out, "\"");
        ccb_str_append(out, e->args[k]);
        ccb_str_append(out, "\"");
      }
      // A trace-filled argument keeps its literal text but carries
      // its provenance, so a filled value is never mistaken for a
      // static one.
      if (e->args_trace != NULL && e->args_trace[k]) {
        ccb_str_append(out, " [trace]");
      }
    } else {
      ccb_str_append(out, "unknown");
    }
  }
  ccb_str_append(out, ")");
}

void an_render_logic_tree(ccb_str *out, an_analysis *p) {
  if (out == NULL || p == NULL || p->nscreens == 0) {
    return;
  }
  an_screen *entry = p->screens[0];
  for (size_t i = 0; i < p->nscreens; i++) {
    if (strcmp(p->screens[i]->name, "Home") == 0) {
      entry = p->screens[i];
      break;
    }
  }
  for (size_t i = 0; i < p->nscreens; i++) {
    an_screen *screen = p->screens[i];
    ccb_str_append(out, screen->name);
    // Chunk A: graph-only nodes carry unknown layout, marked so
    // the tree never presents one as a sketched screen.
    if (screen->graph_only) {
      ccb_str_append(out, " [graph]");
    }
    if (screen == entry) {
      ccb_str_append(out, " (entry)");
    }
    ccb_str_append_c(out, '\n');
    if (screen->root != NULL) {
      an_render_branches(out, screen->root);
    }
    for (size_t j = 0; j < screen->nedges; j++) {
      an_edge *e = &screen->edges[j];
      ccb_str_append(out, "  -> ");
      if (e->target != NULL) {
        ccb_str_append(out, e->target);
      } else {
        ccb_str_append(out, "unknown");
      }
      an_render_edge_args(out, e);
      ccb_str_append(out, " via \"");
      ccb_str_append(out, e->from != NULL ? e->from : "");
      ccb_str_append(out, "\"");
      if (e->branch != NULL) {
        ccb_str_append(out, " [");
        ccb_str_append(out, e->branch);
        ccb_str_append(out, "]");
      }
      // The taken path is highlighted with the trace mark.
      if (e->trace_taken) {
        ccb_str_append(out, " [trace]");
      }
      ccb_str_append(out, "\n");
    }
  }
}
