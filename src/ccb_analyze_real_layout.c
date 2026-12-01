// ccb_analyze_real_layout: layout XML parsing + layout-derived wireframe.
// Split from ccb_analyze_real.c (Chunk 2).

#include "ccb_common.h"
#include "ccb_analyze.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_diag.h"
#include <ctype.h>
#include "ccb_analyze_real_internal.h"

// ---------- layout XML ----------

// Attribute value of attr inside the tag text [start, end): walks
// real attributes, so a name inside another attribute's quoted
// value never matches. Malloc'd, or NULL.
// The quoted value at i (i is the opening quote): 1 with
// *vs_out/*ve_out delimiting the value, or 0 when unterminated.
static int an_quoted_value(const char *text, size_t end, size_t i,
    size_t *vs_out, size_t *ve_out) {
  char quote = text[i];
  size_t vs = i + 1;
  size_t ve = vs;
  while (ve < end && text[ve] != quote) {
    ve++;
  }
  if (ve >= end) {
    return 0;
  }
  *vs_out = vs;
  *ve_out = ve;
  return 1;
}

// The value of attr at [ns, ne) with quoted value [vs, ve):
// malloc'd when the name matches, else NULL.
static char *an_attr_match(const char *text, size_t ns, size_t ne,
    size_t vs, size_t ve, const char *attr, size_t alen) {
  if (ne - ns != alen || memcmp(text + ns, attr, alen) != 0) {
    return NULL;
  }
  char *out = ccb_xmalloc(ve - vs + 1);
  memcpy(out, text + vs, ve - vs);
  out[ve - vs] = '\0';
  return out;
}

// Scan one attribute starting at *i_io (past leading whitespace).
// Returns 1 with *value_out set (malloc'd) when it is `attr`,
// 0 when it is another well-formed attribute (with *i_io past
// it), or -1 when malformed or the tag ends.
static int an_xml_attr_one(const char *text, size_t end, size_t *i_io,
    const char *attr, size_t alen, char **value_out) {
  size_t i = *i_io;
  size_t ns = 0;
  size_t ne = 0;
  size_t vs = 0;
  size_t ve = 0;
  char *out = NULL;
  while (i < end && (text[i] == ' ' || text[i] == '\t' ||
      text[i] == '\n' || text[i] == '\r')) {
    i++;
  }
  if (i >= end || text[i] == '/') {
    return -1;
  }
  ns = i;
  while (i < end && text[i] != ' ' && text[i] != '\t' &&
      text[i] != '\n' && text[i] != '\r' && text[i] != '=' &&
      text[i] != '/' && text[i] != '>') {
    i++;
  }
  ne = i;
  while (i < end && (text[i] == ' ' || text[i] == '\t' ||
      text[i] == '\n' || text[i] == '\r')) {
    i++;
  }
  if (i >= end || text[i] != '=') {
    *i_io = i;
    return 0;
  }
  i++;
  while (i < end && (text[i] == ' ' || text[i] == '\t' ||
      text[i] == '\n' || text[i] == '\r')) {
    i++;
  }
  if (i >= end || (text[i] != '"' && text[i] != '\'')) {
    return -1;
  }
  if (!an_quoted_value(text, end, i, &vs, &ve)) {
    return -1;
  }
  out = an_attr_match(text, ns, ne, vs, ve, attr, alen);
  if (out != NULL) {
    *value_out = out;
    return 1;
  }
  *i_io = ve + 1;
  return 0;
}

static char *an_xml_attr(const char *text, size_t start, size_t end,
    const char *attr) {
  size_t i = start;
  size_t alen = strlen(attr);
  while (i < end) {
    char *value = NULL;
    int rc = an_xml_attr_one(text, end, &i, attr, alen, &value);
    if (rc != 0) {
      return rc > 0 ? value : NULL;
    }
  }
  return NULL;
}

an_layout *an_layout_find(an_layout **layouts, size_t nlayouts,
    const char *name) {
  size_t i = 0;
  for (i = 0; i < nlayouts; i++) {
    if (strcmp(layouts[i]->name, name) == 0) {
      return layouts[i];
    }
  }
  return NULL;
}

// Scan one layout file's tags for Button elements. Only the three
// attributes preview needs are read; anything else is skipped,
// never guessed.
// Skip an XML comment starting at i ("<!--...-->"). Returns the
// position past it, or (size_t)-1 when the comment is unterminated.
static size_t an_skip_xml_comment(const char *text, size_t len,
    size_t i) {
  size_t j = 0;
  for (j = i + 4; j + 3 <= len; j++) {
    if (memcmp(text + j, "-->", 3) == 0) {
      return j + 3;
    }
  }
  return (size_t)-1;
}

// Find the '>' closing the tag starting at i (skipping quoted
// sections). Returns 1 with *gt_out set, or 0 when unterminated.
static int an_tag_end(const char *text, size_t len, size_t i,
    size_t *gt_out) {
  char quote = '\0';
  for (size_t k = i + 1; k < len; k++) {
    if (quote != '\0') {
      if (text[k] == quote) {
        quote = '\0';
      }
      continue;
    }
    if (text[k] == '"' || text[k] == '\'') {
      quote = text[k];
    } else if (text[k] == '>') {
      *gt_out = k;
      return 1;
    }
  }
  return 0;
}

// The local tag name: strip the package prefix up to the last '.'
// (android.widget.Button -> Button).
static void an_local_name(const char *text, size_t ns, size_t ne,
    const char **local_io, size_t *local_len_io) {
  const char *local = text + ns;
  size_t local_len = ne - ns;
  for (size_t d = 0; d < local_len; d++) {
    if (local[d] == '.') {
      local = text + ns + d + 1;
      local_len = ne - (ns + d + 1);
    }
  }
  *local_io = local;
  *local_len_io = local_len;
}

// The button label: @string/<name> resolved via the strings
// table (falling back to the raw reference), else the raw text,
// else the view id entry.
static char *an_button_label(an_strings *strings,
    const char *raw_text, const char *entry) {
  if (raw_text != NULL && strncmp(raw_text, "@string/", 8) == 0) {
    const char *resolved = an_strings_find(strings, raw_text + 8);
    return ccb_xstrdup(resolved != NULL ? resolved : raw_text);
  }
  if (raw_text != NULL) {
    return ccb_xstrdup(raw_text);
  }
  return ccb_xstrdup(entry);
}

// Append one button (id entry, label, onClick method) to the layout.
static void an_layout_add_button(an_layout *layout, const char *entry,
    char *label, char *method) {
  if (layout->nbuttons == layout->capbuttons) {
    size_t ncap = layout->capbuttons == 0 ? 8 :
      layout->capbuttons * 2;
    layout->buttons = ccb_xrealloc(layout->buttons,
      ncap * sizeof(*layout->buttons));
    layout->capbuttons = ncap;
  }
  layout->buttons[layout->nbuttons].id = ccb_xstrdup(entry);
  layout->buttons[layout->nbuttons].label = label;
  layout->buttons[layout->nbuttons].method = method;
  layout->nbuttons++;
}

void an_scan_layout_file(const char *text, size_t len,
    const char *layout_name, const char *layout_path,
    an_layout ***layouts_io, size_t *nlayouts_io,
    an_strings *strings) {
  size_t i = 0;
  an_layout *layout = an_layout_find(*layouts_io, *nlayouts_io,
    layout_name);
  if (layout == NULL) {
    layout = ccb_xcalloc(1, sizeof(*layout));
    layout->name = ccb_xstrdup(layout_name);
    layout->path = ccb_xstrdup(layout_path);
    *layouts_io = ccb_xrealloc(*layouts_io,
      (*nlayouts_io + 1) * sizeof(**layouts_io));
    (*layouts_io)[*nlayouts_io] = layout;
    (*nlayouts_io)++;
  }
  while (i < len) {
    size_t gt = 0;
    size_t ns = 0;
    size_t ne = 0;
    const char *local = NULL;
    size_t local_len = 0;
    if (i + 4 <= len && memcmp(text + i, "<!--", 4) == 0) {
      size_t after = an_skip_xml_comment(text, len, i);
      if (after == (size_t)-1) {
        break;
      }
      i = after;
      continue;
    }
    if (text[i] != '<') {
      i++;
      continue;
    }
    if (i + 1 >= len || text[i + 1] == '/' || text[i + 1] == '?' ||
        text[i + 1] == '!') {
      while (i < len && text[i] != '>') {
        i++;
      }
      if (i < len) {
        i++;
      }
      continue;
    }
    if (!an_tag_end(text, len, i, &gt)) {
      break;
    }
    ns = i + 1;
    ne = ns;
    while (ne < gt && text[ne] != ' ' && text[ne] != '\t' &&
        text[ne] != '\n' && text[ne] != '\r' && text[ne] != '/' &&
        text[ne] != '>') {
      ne++;
    }
    an_local_name(text, ns, ne, &local, &local_len);
    if (local_len >= 6 &&
        memcmp(local + local_len - 6, "Button", 6) == 0) {
      char *id = an_xml_attr(text, ns, gt, "android:id");
      char *raw_text = an_xml_attr(text, ns, gt, "android:text");
      char *method = an_xml_attr(text, ns, gt, "android:onClick");
      if (id != NULL) {
        const char *slash = strrchr(id, '/');
        const char *entry = slash != NULL ? slash + 1 : id;
        char *label = an_button_label(strings, raw_text, entry);
        an_layout_add_button(layout, entry, label, method);
        free(id);
        free(raw_text);
      } else {
        free(raw_text);
        free(method);
      }
    }
    i = gt + 1;
  }
}

// ---------- layout-derived wireframe (Chunk 2) ----------

// Map one layout element to its wireframe box type. Only the
// shapes the task names get a specific type; everything else is a
// generic box — never a guess about what it renders as. Suffix
// matching, so fully-qualified and AppCompat names map the same
// way (AppCompatButton ends in Button, like Button itself).
static const char *an_wire_type(const char *local, size_t local_len,
    const char *text, size_t tag_start, size_t tag_end) {
  if (local_len >= 12 &&
      memcmp(local + local_len - 12, "LinearLayout", 12) == 0) {
    char *orient = an_xml_attr(text, tag_start, tag_end,
      "android:orientation");
    int vertical = orient != NULL && strcmp(orient, "vertical") == 0;
    free(orient);
    // Android's default LinearLayout orientation is horizontal.
    return vertical ? "column" : "row";
  }
  if (local_len >= 8 &&
      memcmp(local + local_len - 8, "TextView", 8) == 0) {
    return "text";
  }
  if (local_len >= 6 &&
      memcmp(local + local_len - 6, "Button", 6) == 0) {
    return "button";
  }
  if (local_len >= 8 &&
      memcmp(local + local_len - 8, "EditText", 8) == 0) {
    return "textfield";
  }
  if (local_len >= 9 &&
      memcmp(local + local_len - 9, "ImageView", 9) == 0) {
    return "image";
  }
  if (local_len == 5 && memcmp(local, "merge", 5) == 0) {
    // A <merge> root has no parent to merge into: stack its
    // children vertically, like a vertical LinearLayout.
    return "column";
  }
  return "box";
}

// Skip an XML comment at the cursor. Returns 1 when a comment was
// skipped (cursor past "-->", or at len on an unterminated one),
// 0 when the cursor is not at a comment.
static int an_wire_skip_comment(an_wire_cursor *c) {
  if (c->pos + 4 > c->len || memcmp(c->text + c->pos, "<!--", 4) != 0) {
    return 0;
  }
  size_t j = c->pos + 4;
  while (j + 3 <= c->len && memcmp(c->text + j, "-->", 3) != 0) {
    j++;
  }
  c->pos = j + 3 <= c->len ? j + 3 : c->len;
  return 1;
}

// Skip a processing instruction at the cursor. Returns 1 when one
// was skipped (cursor past "?>" or at len), 0 otherwise.
static int an_wire_skip_pi(an_wire_cursor *c) {
  if (c->pos + 2 > c->len || memcmp(c->text + c->pos, "<?", 2) != 0) {
    return 0;
  }
  size_t j = c->pos + 2;
  while (j + 1 < c->len &&
      !(c->text[j] == '?' && c->text[j + 1] == '>')) {
    j++;
  }
  c->pos = j + 1 < c->len ? j + 2 : c->len;
  return 1;
}

static void an_wire_skip_junk(an_wire_cursor *c) {
  for (;;) {
    while (c->pos < c->len && (c->text[c->pos] == ' ' ||
        c->text[c->pos] == '\t' || c->text[c->pos] == '\n' ||
        c->text[c->pos] == '\r')) {
      c->pos++;
    }
    if (an_wire_skip_comment(c)) {
      continue;
    }
    if (an_wire_skip_pi(c)) {
      continue;
    }
    return;
  }
}

// One dimension spec from a layout_width/height value: a literal
// "Ndp"/"Ndip"/"Npx"/"N" is N, match_parent/fill_parent is
// AN_SPEC_MATCH, wrap_content (or an absent value) is AN_SPEC_WRAP,
// and anything else — a resource reference, 0dp, an unknown unit —
// is AN_SPEC_ZERO (no geometry: the checks skip zero-sized boxes,
// so an unresolvable size never warns spuriously).
static long an_dim_spec(char *value) {
  long n = 0;
  char *end = NULL;
  if (value == NULL) {
    return AN_SPEC_WRAP;
  }
  if (strcmp(value, "match_parent") == 0 ||
      strcmp(value, "fill_parent") == 0) {
    return AN_SPEC_MATCH;
  }
  if (strcmp(value, "wrap_content") == 0) {
    return AN_SPEC_WRAP;
  }
  n = strtol(value, &end, 10);
  if (end == value) {
    return AN_SPEC_ZERO;
  }
  if (*end == '\0' || strcmp(end, "dp") == 0 ||
      strcmp(end, "dip") == 0 || strcmp(end, "px") == 0) {
    if (n <= 0) {
      return AN_SPEC_ZERO;
    }
    return n;
  }
  return AN_SPEC_ZERO;
}

// One margin value in dp; absent or unparseable is 0. Negative
// margins are real (Android allows them) and are kept: they can
// push a box off-screen, which is exactly what P1004 reports.
static long an_margin_value(char *value) {
  long n = 0;
  char *end = NULL;
  if (value == NULL) {
    return 0;
  }
  n = strtol(value, &end, 10);
  if (end == value) {
    return 0;
  }
  if (*end == '\0' || strcmp(end, "dp") == 0 ||
      strcmp(end, "dip") == 0 || strcmp(end, "px") == 0) {
    return n;
  }
  return 0;
}

// Parse one element at the cursor (which must be at '<').
// Returns the box, or NULL on malformed input. On return the
// cursor is past the element's close tag (or at len). A mismatched
// close tag ends the current element; malformed input stops the
// subtree, never crashes and never loops: every path either
// returns or advances past at least the open tag.
static an_box *an_wire_element(an_wire_cursor *c, int depth) {
  size_t gt = 0;
  size_t ns = 0;
  size_t ne = 0;
  const char *local = NULL;
  size_t local_len = 0;
  char quote = '\0';
  int found = 0;
  size_t k = 0;
  int self_close = 0;
  const char *type = NULL;
  char *label = NULL;
  an_box *box = NULL;
  if (c->pos >= c->len || c->text[c->pos] != '<' ||
      c->pos + 1 >= c->len || c->text[c->pos + 1] == '/' ||
      c->text[c->pos + 1] == '?' || c->text[c->pos + 1] == '!') {
    return NULL;
  }
  for (k = c->pos + 1; k < c->len; k++) {
    if (quote != '\0') {
      if (c->text[k] == quote) {
        quote = '\0';
      }
      continue;
    }
    if (c->text[k] == '"' || c->text[k] == '\'') {
      quote = c->text[k];
    } else if (c->text[k] == '>') {
      gt = k;
      found = 1;
      break;
    }
  }
  if (!found) {
    c->pos = c->len;
    return NULL;
  }
  self_close = gt > c->pos + 1 && c->text[gt - 1] == '/';
  ns = c->pos + 1;
  ne = ns;
  while (ne < gt && c->text[ne] != ' ' && c->text[ne] != '\t' &&
      c->text[ne] != '\n' && c->text[ne] != '\r' &&
      c->text[ne] != '/' && c->text[ne] != '>') {
    ne++;
  }
  local = c->text + ns;
  local_len = ne - ns;
  {
    size_t d = 0;
    for (d = 0; d < local_len; d++) {
      if (local[d] == '.') {
        local = c->text + ns + d + 1;
        local_len = ne - (ns + d + 1);
      }
    }
  }
  if (local_len == 0) {
    c->pos = gt + 1;
    return NULL;
  }
  type = an_wire_type(local, local_len, c->text, ns, gt);
  // android:text is the label for every element that has one,
  // kept raw here — an "@string/..." reference resolves with the
  // other component labels later in the load, exactly like the
  // synthetic Button labels Chunk 1 already produces.
  label = an_xml_attr(c->text, ns, gt, "android:text");
  box = an_box_new(c->arena, ccb_arena_strdup(c->arena, type),
    label != NULL ? ccb_arena_strdup(c->arena, label) : NULL);
  free(label);
  // Geometry spec for the layout pass: literal sizes, match_parent,
  // wrap_content, and margins. layout_margin sets all four sides;
  // a side-specific margin overrides it (Left beats Start: RTL is
  // not modelled, the LTR side wins when both are present).
  {
    char *w = an_xml_attr(c->text, ns, gt, "android:layout_width");
    char *h = an_xml_attr(c->text, ns, gt, "android:layout_height");
    char *m = an_xml_attr(c->text, ns, gt, "android:layout_margin");
    char *ml = an_xml_attr(c->text, ns, gt,
      "android:layout_marginLeft");
    char *ms = an_xml_attr(c->text, ns, gt,
      "android:layout_marginStart");
    char *mr = an_xml_attr(c->text, ns, gt,
      "android:layout_marginRight");
    char *me = an_xml_attr(c->text, ns, gt,
      "android:layout_marginEnd");
    char *mt = an_xml_attr(c->text, ns, gt,
      "android:layout_marginTop");
    char *mb = an_xml_attr(c->text, ns, gt,
      "android:layout_marginBottom");
    box->spec_w = an_dim_spec(w);
    box->spec_h = an_dim_spec(h);
    box->m_left = an_margin_value(m);
    box->m_top = an_margin_value(m);
    box->m_right = an_margin_value(m);
    box->m_bottom = an_margin_value(m);
    if (ml != NULL) {
      box->m_left = an_margin_value(ml);
    }
    if (ms != NULL && ml == NULL) {
      box->m_left = an_margin_value(ms);
    }
    if (mr != NULL) {
      box->m_right = an_margin_value(mr);
    }
    if (me != NULL && mr == NULL) {
      box->m_right = an_margin_value(me);
    }
    if (mt != NULL) {
      box->m_top = an_margin_value(mt);
    }
    if (mb != NULL) {
      box->m_bottom = an_margin_value(mb);
    }
    free(w);
    free(h);
    free(m);
    free(ml);
    free(ms);
    free(mr);
    free(me);
    free(mt);
    free(mb);
  }
  c->pos = gt + 1;
  if (self_close || depth >= AN_WIRE_MAX_DEPTH) {
    return box;
  }
  for (;;) {
    an_wire_skip_junk(c);
    if (c->pos >= c->len) {
      return box;
    }
    if (c->text[c->pos] == '<' && c->pos + 1 < c->len &&
        c->text[c->pos + 1] == '/') {
      size_t close_gt = c->pos;
      while (close_gt < c->len && c->text[close_gt] != '>') {
        close_gt++;
      }
      c->pos = close_gt < c->len ? close_gt + 1 : c->len;
      return box;
    }
    if (c->text[c->pos] != '<') {
      while (c->pos < c->len && c->text[c->pos] != '<') {
        c->pos++;
      }
      continue;
    }
    {
      an_box *child = an_wire_element(c, depth + 1);
      if (child != NULL) {
        an_box_add_child(c->arena, box, child);
      } else if (c->pos >= c->len) {
        return box;
      }
    }
  }
}

// Build the wireframe box tree for one layout file: a "screen"
// root whose single child is the layout's root element. Returns
// NULL when the file is unreadable or holds no element (the caller
// keeps the synthetic Button root).
an_box *an_layout_wireframe(ccb_arena *arena,
    const char *layout_path) {
  char *text = NULL;
  size_t len = 0;
  an_wire_cursor c;
  an_box *root = NULL;
  an_box *child = NULL;
  if (layout_path == NULL ||
      ccb_read_file(layout_path, &text, &len) != CCB_OK) {
    return NULL;
  }
  c.text = text;
  c.len = len;
  c.pos = 0;
  c.arena = arena;
  an_wire_skip_junk(&c);
  child = c.pos < len ? an_wire_element(&c, 0) : NULL;
  free(text);
  if (child == NULL) {
    return NULL;
  }
  root = an_box_new(arena, ccb_arena_strdup(arena, "screen"), NULL);
  root->spec_w = AN_SPEC_MATCH;
  root->spec_h = AN_SPEC_MATCH;
  an_box_add_child(arena, root, child);
  return root;
}

// Resolve "@string/<name>" component labels in a wireframe tree
// with the strings table, before geometry measures them: a
// wrap_content box sizes from the resolved text, not the
// reference. Unresolvable references keep the raw text —
// an_res_resolve_labels warns P1016 for those later, so this pass
// stays silent. Branch labels are conditions, not component
// labels, and are left alone, like the assemble pass.
void an_wire_resolve_labels(ccb_arena *arena, an_box *box,
    an_strings *strings) {
  size_t i = 0;
  if (box == NULL) {
    return;
  }
  if (box->label != NULL && strncmp(box->label, "@string/", 8) == 0 &&
      !box->is_branch && box->type != NULL &&
      strcmp(box->type, "branch-entry") != 0) {
    const char *value = an_strings_find(strings, box->label + 8);
    if (value != NULL) {
      box->label = ccb_arena_strdup(arena, value);
    }
  }
  for (i = 0; i < box->nchildren; i++) {
    an_wire_resolve_labels(arena, box->children[i], strings);
  }
}

// ---------- layout geometry (Phase B) ----------

// A static approximation of Android layout, in dp units against a
// fixed phone viewport — not a real layout engine, and documented
// as such in docs/check.md. What it models: literal dp sizes,
// match_parent, wrap_content (sized from painted text via the clip
// model's measure), margins, and vertical/horizontal stacking for
// LinearLayout. What it does not model: ConstraintLayout
// constraints, RelativeLayout rules, weights, 0dp, resource
// dimensions (@dimen/...), and gravity — children of any other
// container start at the container's origin (FrameLayout
// semantics), so genuinely overlapping siblings there warn P1003,
// and a fixed size past the viewport warns P1004. A box whose
// size cannot be resolved stays zero-sized and is skipped by the
// checks, never warned on spuriously.

static int an_geo_is_leaf_type(const an_box *box) {
  if (box == NULL || box->type == NULL) {
    return 0;
  }
  return strcmp(box->type, "text") == 0 ||
    strcmp(box->type, "button") == 0 ||
    strcmp(box->type, "textfield") == 0 ||
    strcmp(box->type, "list") == 0 ||
    strcmp(box->type, "image") == 0 ||
    strcmp(box->type, "spacer") == 0;
}

static int an_geo_is_container(const an_box *box) {
  if (box == NULL) {
    return 0;
  }
  if (an_geo_is_leaf_type(box)) {
    return 0;
  }
  if (box->type != NULL && (strcmp(box->type, "screen") == 0 ||
      strcmp(box->type, "column") == 0 ||
      strcmp(box->type, "row") == 0 ||
      strcmp(box->type, "branch") == 0 ||
      strcmp(box->type, "branch-entry") == 0)) {
    return 1;
  }
  if (box->is_branch) {
    return 1;
  }
  return box->nchildren > 0;
}

// Resolve one dimension: a literal size stands, match_parent
// takes the available size (0 when unknown), a zero/unparseable
// spec stays 0, and wrap_content takes the intrinsic size.
static long an_geo_resolve(long spec, long avail, long intrinsic) {
  if (spec > 0) {
    return spec;
  }
  if (spec == AN_SPEC_MATCH) {
    return avail > 0 ? avail : 0;
  }
  if (spec == AN_SPEC_ZERO) {
    return 0;
  }
  return intrinsic;
}

// Available size for one child of a resolved container: the
// container size less the child's own margins (0 when the margins
// already exceed it), or -1 when the container itself is wrapping
// (its size is not known yet, so a match_parent child resolves
// to 0).
static long an_geo_child_avail(long container_spec, long container_size,
    long m_before, long m_after) {
  long avail = 0;
  if (container_spec == AN_SPEC_WRAP) {
    return -1;
  }
  avail = container_size - m_before - m_after;
  return avail < 0 ? 0 : avail;
}

// Measure a subtree: resolve w/h for every box. A wrap_content
// container aggregates its children (column sums heights, row sums
// widths, any other container takes the max in both axes); a
// fixed/match container measures its children against its own
// resolved size.
static void an_geo_measure(an_box *box, long avail_w, long avail_h) {
  size_t i = 0;
  int is_col = 0;
  int is_row = 0;
  long agg_w = 0;
  long agg_h = 0;
  if (box == NULL) {
    return;
  }
  if (!an_geo_is_container(box)) {
    long rendered = an_box_rendered_width(box);
    box->w = an_geo_resolve(box->spec_w, avail_w,
      rendered >= 0 ? rendered : 0);
    box->h = an_geo_resolve(box->spec_h, avail_h, 1);
    return;
  }
  is_col = box->type != NULL && strcmp(box->type, "column") == 0;
  is_row = box->type != NULL && strcmp(box->type, "row") == 0;
  if (box->spec_w != AN_SPEC_WRAP) {
    box->w = an_geo_resolve(box->spec_w, avail_w, 0);
  }
  if (box->spec_h != AN_SPEC_WRAP) {
    box->h = an_geo_resolve(box->spec_h, avail_h, 0);
  }
  for (i = 0; i < box->nchildren; i++) {
    an_box *child = box->children[i];
    long cav_w = an_geo_child_avail(box->spec_w, box->w,
      child->m_left, child->m_right);
    long cav_h = an_geo_child_avail(box->spec_h, box->h,
      child->m_top, child->m_bottom);
    long total_w = 0;
    long total_h = 0;
    an_geo_measure(child, cav_w, cav_h);
    total_w = child->m_left + child->w + child->m_right;
    total_h = child->m_top + child->h + child->m_bottom;
    if (is_row) {
      agg_w += total_w;
      if (total_h > agg_h) {
        agg_h = total_h;
      }
    } else if (is_col) {
      agg_h += total_h;
      if (total_w > agg_w) {
        agg_w = total_w;
      }
    } else {
      if (total_w > agg_w) {
        agg_w = total_w;
      }
      if (total_h > agg_h) {
        agg_h = total_h;
      }
    }
  }
  if (box->spec_w == AN_SPEC_WRAP) {
    box->w = agg_w;
  }
  if (box->spec_h == AN_SPEC_WRAP) {
    box->h = agg_h;
  }
}

// Position a measured subtree: column stacks children vertically,
// row stacks them horizontally, any other container puts every
// child at its origin (plus margins).
static void an_geo_layout(an_box *box, long x, long y) {
  size_t i = 0;
  long cursor = 0;
  int is_col = 0;
  int is_row = 0;
  if (box == NULL) {
    return;
  }
  box->x = x;
  box->y = y;
  if (!an_geo_is_container(box)) {
    return;
  }
  is_col = box->type != NULL && strcmp(box->type, "column") == 0;
  is_row = box->type != NULL && strcmp(box->type, "row") == 0;
  if (is_col) {
    cursor = y;
    for (i = 0; i < box->nchildren; i++) {
      an_box *child = box->children[i];
      an_geo_layout(child, x + child->m_left, cursor + child->m_top);
      cursor += child->m_top + child->h + child->m_bottom;
    }
    return;
  }
  if (is_row) {
    cursor = x;
    for (i = 0; i < box->nchildren; i++) {
      an_box *child = box->children[i];
      an_geo_layout(child, cursor + child->m_left, y + child->m_top);
      cursor += child->m_left + child->w + child->m_right;
    }
    return;
  }
  for (i = 0; i < box->nchildren; i++) {
    an_box *child = box->children[i];
    an_geo_layout(child, x + child->m_left, y + child->m_top);
  }
}

void an_layout_apply_geometry(an_box *root, long viewport_w,
    long viewport_h) {
  if (root == NULL) {
    return;
  }
  if (viewport_w <= 0) {
    viewport_w = 390;
  }
  if (viewport_h <= 0) {
    viewport_h = 844;
  }
  an_geo_measure(root, viewport_w, viewport_h);
  an_geo_layout(root, 0, 0);
}
