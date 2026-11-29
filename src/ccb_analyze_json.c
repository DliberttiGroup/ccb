// ccb_analyze_json: analysis -> JSON rendering. The machine
// surface for the LSP server and the tree client (see the plan's
// "JSON is the machine surface"): one object, no trailing newline,
// deterministic (stable order, no timestamps). Boxes are not
// emitted — there is no layout geometry to report anymore.
#include "ccb_common.h"
#include "ccb_analyze.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_diag.h"
#include "ccb_json.h"

static void an_json_str(ccb_str *out, const char *s) {
  if (s == NULL) {
    ccb_str_append(out, "null");
  } else {
    ccb_json_escape(out, s);
  }
}

static int an_box_is_branch(an_box *box) {
  return box != NULL && (box->is_branch ||
    (box->type != NULL && strcmp(box->type, "branch") == 0));
}

static void an_json_branches(ccb_str *out, an_box *box, int *first) {
  size_t i = 0;
  if (box == NULL) {
    return;
  }
  if (an_box_is_branch(box)) {
    if (!*first) {
      ccb_str_append(out, ",");
    }
    *first = 0;
    ccb_str_append(out, "{\"label\":");
    if (box->label != NULL) {
      ccb_json_escape(out, box->label);
    } else {
      ccb_str_append(out, "\"\"");
    }
    ccb_str_append(out, ",\"entries\":[");
    for (i = 0; i < box->nchildren; i++) {
      an_box *child = box->children[i];
      if (i > 0) {
        ccb_str_append(out, ",");
      }
      if (child->label != NULL) {
        ccb_json_escape(out, child->label);
      } else {
        ccb_str_append(out, "\"\"");
      }
    }
    // The trace-picked entry, if any. Entries stay plain strings;
    // only a pick adds a field, so unpicked branches render
    // exactly as before.
    {
      const char *picked = NULL;
      for (i = 0; i < box->nchildren; i++) {
        if (box->children[i]->trace_picked) {
          picked = box->children[i]->label;
          break;
        }
      }
      if (picked != NULL) {
        ccb_str_append(out, "],\"picked\":{\"entry\":");
        ccb_json_escape(out, picked);
        ccb_str_append(out, ",\"provenance\":\"trace\"}");
      } else {
        ccb_str_append(out, "]");
      }
    }
    ccb_str_append(out, "}");
  }
  for (i = 0; i < box->nchildren; i++) {
    an_json_branches(out, box->children[i], first);
  }
}

// One screen object, exactly as it appears in the "screens" array
// of an_project_json. first tracks comma separation across calls
// (*first = 1 for the first screen).
static void an_json_screen(ccb_str *out, an_analysis *p,
    an_screen *screen, int *first) {
  size_t j = 0;
  int first_branch = 1;
  an_screen *entry = NULL;
  size_t i = 0;
  if (out == NULL || p == NULL || screen == NULL || first == NULL) {
    return;
  }
  if (p->nscreens > 0) {
    entry = p->screens[0];
    for (i = 0; i < p->nscreens; i++) {
      if (p->screens[i]->name != NULL &&
          strcmp(p->screens[i]->name, "Home") == 0) {
        entry = p->screens[i];
        break;
      }
    }
  }
  if (!*first) {
    ccb_str_append(out, ",");
  }
  *first = 0;
  ccb_str_append(out, "{\"name\":");
  an_json_str(out, screen->name);
  ccb_str_appendf(out, ",\"entry\":%s,\"reachable\":%s",
    screen == entry ? "true" : "false",
    screen->reachable ? "true" : "false");
  if (screen->graph_only) {
    ccb_str_append(out, ",\"graph_only\":true");
  }
  ccb_str_append(out, ",\"edges\":[");
  for (j = 0; j < screen->nedges; j++) {
    an_edge *e = &screen->edges[j];
    size_t k = 0;
    if (j > 0) {
      ccb_str_append(out, ",");
    }
    ccb_str_append(out, "{\"from\":");
    an_json_str(out, e->from);
    ccb_str_append(out, ",\"target\":");
    an_json_str(out, e->target);
    ccb_str_appendf(out, ",\"unknown\":%s", e->unknown ? "true" : "false");
    ccb_str_append(out, ",\"args\":[");
    for (k = 0; k < e->nargs; k++) {
      if (k > 0) {
        ccb_str_append(out, ",");
      }
      an_json_str(out, e->args[k]);
    }
    ccb_str_append(out, "],\"branch\":");
    an_json_str(out, e->branch);
    if (e->trace_taken) {
      ccb_str_append(out, ",\"taken\":true");
    }
    if (e->args_trace != NULL) {
      int has_filled = 0;
      for (k = 0; k < e->nargs; k++) {
        if (e->args_trace[k]) {
          has_filled = 1;
          break;
        }
      }
      if (has_filled) {
        ccb_str_append(out, ",\"args_provenance\":[");
        for (k = 0; k < e->nargs; k++) {
          if (k > 0) {
            ccb_str_append(out, ",");
          }
          ccb_str_append(out, e->args_trace[k] ? "\"trace\"" : "null");
        }
        ccb_str_append(out, "]");
      }
    }
    ccb_str_append(out, "}");
  }
  ccb_str_append(out, "],\"branches\":[");
  if (screen->root != NULL) {
    an_json_branches(out, screen->root, &first_branch);
  }
  ccb_str_append(out, "]}");
}

void an_project_json(ccb_str *out, an_analysis *p) {
  size_t i = 0;
  if (out == NULL || p == NULL) {
    return;
  }
  ccb_str_append(out, "{\"event\":\"analyze\",\"version\":1");
  if (p->trace_applied) {
    ccb_str_appendf(out, ",\"trace\":{\"steps\":%ld}",
      p->trace_step_count);
  }
  ccb_str_append(out, ",\"screens\":[");
  {
    int first = 1;
    for (i = 0; i < p->nscreens; i++) {
      an_json_screen(out, p, p->screens[i], &first);
    }
  }
  ccb_str_append(out, "],\"diagnostics\":[");
  for (i = 0; i < p->diags.count; i++) {
    ccb_diag *d = &p->diags.items[i];
    if (i > 0) {
      ccb_str_append(out, ",");
    }
    ccb_str_append(out, "{\"code\":");
    if (d->code != NULL) {
      ccb_json_escape(out, d->code);
    } else {
      ccb_str_append(out, "\"\"");
    }
    ccb_str_append(out, ",\"phase\":");
    if (d->phase != NULL) {
      ccb_json_escape(out, d->phase);
    } else {
      ccb_str_append(out, "\"\"");
    }
    ccb_str_append(out, ",\"message\":");
    if (d->message != NULL) {
      ccb_json_escape(out, d->message);
    } else {
      ccb_str_append(out, "\"\"");
    }
    ccb_str_append(out, ",\"file\":");
    an_json_str(out, d->file);
    ccb_str_appendf(out, ",\"line\":%ld}", d->line);
  }
  ccb_str_append(out, "]}");
}

void an_project_json_screen(ccb_str *out, an_analysis *p,
    an_screen *screen) {
  int first = 1;
  an_json_screen(out, p, screen, &first);
}
