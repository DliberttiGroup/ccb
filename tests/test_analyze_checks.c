// Tests for the layout checks (CCB-P1003 overlap, CCB-P1004
// off-screen, CCB-P1009 clip) in the analysis core. Boxes are built
// by hand with explicit geometry, so each case controls sizes
// exactly. All paths derive from __FILE__; the tests never depend
// on the working directory.
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_analyze.h"
#include "ccb_diag.h"

static an_box *mk_box(ccb_arena *a, const char *type, const char *label,
    long x, long y, long w, long h) {
  an_box *b = ccb_arena_alloc(a, sizeof(*b));
  memset(b, 0, sizeof(*b));
  b->type = type != NULL ? ccb_arena_strdup(a, type) : NULL;
  b->label = label != NULL ? ccb_arena_strdup(a, label) : NULL;
  b->x = x;
  b->y = y;
  b->w = w;
  b->h = h;
  return b;
}

static void add_child(ccb_arena *a, an_box *parent, an_box *child) {
  an_box **arr = ccb_arena_alloc(a,
    (parent->nchildren + 1) * sizeof(an_box *));
  if (parent->nchildren > 0) {
    memcpy(arr, parent->children,
      parent->nchildren * sizeof(an_box *));
  }
  arr[parent->nchildren] = child;
  parent->children = arr;
  parent->nchildren++;
  parent->capchildren = parent->nchildren;
}

// Run the checks on a screen whose root has the given bounds and
// children, and return the number of diagnostics with the code.
static long check_count(const char *code, long root_w, long root_h,
    an_box **kids, size_t nkids) {
  ccb_arena *a = ccb_arena_create();
  an_analysis p;
  an_screen screen;
  ccb_diag_list diags;
  size_t i = 0;
  long n = 0;
  memset(&p, 0, sizeof(p));
  memset(&screen, 0, sizeof(screen));
  p.arena = a;
  screen.name = ccb_arena_strdup(a, "S");
  screen.root = mk_box(a, "screen", NULL, 0, 0, root_w, root_h);
  for (i = 0; i < nkids; i++) {
    add_child(a, screen.root, kids[i]);
  }
  ccb_diag_list_init(&diags);
  an_check_screen_boxes(&p, &screen, &diags);
  for (i = 0; i < diags.count; i++) {
    if (strcmp(diags.items[i].code, code) == 0) {
      n++;
    }
  }
  ccb_diag_list_free(&diags);
  ccb_arena_destroy(a);
  return n;
}

static void test_overlap(void) {
  ccb_arena *a = ccb_arena_create();
  an_box *kids[2];
  // Siblings overlapping in both axes.
  kids[0] = mk_box(a, "text", "a", 0, 0, 10, 2);
  kids[1] = mk_box(a, "text", "b", 5, 1, 10, 2);
  CHECK(check_count("CCB-P1003", 40, 20, kids, 2) == 1);
  // Disjoint siblings: no warning.
  kids[0] = mk_box(a, "text", "a", 0, 0, 10, 2);
  kids[1] = mk_box(a, "text", "b", 20, 0, 10, 2);
  CHECK(check_count("CCB-P1003", 40, 20, kids, 2) == 0);
  // Touching edges share no area: no warning.
  kids[0] = mk_box(a, "text", "a", 0, 0, 10, 2);
  kids[1] = mk_box(a, "text", "b", 10, 0, 10, 2);
  CHECK(check_count("CCB-P1003", 40, 20, kids, 2) == 0);
  // Overlap in one axis only: no warning.
  kids[0] = mk_box(a, "text", "a", 0, 0, 10, 2);
  kids[1] = mk_box(a, "text", "b", 5, 5, 10, 2);
  CHECK(check_count("CCB-P1003", 40, 20, kids, 2) == 0);
  // A zero-sized box overlapping a real one: skipped.
  kids[0] = mk_box(a, "text", "a", 0, 0, 10, 2);
  kids[1] = mk_box(a, "text", "b", 5, 1, 0, 0);
  CHECK(check_count("CCB-P1003", 40, 20, kids, 2) == 0);
  ccb_arena_destroy(a);
}

static void test_overlap_ancestor(void) {
  ccb_arena *a = ccb_arena_create();
  an_box *col = mk_box(a, "column", NULL, 0, 0, 20, 10);
  an_box *kid = mk_box(a, "text", "a", 2, 2, 10, 2);
  an_box *kids[1];
  // A container always overlaps its own child: never a warning.
  add_child(a, col, kid);
  kids[0] = col;
  CHECK(check_count("CCB-P1003", 40, 20, kids, 1) == 0);
  ccb_arena_destroy(a);
}

static void test_overlap_cap(void) {
  ccb_arena *a = ccb_arena_create();
  an_box *kids[12];
  size_t i = 0;
  // Twelve overlapping pairs, all at the same spot: capped at 10.
  for (i = 0; i < 12; i++) {
    kids[i] = mk_box(a, "text", "a", 0, 0, 10, 2);
  }
  CHECK(check_count("CCB-P1003", 40, 20, kids, 12) == 10);
  ccb_arena_destroy(a);
}

static void test_offscreen(void) {
  ccb_arena *a = ccb_arena_create();
  an_box *kids[1];
  // Inside the root bounds: no warning.
  kids[0] = mk_box(a, "text", "a", 0, 0, 10, 2);
  CHECK(check_count("CCB-P1004", 40, 20, kids, 1) == 0);
  // Past the right edge.
  kids[0] = mk_box(a, "text", "a", 35, 0, 10, 2);
  CHECK(check_count("CCB-P1004", 40, 20, kids, 1) == 1);
  // Exactly at the right edge: inside.
  kids[0] = mk_box(a, "text", "a", 30, 0, 10, 2);
  CHECK(check_count("CCB-P1004", 40, 20, kids, 1) == 0);
  // Negative x.
  kids[0] = mk_box(a, "text", "a", -1, 0, 10, 2);
  CHECK(check_count("CCB-P1004", 40, 20, kids, 1) == 1);
  // Past the bottom edge.
  kids[0] = mk_box(a, "text", "a", 0, 19, 10, 2);
  CHECK(check_count("CCB-P1004", 40, 20, kids, 1) == 1);
  // Negative y.
  kids[0] = mk_box(a, "text", "a", 0, -1, 10, 2);
  CHECK(check_count("CCB-P1004", 40, 20, kids, 1) == 1);
  // Zero-sized boxes carry no geometry: never off-screen, even at
  // negative coordinates.
  kids[0] = mk_box(a, "text", "a", -5, -5, 0, 0);
  CHECK(check_count("CCB-P1004", 40, 20, kids, 1) == 0);
  ccb_arena_destroy(a);
}

static void test_clip(void) {
  ccb_arena *a = ccb_arena_create();
  an_box *kids[1];
  // Text wider than its box.
  kids[0] = mk_box(a, "text", "hello", 0, 0, 3, 1);
  CHECK(check_count("CCB-P1009", 40, 20, kids, 1) == 1);
  // Text that fits exactly.
  kids[0] = mk_box(a, "text", "hello", 0, 0, 5, 1);
  CHECK(check_count("CCB-P1009", 40, 20, kids, 1) == 0);
  // Button adds 4 cells of chrome ([ ] around the label).
  kids[0] = mk_box(a, "button", "OK", 0, 0, 5, 1);
  CHECK(check_count("CCB-P1009", 40, 20, kids, 1) == 1);
  kids[0] = mk_box(a, "button", "OK", 0, 0, 6, 1);
  CHECK(check_count("CCB-P1009", 40, 20, kids, 1) == 0);
  // Textfield adds 2 cells.
  kids[0] = mk_box(a, "textfield", "ab", 0, 0, 3, 1);
  CHECK(check_count("CCB-P1009", 40, 20, kids, 1) == 1);
  // Wide CJK chars occupy 2 cells each.
  kids[0] = mk_box(a, "text", "你好", 0, 0, 3, 1);
  CHECK(check_count("CCB-P1009", 40, 20, kids, 1) == 1);
  kids[0] = mk_box(a, "text", "你好", 0, 0, 4, 1);
  CHECK(check_count("CCB-P1009", 40, 20, kids, 1) == 0);
  // Image paints "[ image ]" (9 cells).
  kids[0] = mk_box(a, "image", NULL, 0, 0, 8, 1);
  CHECK(check_count("CCB-P1009", 40, 20, kids, 1) == 1);
  // Bare list paints "• item" (6 cells).
  kids[0] = mk_box(a, "list", NULL, 0, 0, 5, 1);
  CHECK(check_count("CCB-P1009", 40, 20, kids, 1) == 1);
  // A spacer paints nothing: never clips.
  kids[0] = mk_box(a, "spacer", NULL, 0, 0, 1, 1);
  CHECK(check_count("CCB-P1009", 40, 20, kids, 1) == 0);
  // A container paints no text of its own: never clips, however
  // long its label.
  kids[0] = mk_box(a, "column", "a very long label", 0, 0, 3, 1);
  CHECK(check_count("CCB-P1009", 40, 20, kids, 1) == 0);
  // Zero-sized boxes carry no geometry: a label cannot clip in a
  // box with no width.
  kids[0] = mk_box(a, "text", "a very long label", 0, 0, 0, 0);
  CHECK(check_count("CCB-P1009", 40, 20, kids, 1) == 0);
  ccb_arena_destroy(a);
}

static void test_clip_list_child(void) {
  ccb_arena *a = ccb_arena_create();
  an_box *list = mk_box(a, "list", NULL, 0, 0, 10, 1);
  an_box *kids[1];
  // The widest "• label" row decides: 2 + 9 = 11 > 10. (The child
  // itself is wide enough not to clip on its own.)
  add_child(a, list, mk_box(a, "text", "longlabel", 0, 0, 20, 1));
  kids[0] = list;
  CHECK(check_count("CCB-P1009", 40, 20, kids, 1) == 1);
  ccb_arena_destroy(a);
}

int main(void) {
  test_overlap();
  test_overlap_ancestor();
  test_overlap_cap();
  test_offscreen();
  test_clip();
  test_clip_list_child();
  TEST_MAIN_END();
}
