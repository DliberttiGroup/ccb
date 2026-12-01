// ccb_analyze_real_internal.h: shared internals for the ccb_analyze_real.c split:
// file-local types, macros, and the helpers called across the split
// files. Not public API: only the split files include this header.
#ifndef CCB_ANALYZE_REAL_INTERNAL_H
#define CCB_ANALYZE_REAL_INTERNAL_H

#include "ccb_common.h"
#include "ccb_analyze.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_diag.h"
#include <ctype.h>

typedef struct {
  char *name;
  char *value;
} an_str_entry;

typedef struct {
  an_str_entry *items;
  size_t n, cap;
} an_strings;

typedef struct {
  char *id; // view id, e.g. note1_button
  char *label; // resolved label (or the id when no android:text)
  char *method; // android:onClick method, or NULL
} an_button;

typedef struct {
  char *name; // layout name, e.g. activity_main
  char *path; // first file found with that name (malloc'd)
  an_button *buttons;
  size_t nbuttons, capbuttons;
} an_layout;

#define AN_WIRE_MAX_DEPTH 32

typedef struct {
  const char *text;
  size_t len;
  size_t pos;
  ccb_arena *arena;
} an_wire_cursor;

typedef struct {
  char *name; // member fun name
  char *params; // raw parameter list text (may be "")
  size_t brace, close; // body brace range in the file text
  long line;
} an_fun;

typedef struct {
  char *id; // literal view id
  char *method; // ::method name, or NULL for a lambda
  size_t body_start, body_end; // lambda body range, or 0 when a method ref
  long line;
  int is_onclick_prop; // `.onClick = ...` instead of setOnClickListener
} an_listener;

typedef struct {
  char *cls; // class name as written
  char *screen; // stripped screen name
  char *layout; // layout name, or NULL
  const char *file; // borrowed .kt path
  const char *text; // borrowed file text
  size_t text_len;
  size_t class_brace, class_close;
  size_t oncreate_brace, oncreate_close; // (size_t)-1 when absent
  an_fun *funs;
  size_t nfuns, capfuns;
  an_listener *listeners;
  size_t nlisteners, caplisteners;
  // [start, end) ranges of consumed findViewById attachments, so a
  // later scan can tell an unrecognized setOnClickListener apart.
  size_t *consumed_starts, *consumed_ends;
  size_t nconsumed, capconsumed;
} an_activity;

typedef struct {
  char *var;
  char *cls;
} an_intent_var;

int an_is_id_start(char c);
int an_is_id_char(char c);
long an_line_of(const char *text, size_t off);
size_t an_skip_ws(const char *s, size_t len, size_t i);
size_t an_skip_raw_string(const char *s, size_t len, size_t i);
size_t an_skip_quoted(const char *s, size_t len, size_t i);
size_t an_skip_block_comment(const char *s, size_t len,
    size_t i);
size_t an_match(const char *s, size_t len, size_t open, char oc,
    char cc);
int an_at_word(const char *s, size_t len, size_t off,
    const char *word);
size_t an_find_word(const char *s, size_t len, size_t from,
    const char *word);
size_t an_ident_end(const char *s, size_t len, size_t i);
void an_diag(ccb_diag_list *diags, const char *code,
    const char *message, const char *file, long line);
const char *an_strings_find(an_strings *t, const char *name);
void an_strings_parse_file(an_strings *t, const char *path);
an_layout *an_layout_find(an_layout **layouts, size_t nlayouts,
    const char *name);
void an_scan_layout_file(const char *text, size_t len,
    const char *layout_name, const char *layout_path,
    an_layout ***layouts_io, size_t *nlayouts_io,
    an_strings *strings);
an_box *an_layout_wireframe(ccb_arena *arena,
    const char *layout_path);
void an_wire_resolve_labels(ccb_arena *arena, an_box *box,
    an_strings *strings);
void an_layout_apply_geometry(an_box *root, long viewport_w,
    long viewport_h);
char *an_strip_suffix(const char *name);
char *an_transform_body(const char *body, size_t len);
int an_body_has_nav_direct(an_activity *a, size_t start,
    size_t end);
int an_body_has_nav(an_activity *a, size_t start, size_t end);
void an_activity_collect_funs(an_activity *a);
void an_warn_unresolved_listeners(an_activity *a,
    ccb_diag_list *diags);
char **an_emitted_funs(an_activity *a, char **onclick_methods,
    size_t nonclick, ccb_diag_list *diags, size_t *nemitted_io);
char *an_synth_activity(an_activity *a, an_layout *layout,
    char **emitted, size_t nemitted);
void an_activity_free(an_activity *a);
void an_extract_activities(const char *file, const char *text,
    an_activity **acts_io, size_t *nacts_io);

#endif // CCB_ANALYZE_REAL_INTERNAL_H
