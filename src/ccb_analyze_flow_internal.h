// ccb_analyze_flow_internal.h: shared internals for the ccb_analyze_flow.c split:
// file-local types, macros, and the helpers called across the split
// files. Not public API: only the split files include this header.
#ifndef CCB_ANALYZE_FLOW_INTERNAL_H
#define CCB_ANALYZE_FLOW_INTERNAL_H

#include "ccb_common.h"
#include "ccb_analyze.h"
#include <ctype.h>

#define AN_MAX_DEPTH 128

typedef enum {
  AN_TK_IDENT,
  AN_TK_STRING,
  AN_TK_NUMBER,
  AN_TK_SYM,
  AN_TK_ARROW
} an_tk_kind;

typedef struct {
  an_tk_kind kind;
  size_t start, end; // offsets into the source text
  long line;
  char *text; // arena string for identifiers and string literals, else NULL
  char sym; // for AN_TK_SYM
} an_token;

typedef struct {
  ccb_arena *arena;
  const char *text;
  size_t text_len;
  const char *file;
  ccb_diag_list *diags;
  an_screen ***screens_io;
  size_t *nscreens_io;
  an_token *toks;
  size_t ntoks, captoks;
  size_t pos;
  an_box **stack; // transient, xmalloc'd; boxes themselves are arena-owned
  size_t nstack, capstack;
  an_screen *screen; // screen currently being parsed, NULL at top level
  int diag_emitted; // a CCB-P1010 diagnostic was already emitted for this file
  int unterminated_string;
  char **warned; // generic names already warned about, this file
  size_t nwarned, capwarned;
  long depth; // recursion guard for nested blocks
  // Slice 1 bindings (borrowed from the caller, never owned here).
  char **bind_keys;
  char **bind_vals;
  size_t nbind;
  // Slice 1 pre-pass: every top-level fun in this file (name +
  // brace-token range of its body), and the subset referenced via
  // setOnClickListener(::name) from a screen body. Handler funs are
  // not screens; their bodies are scanned only when referenced.
  // Names point at token text (arena); the arrays are xmalloc'd
  // and freed at the end of an_flow_parse.
  char **fun_names;
  size_t *fun_braces, *fun_closes;
  size_t nfuns, capfuns;
  char **handler_names;
  size_t nhandlers, caphandlers;
  // CCB-P1019 dedup: (screen, receiver) pairs already warned about,
  // this file. Strings are arena-owned; arrays are xmalloc'd.
  char **unbound_screens, **unbound_receivers;
  size_t nunbound, capunbound;
  // Slice 3 inputs (borrowed from the caller, never owned here).
  // onclick_methods/labels: android:onClick method name -> bound
  // component label (already resolved through the layout's own
  // android:text by the caller). graph_keys/vals: navigation
  // destination id -> screen name, from the nav-graph file(s).
  char **onclick_methods, **onclick_labels;
  size_t nonclick;
  char **graph_keys, **graph_vals;
  size_t ngraph;
  // Slice 3 output: onClick edges pending screen attachment, grown
  // in the caller's arena (NULL when the caller wants none).
  an_pending_edge ***pending_io;
  size_t *npending_io;
  // Chunk B: whole-project function index (borrowed, NULL means
  // per-file behavior). Cross-file method references and helper
  // calls resolve through it; see an_fun_index in ccb_analyze.h.
  an_fun_index *index;
  // Chunk B: helper-follow depth. 0 while scanning a handler body
  // (helper calls are followed one level); 1 while scanning a
  // followed helper's body (calls inside it are NOT followed, so
  // every helper chain terminates).
  int helper_depth;
  // Chunk B: local `val`/`var` bindings in the current screen fun
  // body: `val NAME = ::HANDLER` statements, in order. Reset at
  // each new screen fun. Names and targets point at token text
  // (arena); the arrays are xmalloc'd and freed at the end of the
  // parse. Only the plain shape is recorded; a typed form
  // (`val h: Handler = ::onClick`) is not, and keeps the old
  // behavior (no edge, no warning).
  char **val_names, **val_targets;
  size_t nvals, capvals;
} an_parser;

struct an_fun_index {
  ccb_arena *arena;
  char **labels; // borrowed, never freed here
  char **texts; // borrowed, never freed here
  size_t nfiles;
  char **fun_names; // arena-owned (token text)
  size_t *fun_files; // xmalloc'd, freed by an_fun_index_free
  size_t nfuns, capfuns;
  // CCB-P1024 dedup: (referencing file label, name) pairs already
  // warned about, arena-grown.
  char **warned_files, **warned_names;
  size_t nwarned, capwarned;
  // Chunk C: attributed nav call sites, (file index, token start
  // offset) pairs, xmalloc'd. A parse marks a site when it consumes
  // a nav call as an edge; the post-parse sweep warns for every
  // other nav call in the index files, so no nav stays silent.
  size_t *nav_files, *nav_starts;
  size_t nnav, capnav;
};

typedef struct {
  an_parser q;
} an_cand_file;

typedef struct {
  size_t *files;
  char **names;
  size_t n, cap;
} an_cand_pairs;

void an_flow_diag(an_parser *p, const char *code, const char *message, long line);
void an_broken(an_parser *p, long line);
long an_cur_line(an_parser *p);
int an_is_ident(const an_token *t, const char *name);
int an_is_sym(const an_token *t, char c);
int an_at_ident(an_parser *p, const char *name);
int an_at_sym(an_parser *p, char c);
int an_is_known(const char *name);
char *an_lower_arena(ccb_arena *arena, const char *s);
char *an_trim_arena(ccb_arena *arena, const char *text, size_t start, size_t end);
an_box *an_box_new(ccb_arena *arena, char *type, char *label);
void an_box_add_child(ccb_arena *arena, an_box *parent, an_box *child);
void an_screen_add(ccb_arena *arena, an_screen ***screens_io,
    size_t *nscreens_io, an_screen *screen);
void an_edge_add(an_parser *p, char *from, char *target, int unknown,
    char **args, size_t nargs, int *args_named, int derived, char *branch);
void an_stack_push(an_parser *p, an_box *box);
void an_stack_pop(an_parser *p);
size_t an_match_paren(an_parser *p, size_t idx);
size_t an_match_brace(an_parser *p, size_t idx);
size_t an_skip_paren(an_parser *p, size_t i, size_t end);
size_t an_skip_brace(an_parser *p, size_t i, size_t end);
size_t an_find_arrow(an_parser *p, size_t start, size_t end);
char *an_paren_text(an_parser *p, size_t idx);
void an_tokenize(an_parser *p);
char *an_arg_classify(an_parser *p, size_t start, size_t end,
    int *named_out);
size_t an_nav_parse(an_parser *p, size_t idx, char **target_out,
    int *unknown_out, char ***args_out, size_t *nargs_out,
    int **args_named_out);
size_t an_nav_at(an_parser *p, size_t idx);
int an_is_nav(an_parser *p, size_t idx);
void an_scan_navs(an_parser *p, size_t start, size_t end);
const char *an_binding_label(an_parser *p, const char *receiver);
void an_val_record(an_parser *p, char *name, char *target);
char *an_val_lookup(an_parser *p, const char *name);
int an_is_handler(an_parser *p, const char *name);
void an_handler_add(an_parser *p, char *name);
void an_collect_funs(an_parser *p);
void an_collect_handlers(an_parser *p);
int an_handler_range(an_parser *p, const char *name, size_t *start_out,
    size_t *end_out);
void an_index_mark_nav(an_fun_index *index, const char *file,
    size_t start);
void an_mark_range_navs(an_parser *p, size_t start, size_t end);
void an_mark_foreign_navs(an_parser *p, size_t file_idx,
    const char *name);
void an_nav_arg_push(an_parser *p, char ***args, size_t *nargs,
    int **args_named, char *arg, int named);
void an_scan_if(an_parser *p, size_t *i_io, size_t end,
    char *from_label, char *outer, int is_else_if);
void an_scan_when(an_parser *p, size_t *i_io, size_t end,
    char *from_label, char *outer);
size_t an_try_helper_call(an_parser *p, size_t i, size_t end,
    char *from_label, char *branch);
void an_scan_handler_branch(an_parser *p, size_t start, size_t end,
    char *from_label, char *branch);
void an_scan_foreign_body(an_parser *p, size_t file_idx,
    const char *name, char *from_label, char *branch, int helper_depth);
void an_handle_body(an_parser *p, const char *receiver, size_t start,
    size_t end);
void an_parse_statement(an_parser *p, an_box *parent);
void an_parse_block(an_parser *p, an_box *parent);
char *an_branch_label(an_parser *p, const char *keyword, const char *cond);
void an_parse_branch(an_parser *p, an_box *parent);

#endif // CCB_ANALYZE_FLOW_INTERNAL_H
