// ccb_analyze_checks: the layout diagnostics pass, extracted from
// the deleted CSS engine (ccb_preview_css.c), plus the unused-string
// check (CCB-P1013). The layout checks run on laid-out boxes and
// nothing else: overlap (CCB-P1003) between non-ancestor-related
// boxes, off-screen (CCB-P1004) past the root box's bounds, clip
// (CCB-P1009) when a rendered label is wider than its box.
// Zero-sized boxes are skipped, so trees with no geometry
// (flow/real parses, before any layout) never warn spuriously —
// Phase B wires these checks to real-layout boxes. Each code is
// capped at 10 diagnostics per screen, as before. A check reads
// the analysis and appends diagnostics; it never prints, runs
// builds, or writes files.
#include "ccb_common.h"
#include "ccb_analyze.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_diag.h"

// ---------- display width (wcwidth-style, as the renderer did) ----------

static size_t text_utf8_seq_len(const unsigned char *s, size_t remaining) {
  unsigned char c = 0;
  if (remaining == 0) {
    return 0;
  }
  c = s[0];
  if (c < 0x80) {
    return 1;
  }
  if ((c & 0xE0) == 0xC0) {
    return remaining >= 2 ? 2 : 1;
  }
  if ((c & 0xF0) == 0xE0) {
    return remaining >= 3 ? 3 : 1;
  }
  if ((c & 0xF8) == 0xF0) {
    return remaining >= 4 ? 4 : 1;
  }
  return 1;
}

// Decode one sequence to a codepoint; 0 when the bytes are not valid
// UTF-8.
static int text_utf8_decode(const unsigned char *s, size_t len, long *cp) {
  unsigned char c0 = 0;
  unsigned char c1 = 0;
  if (len == 0 || cp == NULL) {
    return 0;
  }
  c0 = s[0];
  if (len == 1) {
    if (c0 < 0x80) {
      *cp = c0;
      return 1;
    }
    return 0;
  }
  c1 = s[1];
  if (c1 < 0x80 || c1 > 0xBF) {
    return 0;
  }
  if (len == 2) {
    if (c0 < 0xC2 || c0 > 0xDF) {
      return 0;
    }
    *cp = ((long)(c0 & 0x1F) << 6) | (c1 & 0x3F);
    return 1;
  }
  if (len == 3) {
    unsigned char c2 = s[2];
    if (c2 < 0x80 || c2 > 0xBF) {
      return 0;
    }
    if (c0 == 0xE0 && c1 < 0xA0) {
      return 0;
    }
    if (c0 == 0xED && c1 > 0x9F) {
      return 0;
    }
    if (c0 < 0xE0 || c0 > 0xEF) {
      return 0;
    }
    *cp = ((long)(c0 & 0x0F) << 12) | ((long)(c1 & 0x3F) << 6) |
      (c2 & 0x3F);
    return 1;
  }
  if (len == 4) {
    unsigned char c2 = s[2];
    unsigned char c3 = s[3];
    if (c2 < 0x80 || c2 > 0xBF || c3 < 0x80 || c3 > 0xBF) {
      return 0;
    }
    if (c0 == 0xF0 && c1 < 0x90) {
      return 0;
    }
    if (c0 == 0xF4 && c1 > 0x8F) {
      return 0;
    }
    if (c0 < 0xF0 || c0 > 0xF4) {
      return 0;
    }
    *cp = ((long)(c0 & 0x07) << 18) | ((long)(c1 & 0x3F) << 12) |
      ((long)(c2 & 0x3F) << 6) | (c3 & 0x3F);
    return 1;
  }
  return 0;
}

// 2 for wide CJK/emoji ranges, 1 otherwise (invalid bytes count as 1).
static int text_char_width(long cp) {
  if ((cp >= 0x1100 && cp <= 0x115F) ||
      (cp >= 0x2329 && cp <= 0x232A) ||
      (cp >= 0x2E80 && cp <= 0xA4CF) ||
      (cp >= 0xAC00 && cp <= 0xD7A3) ||
      (cp >= 0xF900 && cp <= 0xFAFF) ||
      (cp >= 0xFE10 && cp <= 0xFE19) ||
      (cp >= 0xFE30 && cp <= 0xFE6F) ||
      (cp >= 0xFF00 && cp <= 0xFF60) ||
      (cp >= 0xFFE0 && cp <= 0xFFE6) ||
      (cp >= 0x1F000 && cp <= 0x1FAFF) ||
      (cp >= 0x20000 && cp <= 0x2FFFD) ||
      (cp >= 0x30000 && cp <= 0x3FFFD)) {
    return 2;
  }
  return 1;
}

long an_text_display_width(const char *s) {
  long w = 0;
  size_t len = 0;
  size_t i = 0;
  if (s == NULL) {
    return 0;
  }
  len = strlen(s);
  while (i < len) {
    size_t sl = text_utf8_seq_len((const unsigned char *)s + i, len - i);
    long cp = 0;
    if (sl == 0) {
      break;
    }
    if (text_utf8_decode((const unsigned char *)s + i, sl, &cp)) {
      w += text_char_width(cp);
    } else {
      w += 1;
    }
    i += sl;
  }
  return w;
}

// ---------- box shape ----------

static int box_type_eq(const an_box *box, const char *type) {
  return box != NULL && box->type != NULL && strcmp(box->type, type) == 0;
}

static int box_is_leaf_type(const an_box *box) {
  return box_type_eq(box, "text") || box_type_eq(box, "button") ||
    box_type_eq(box, "textfield") || box_type_eq(box, "list") ||
    box_type_eq(box, "image") || box_type_eq(box, "spacer");
}

static int box_is_branch(const an_box *box) {
  return box_type_eq(box, "branch") || box_type_eq(box, "branch-entry") ||
    (box != NULL && box->is_branch);
}

static int box_is_container(const an_box *box) {
  if (box == NULL) {
    return 0;
  }
  if (box_is_leaf_type(box)) {
    return 0;
  }
  if (box_type_eq(box, "screen") || box_type_eq(box, "column") ||
      box_type_eq(box, "row") || box_is_branch(box)) {
    return 1;
  }
  return box->nchildren > 0;
}

// Rendered width of a leaf's painted text in cells, or -1 when it
// paints none. Lists with children paint one "• label" row per child,
// so the widest row decides; bare lists paint "• item" (6 cells).
// No font-size scaling anymore: with no CSS rules the painted width
// is the raw display width, as the renderer painted it at base size.
long an_box_rendered_width(const an_box *box) {
  if (box == NULL || box_is_container(box) || box_is_branch(box)) {
    return -1;
  }
  if (box_type_eq(box, "text")) {
    return box->label != NULL ? an_text_display_width(box->label) : -1;
  }
  if (box_type_eq(box, "button")) {
    return box->label != NULL ? an_text_display_width(box->label) + 4 : 3;
  }
  if (box_type_eq(box, "textfield")) {
    return box->label != NULL ? an_text_display_width(box->label) + 2 : 2;
  }
  if (box_type_eq(box, "list")) {
    size_t k = 0;
    long widest = 6; // "• item" for a bare list or an unlabeled child
    for (k = 0; k < box->nchildren; k++) {
      an_box *child = box->children[k];
      long row = 0;
      if (child != NULL && child->label != NULL) {
        row = 2 + an_text_display_width(child->label);
      } else {
        row = 6;
      }
      if (row > widest) {
        widest = row;
      }
    }
    return widest;
  }
  if (box_type_eq(box, "image")) {
    return 9; // "[ image ]"
  }
  if (box_type_eq(box, "spacer")) {
    return -1;
  }
  // Generic/unknown leaf: "[Type]".
  return box->type != NULL ? an_text_display_width(box->type) + 2 : -1;
}

// ---------- traversal + emission ----------

typedef struct {
  an_box **items;
  size_t count;
  size_t cap;
} box_list;

static void box_list_push(box_list *l, an_box *box) {
  if (l->count == l->cap) {
    size_t ncap = l->cap == 0 ? 16 : l->cap * 2;
    l->items = ccb_xrealloc(l->items, ncap * sizeof(an_box *));
    l->cap = ncap;
  }
  l->items[l->count] = box;
  l->count++;
}

static void collect_boxes(an_box *box, box_list *l) {
  size_t i = 0;
  if (box == NULL) {
    return;
  }
  box_list_push(l, box);
  for (i = 0; i < box->nchildren; i++) {
    collect_boxes(box->children[i], l);
  }
}

static int box_is_ancestor(an_box *anc, an_box *desc) {
  size_t i = 0;
  if (anc == NULL || desc == NULL) {
    return 0;
  }
  if (anc == desc) {
    return 1;
  }
  for (i = 0; i < anc->nchildren; i++) {
    if (box_is_ancestor(anc->children[i], desc)) {
      return 1;
    }
  }
  return 0;
}

typedef struct {
  long p1003;
  long p1004;
  long p1009;
} check_caps;

static void check_diag(ccb_diag_list *diags, check_caps *caps,
    const char *code, const char *message) {
  long *counter = NULL;
  ccb_diag d;
  if (strcmp(code, "CCB-P1003") == 0) {
    counter = &caps->p1003;
  } else if (strcmp(code, "CCB-P1004") == 0) {
    counter = &caps->p1004;
  } else {
    counter = &caps->p1009;
  }
  if (*counter >= 10) {
    return;
  }
  (*counter)++;
  ccb_diag_init(&d);
  ccb_diag_set_full(&d, code, "analyze", message, NULL, -1, -1,
    NULL, NULL, NULL);
  ccb_diag_list_push(diags, &d);
}

static void check_overlap(ccb_diag_list *diags, check_caps *caps,
    box_list *all) {
  size_t i = 0;
  size_t j = 0;
  for (i = 0; i < all->count; i++) {
    for (j = i + 1; j < all->count; j++) {
      an_box *a = all->items[i];
      an_box *b = all->items[j];
      ccb_str msg;
      if (a->w <= 0 || a->h <= 0 || b->w <= 0 || b->h <= 0) {
        continue;
      }
      if (box_is_ancestor(a, b) || box_is_ancestor(b, a)) {
        continue;
      }
      if (a->x < b->x + b->w && b->x < a->x + a->w &&
          a->y < b->y + b->h && b->y < a->y + a->h) {
        ccb_str_init(&msg);
        ccb_str_append(&msg, "boxes overlap: '");
        ccb_str_append(&msg, a->type != NULL ? a->type : "?");
        ccb_str_append(&msg, "' and '");
        ccb_str_append(&msg, b->type != NULL ? b->type : "?");
        ccb_str_append(&msg, "'");
        check_diag(diags, caps, "CCB-P1003",
          msg.buf != NULL ? msg.buf : "");
        ccb_str_free(&msg);
      }
    }
  }
}

static void check_offscreen(ccb_diag_list *diags, check_caps *caps,
    box_list *all, long interior, long root_h) {
  size_t i = 0;
  for (i = 0; i < all->count; i++) {
    an_box *b = all->items[i];
    ccb_str msg;
    // Zero-sized boxes carry no geometry (flow/real parses, before
    // any layout): they are skipped, never off-screen.
    if (b->w <= 0 || b->h <= 0) {
      continue;
    }
    if (b->x < 0 || b->y < 0 || b->x + b->w > interior ||
        b->y + b->h > root_h) {
      ccb_str_init(&msg);
      ccb_str_append(&msg, "box '");
      ccb_str_append(&msg, b->type != NULL ? b->type : "?");
      ccb_str_append(&msg, "' extends past the interior bounds");
      check_diag(diags, caps, "CCB-P1004",
        msg.buf != NULL ? msg.buf : "");
      ccb_str_free(&msg);
    }
  }
}

static void check_clip(ccb_diag_list *diags, check_caps *caps,
    box_list *all) {
  size_t i = 0;
  for (i = 0; i < all->count; i++) {
    an_box *b = all->items[i];
    long rendered = 0;
    ccb_str msg;
    // Zero-sized boxes carry no geometry: a label cannot clip in a
    // box with no width.
    if (b->w <= 0 || b->h <= 0) {
      continue;
    }
    rendered = an_box_rendered_width(b);
    if (rendered < 0) {
      continue;
    }
    if (rendered > b->w) {
      ccb_str_init(&msg);
      ccb_str_append(&msg, "text clipped to its box: '");
      ccb_str_append(&msg, b->label != NULL ? b->label :
        (b->type != NULL ? b->type : "?"));
      ccb_str_append(&msg, "'");
      check_diag(diags, caps, "CCB-P1009",
        msg.buf != NULL ? msg.buf : "");
      ccb_str_free(&msg);
    }
  }
}

void an_check_screen_boxes(const an_analysis *a, an_screen *screen,
    ccb_diag_list *diags) {
  an_box *root = NULL;
  box_list all;
  check_caps caps;
  (void)a;
  if (screen == NULL || screen->root == NULL || diags == NULL) {
    return;
  }
  root = screen->root;
  memset(&all, 0, sizeof(all));
  memset(&caps, 0, sizeof(caps));
  collect_boxes(root, &all);
  // The root box carries the screen bounds: its width is the
  // interior width, its height the vertical bound. Boxes past
  // either are off-screen (absolute boxes past the root height
  // used to be clipped by the renderer, hence off-screen).
  check_overlap(diags, &caps, &all);
  check_offscreen(diags, &caps, &all, root->w, root->h);
  check_clip(diags, &caps, &all);
  free(all.items);
}

// Unused resources (CCB-P1013): a defined name no label, code,
// or XML references. One shared loop over a defined/used pair;
// the three public checks differ only in the sets and the kind
// word in the message. Capped at 10 diagnostics per project per
// kind, like the layout checks per screen.
static void check_unused_set(const an_analysis *a,
    ccb_diag_list *diags, char **defined, size_t ndefined,
    char **used, size_t nused, const char *kind) {
  size_t i = 0;
  size_t u = 0;
  long emitted = 0;
  if (a == NULL || diags == NULL) {
    return;
  }
  for (i = 0; i < ndefined; i++) {
    const char *name = defined[i];
    int is_used = 0;
    ccb_diag d;
    ccb_str msg;
    if (name == NULL) {
      continue;
    }
    for (u = 0; u < nused; u++) {
      if (used[u] != NULL && strcmp(used[u], name) == 0) {
        is_used = 1;
        break;
      }
    }
    if (is_used || emitted >= 10) {
      continue;
    }
    emitted++;
    ccb_str_init(&msg);
    ccb_str_append(&msg, "unused ");
    ccb_str_append(&msg, kind);
    ccb_str_append(&msg, " resource '");
    ccb_str_append(&msg, name);
    ccb_str_append(&msg, "'");
    ccb_diag_init(&d);
    ccb_diag_set_full(&d, "CCB-P1013", "analyze",
      msg.buf != NULL ? msg.buf : "", NULL, -1, -1, NULL, NULL, NULL);
    ccb_diag_list_push(diags, &d);
    ccb_str_free(&msg);
  }
}

void an_check_unused_strings(const an_analysis *a,
    ccb_diag_list *diags) {
  if (a == NULL) {
    return;
  }
  check_unused_set(a, diags, a->defined_strings, a->ndefined_strings,
    a->used_strings, a->nused_strings, "string");
}

void an_check_unused_layouts(const an_analysis *a,
    ccb_diag_list *diags) {
  if (a == NULL) {
    return;
  }
  check_unused_set(a, diags, a->defined_layouts, a->ndefined_layouts,
    a->used_layouts, a->nused_layouts, "layout");
}

void an_check_unused_drawables(const an_analysis *a,
    ccb_diag_list *diags) {
  if (a == NULL) {
    return;
  }
  check_unused_set(a, diags, a->defined_drawables,
    a->ndefined_drawables, a->used_drawables, a->nused_drawables,
    "drawable");
}

// Unresolved @layout/ and @drawable/ references (CCB-P1016): a
// used name with no defined entry. The references come from the
// same plain text scans as the used sets (R.layout/R.drawable in
// Kotlin, @layout/@drawable in the manifest and every res XML
// file), so a reference in a comment can warn; that is the
// documented cost of the scan. Capped at 10 diagnostics per
// project per kind, like the unused checks.
static void check_unresolved_set(const an_analysis *a,
    ccb_diag_list *diags, char **used, size_t nused,
    char **defined, size_t ndefined, const char *kind,
    const char *prefix) {
  size_t i = 0;
  size_t d = 0;
  long emitted = 0;
  if (a == NULL || diags == NULL) {
    return;
  }
  for (i = 0; i < nused; i++) {
    const char *name = used[i];
    int is_defined = 0;
    ccb_diag diag;
    ccb_str msg;
    if (name == NULL) {
      continue;
    }
    for (d = 0; d < ndefined; d++) {
      if (defined[d] != NULL && strcmp(defined[d], name) == 0) {
        is_defined = 1;
        break;
      }
    }
    if (is_defined || emitted >= 10) {
      continue;
    }
    emitted++;
    ccb_str_init(&msg);
    ccb_str_append(&msg, "unresolved @");
    ccb_str_append(&msg, kind);
    ccb_str_append(&msg, " reference '");
    ccb_str_append(&msg, prefix);
    ccb_str_append(&msg, name);
    ccb_str_append(&msg, "'");
    ccb_diag_init(&diag);
    ccb_diag_set_full(&diag, "CCB-P1016", "analyze",
      msg.buf != NULL ? msg.buf : "", NULL, -1, -1, NULL, NULL, NULL);
    ccb_diag_list_push(diags, &diag);
    ccb_str_free(&msg);
  }
}

void an_check_unresolved_resources(const an_analysis *a,
    ccb_diag_list *diags) {
  if (a == NULL) {
    return;
  }
  check_unresolved_set(a, diags, a->used_layouts, a->nused_layouts,
    a->defined_layouts, a->ndefined_layouts, "layout", "@layout/");
  check_unresolved_set(a, diags, a->used_drawables,
    a->nused_drawables, a->defined_drawables, a->ndefined_drawables,
    "drawable", "@drawable/");
}
