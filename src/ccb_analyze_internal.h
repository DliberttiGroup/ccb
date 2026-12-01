// ccb_analyze_internal.h: shared internals for the ccb_analyze.c split:
// file-local types, macros, and the helpers called across the split
// files. Not public API: only the split files include this header.
#ifndef CCB_ANALYZE_INTERNAL_H
#define CCB_ANALYZE_INTERNAL_H

#include "ccb_common.h"
#include "ccb_analyze.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_fs.h"
#include "ccb_diag.h"
#include "ccb_json.h"

typedef struct {
  char *name;
  char *value;
} an_res_entry;

typedef struct {
  an_res_entry *items;
  size_t count, cap;
} an_res_table;

typedef void (*an_tag_fn)(void *ctx, const char *text, size_t tag_start,
  size_t tag_end, const char *local, size_t local_len);

typedef struct {
  char ***methods_io;
  char ***ids_io;
  char ***texts_io;
  size_t *n_io;
} an_layout_ctx;

typedef struct {
  ccb_arena *arena;
  const char *package;
  char ***keys_io;
  char ***vals_io;
  size_t *n_io;
} an_graph_ctx;

typedef struct {
  ccb_arena *arena;
  const char *package;
  char ***acts_io;
  size_t *nacts_io;
} an_manifest_ctx;

void an_diag(ccb_diag_list *diags, const char *code,
    const char *message, const char *file, long line);
char *an_normalize_class(const char *package, const char *name);
int an_names_match(const char *package, const char *a, const char *b);
an_screen *an_screen_find(an_analysis *p, const char *target);
int an_manifest_has(an_analysis *p, const char *target);
void an_res_parse_file(ccb_arena *arena, const char *path,
    int is_color, ccb_diag_list *diags, an_res_table *table);
void an_res_collect_refs(ccb_arena *arena, an_box *box,
    an_analysis *p);
void an_res_resolve_labels(ccb_arena *arena, an_box *box,
    an_res_table *strings, ccb_diag_list *diags);
void an_pair_add(ccb_arena *arena, char ***keys_io, char ***vals_io,
    size_t *n_io, char *key, char *val, int first_wins);
void an_xml_scan_tags(const char *text, size_t len, an_tag_fn fn,
    void *ctx);
void an_layout_tag(void *ctx_v, const char *text, size_t tag_start,
    size_t tag_end, const char *local, size_t local_len);
void an_graph_tag(void *ctx_v, const char *text, size_t tag_start,
    size_t tag_end, const char *local, size_t local_len);
void an_manifest_activities(ccb_arena *arena, const char *manifest_path,
    const char *package, char ***acts_io, size_t *nacts_io);
void an_xml_inputs(const char *path, char ***files_io,
    size_t *nfiles_io);
char *an_preview_layout_path(const ccb_config *cfg);
char *an_preview_nav_path(const ccb_config *cfg);
char *an_flow_dir(const ccb_config *cfg);
char *an_values_dir(const ccb_config *cfg);
void an_screen_edge_add(ccb_arena *arena, an_screen *screen,
    char *from, char *target, int unknown, char **args, size_t nargs,
    int *args_named, char *branch);
int an_tree_has_label(an_box *box, const char *label);
void an_reconcile_derived(an_analysis *p, ccb_diag_list *diags);
void an_preview_scan_xml(const ccb_config *cfg, ccb_arena *arena,
    char ***graph_keys_io, char ***graph_vals_io, size_t *ngraph_io,
    char ***onclick_methods_io, char ***onclick_labels_io,
    size_t *nonclick_io, ccb_diag_list *diags);
void an_project_assemble(an_analysis *p, an_screen **screens,
    size_t nscreens, an_pending_edge **pending, size_t npending,
    const char *resources_dir, const char *res_root,
    ccb_diag_list *diags,
    char **graph_vals, size_t ngraph,
    char **manifest_activities, size_t nmanifest_activities,
    const char *package);
int an_preview_applicable(const ccb_config *cfg);
void an_merge_real_screens(ccb_arena *arena,
    an_screen ***screens_io, size_t *nscreens_io,
    an_pending_edge ***pending_io, size_t *npending_io,
    an_screen **real_screens, size_t nreal,
    an_pending_edge **real_pending, size_t nreal_pending,
    const char *launcher, const char *package,
    ccb_diag_list *diags);
ccb_status an_project_load(const ccb_config *cfg,
    ccb_diag_list *diags, an_analysis **out);
void an_project_free(an_analysis *p);
// One R.* / @* reference collector: appends one name to one
// used set (see an_used_add). The table-driven collectors in the
// project and real-code loads share this signature.
typedef void (*an_ref_add_fn)(ccb_arena *arena, an_analysis *p,
    const char *name, size_t nlen);

// Append one name to an arena-owned name set (deduped). The
// shared helper for every collector (labels, R.*, @* in XML) and
// for the defined sets assembly records: one dedup definition,
// all call sites.
void an_name_set_add(ccb_arena *arena, char ***arr_io, size_t *n_io,
    const char *name, size_t nlen);
// Append one string name to the analysis's used set (deduped).
// The shared helper for every collector (labels, R.string,
// @string/ in XML): one dedup definition, three call sites.
void an_used_add(ccb_arena *arena, an_analysis *p, const char *name,
    size_t nlen);
// Same, for the used-layout and used-drawable sets.
void an_used_layout_add(ccb_arena *arena, an_analysis *p,
    const char *name, size_t nlen);
void an_used_drawable_add(ccb_arena *arena, an_analysis *p,
    const char *name, size_t nlen);
// The res root for a config: [paths] res, else the parent of
// [preview] resources, else NULL. Malloc'd, caller frees. The
// single definition of the rule an_collect_resource_refs and
// assembly both use.
char *an_res_root(const ccb_config *cfg);
// Collect "@string/<name>" uses from the manifest and every XML
// file under the res root into the analysis's used set: a string
// referenced only from the manifest (android:label, the canonical
// app_name case), a layout hint, a content description, or a
// nav-graph label is used, not unused. @layout/ and @drawable/
// uses land in their own used sets the same way. Runs before
// assembly, so the used sets are complete when the checks run.
// Both the CLI load path and the LSP server call it.
void an_collect_resource_refs(const ccb_config *cfg,
    ccb_arena *arena, an_analysis *p);
// Move the launcher screen to index 0 when no screen is named
// "Home": the entry rule is Home else screens[0], so the launcher
// is the entry screen. Runs after assembly (graph-only nodes are
// appended there); the caller frees the launcher name. Shared by
// the load path and the LSP server, one definition.
void an_move_launcher_first(an_analysis *p, const char *launcher);
long an_project_diagnose(an_analysis *p);

#endif // CCB_ANALYZE_INTERNAL_H
