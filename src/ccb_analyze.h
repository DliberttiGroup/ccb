// ccb_analyze: the analysis core kept from preview (see
// docs/post-preview-plan.md §1.1). It statically parses flow files
// and real Kotlin Activities into screens + nav edges, and runs
// diagnostics over them. It never renders anything, never touches
// the terminal, never reads the network. All allocations live in
// one arena owned by the analysis; freeing the analysis destroys
// the arena. The diagnostic list is the one exception: it owns
// malloc'd strings and is freed with ccb_diag_list_free by
// an_project_free.
//
// Diagnostic codes (see docs/diagnostics.md). The CSS/render
// codes (P1001/P1002/P1013/P1014/P1015/P1017/P1018) died with the
// CSS engine and the renderer; P1022 died with scenarios. What
// remains:
//   CCB-P1003 overlapping boxes (warning)
//   CCB-P1004 off-screen element (warning)
//   CCB-P1005 navigation to an unknown screen (error)
//   CCB-P1006 unreachable screen (warning)
//   CCB-P1007 empty screen (warning)
//   CCB-P1008 duplicate screen (error)
//   CCB-P1009 text clipped to its box (warning)
//   CCB-P1010 flow parse error, partial parse kept (warning)
//   CCB-P1011 no screens found (warning)
//   CCB-P1012 unknown Kotlin construct, kept as a generic box (warning)
//   CCB-P1013 unused resource: a string defined in strings.xml,
//     a layout defined in res/layout, or a drawable defined in
//     res/drawable*, referenced nowhere (warning)
//   CCB-P1016 unresolved @string/, @layout/, or @drawable/
//     reference, or a skipped malformed/non-hex resource entry
//     (warning)
//   CCB-P1019 handler found, button not bound (warning, always)
//   CCB-P1020 declared navigation disagrees with a derived edge for
//     the same button; the declared edge stands (warning, always)
//   CCB-P1021 XML onClick button not found in any screen (warning,
//     always)
//   CCB-P1023 trace step does not match the project (warning, always)
//   CCB-P1024 ambiguous function reference (warning, always)
//   CCB-P1025 nav call no parse attributed to an edge (warning, always)
// The post-preview plan's P1010/P1011/P1012 (dead screen, unresolved
// resource, unknown nav target) are NOT these codes: those numbers
// were already taken when the plan was written, so the plan's three
// map to the existing P1006/P1016/P1005 instead (see docs/check.md).
// Only P1013 (unused resource) is a new code in this phase. It
// first covered string resources only; layouts and drawables
// joined it in Phase G (round 2), same code, one check function
// per kind.
//   CCB-P1019 handler found, button not bound (warning, always)
//   CCB-P1020 declared navigation disagrees with a derived edge for
//     the same button; the declared edge stands (warning, always)
//   CCB-P1021 XML onClick button not found in any screen (warning,
//     always)
//   CCB-P1023 trace step does not match the project (warning, always)
//   CCB-P1024 ambiguous function reference (warning, always)
//   CCB-P1025 nav call no parse attributed to an edge (warning, always)
#ifndef CCB_ANALYZE_H
#define CCB_ANALYZE_H

#include "ccb_common.h"
#include "ccb_alloc.h"
#include "ccb_str.h"
#include "ccb_diag.h"
#include "ccb_config.h"

typedef struct an_box an_box;

// Dimension spec sentinels for layout geometry (see
// an_layout_apply_geometry): 0 is wrap_content (the default, what
// memset gives), -1 is match_parent, -2 is a fixed 0dp or an
// unparseable value (no geometry: the checks skip zero-sized
// boxes), and any positive value is a literal dp size.
#define AN_SPEC_WRAP 0
#define AN_SPEC_MATCH (-1)
#define AN_SPEC_ZERO (-2)

// A component box. Children are individually arena-allocated; the
// children array itself may move as it grows, so never hold a pointer
// to an element of it across an append. x/y/w/h are geometry in
// frame cells when a layout pass set them (the flow and real
// parsers leave them 0; the P1003/P1004/P1009 checks skip
// zero-sized boxes, so unlaid-out trees never warn spuriously).
// Real-layout boxes carry their layout_width/height spec plus
// margins here; an_layout_apply_geometry resolves them into x/y/w/h
// against the phone viewport. Flow boxes keep the wrap default, so
// they never gain geometry they do not have.
struct an_box {
  char *type; // lowercase: "screen", "column", "row", "text", "button",
              // "list", "textfield", "image", "box", "spacer", "branch",
              // "branch-entry", or a generic type for unknown constructs
  char *label; // first string argument (text content), NULL when absent
  an_box **children;
  size_t nchildren, capchildren;
  long x, y, w, h;
  long spec_w, spec_h; // AN_SPEC_* or a literal dp size
  long m_left, m_top, m_right, m_bottom; // layout margins, dp
  int is_branch; // true for when/if wrapper nodes
  // Trace pick: a branch entry the applied trace picked (the step's
  // branch). Trace and scenario picks were independent flags; with
  // scenarios gone only the trace flag remains.
  int trace_picked;
};

typedef struct {
  char *from; // enclosing component label (or type when unlabeled)
  char *target; // NULL when the destination is dynamic
  int unknown; // true when the destination could not be resolved statically
  // Arguments after the target, arena-owned. Each entry is the
  // argument's literal text, the raw "name = value" text for a named
  // static argument, or NULL (= unknown: identifier, template,
  // expression, or call). Empty when the nav call has no extra args.
  char **args;
  size_t nargs;
  // Parallel to args: 1 when the entry is a named "name = value"
  // argument (shown as written), 0 for a literal (shown quoted).
  // Internal only: JSON carries args alone, never this array.
  int *args_named;
  // Parallel to args: 1 when that entry was filled by a trace step
  // (positional: step arg k fills edge arg k when that slot was
  // unknown). A slot is filled by at most one source.
  int *args_trace;
  // Set when an applied trace records this edge as taken (a step
  // named this screen and this button).
  int trace_taken;
  // 1 when this edge was derived from a click handler (listener
  // lambda, onClick assignment, or named handler) rather than
  // declared by a nav() call in the flow. The post-load
  // reconciliation in an_project_assemble drops derived edges that
  // a declared edge for the same button duplicates or disagrees
  // with.
  int derived;
  // The branch this edge is conditional on, e.g. "if ready: then"
  // or "when state: is Loaded", or NULL when the nav call is
  // unconditional. A label only, never evaluated. Edges
  // deduplicate on branch too: the same destination under two
  // branches is two edges.
  char *branch;
} an_edge;

// A derived edge from an XML android:onClick handler, collected
// during flow parsing and attached to screens by
// an_project_assemble after every flow file is parsed (the button's
// screen is the one whose component tree contains the bound label).
// Field-for-field the edge the screen will carry, plus the onClick
// method name it came from (used for the CCB-P1021 diagnostic when
// no screen contains the label). All strings are arena-owned.
typedef struct {
  char *method;
  char *from;
  char *target;
  int unknown;
  char **args;
  size_t nargs;
  int *args_named;
  char *branch;
} an_pending_edge;

typedef struct {
  char *name;
  an_box *root; // type "screen"
  an_edge *edges;
  size_t nedges, capedges;
  int reachable; // computed by an_project_diagnose
  // 1 when this screen came from a nav-graph destination with no
  // flow sketch (a node with unknown layout, not an error).
  // Graph-only screens skip the CCB-P1007 empty-screen warning:
  // emptiness is definitional for them, not a finding.
  int graph_only;
} an_screen;

typedef struct {
  ccb_arena *arena;
  an_screen **screens;
  size_t nscreens, capscreens;
  ccb_diag_list diags;
  // [project] package (arena-owned, or NULL when the config has
  // none), used to normalize Android class names before comparison.
  char *package;
  // Manifest activity names, normalized (arena-owned). A nav target
  // matching one of these is known, not a P1005 — but manifest
  // activities are NOT screens: unlike graph destinations, they do
  // not become nodes.
  char **manifest_activities;
  size_t nmanifest_activities;
  // Set when a trace was applied (after load, by the caller).
  // trace_step_count is the number of steps in the trace file,
  // whether or not every step matched.
  int trace_applied;
  long trace_step_count;
  // String resources defined in values/strings.xml (arena-owned
  // names, in file order), recorded at assembly; and string names
  // referenced anywhere the core can see them: component labels
  // ("@string/name", collected at assembly) plus R.string.name
  // uses in Kotlin (collected by the real-code load) plus
  // @string/name uses in the manifest and every res XML file
  // (collected before assembly). The unused check (CCB-P1013) is
  // defined minus used. Layouts and drawables follow the same
  // shape: defined names from res/layout and res/drawable*, used
  // names from R.layout/R.drawable uses in Kotlin plus
  // @layout/@drawable uses in the manifest and every res XML
  // file. The unused checks are defined minus used; the
  // unresolved check (CCB-P1016) is used minus defined.
  char **defined_strings;
  size_t ndefined_strings;
  char **used_strings;
  size_t nused_strings;
  char **defined_layouts;
  size_t ndefined_layouts;
  char **used_layouts;
  size_t nused_layouts;
  char **defined_drawables;
  size_t ndefined_drawables;
  char **used_drawables;
  size_t nused_drawables;
} an_analysis;

// ---------- Facade (src/ccb_analyze.c) ----------
// The contract every consumer builds against. Nothing outside the
// core touches layout XML, flow files, or resource tables directly.

// Load once: screens, nav graph, resources, view trees, boxes.
ccb_status ccb_analyze_project(const ccb_config *cfg,
  ccb_diag_list *diags, an_analysis **out);

// Run every registered check; each check appends to diags. Adding a
// check is one function + one code + one test entry in
// ccb_analyze_checks.c.
ccb_status ccb_analyze_run_checks(const an_analysis *a,
  ccb_diag_list *diags);

// Queries consumers use instead of walking the structures themselves.
const an_screen *ccb_analyze_find_screen(const an_analysis *a,
  const char *name);
int ccb_analyze_screen_is_reachable(const an_analysis *a,
  const an_screen *screen);

// ---------- Kotlin structure parser (ccb_analyze_flow.c) ----------

// One component box (arena-owned) and one child append. Shared by
// the flow parser and the real-code layout builder, so both build
// the same box shape.
an_box *an_box_new(ccb_arena *arena, char *type, char *label);
void an_box_add_child(ccb_arena *arena, an_box *parent, an_box *child);

// Parse flow text into screens appended to *screens_io (arena).
// Top-level `fun Name(` bodies are screens; component calls nest by
// braces; nav("X") / navigateTo("X") calls become edges; when/if
// become branch nodes labeled with their conditions, never evaluated.
// Unknown constructs warn (CCB-P1012) and become generic boxes.
// Always returns CCB_OK; failures surface as diagnostics.
ccb_status an_flow_parse(ccb_arena *arena, const char *text,
  const char *file, ccb_diag_list *diags, an_screen ***screens_io,
  size_t *nscreens_io);
// Slice 1 variant of an_flow_parse: bind_keys/bind_vals are parallel
// arrays (borrowed from the caller, e.g. the config's
// [preview.bindings] table) mapping code identifiers to component
// labels. A NULL/empty binding set means every handler receiver is
// unbound (CCB-P1019). an_flow_parse is this function with no
// bindings.
ccb_status an_flow_parse_bindings(ccb_arena *arena, const char *text,
  const char *file, ccb_diag_list *diags, an_screen ***screens_io,
  size_t *nscreens_io, char **bind_keys, char **bind_vals, size_t nbind);
// Slices 2/3 full variant: additionally, onclick_methods/labels are
// parallel arrays (borrowed) mapping android:onClick method names to
// already-bound component labels — a top-level fun named by an
// onClick method is a handler, not a screen, and its nav calls are
// appended to *pending_io (arena-grown, count in *npending_io) for
// the caller to attach to screens. graph_keys/vals map navigation
// destination ids (e.g. "detail") to screen names for navigate()
// calls inside handler bodies. NULL/empty for any set means that
// input is absent. an_flow_parse_bindings is this function with no
// onClick mapping, no graph, and no pending output.
ccb_status an_flow_parse_full(ccb_arena *arena, const char *text,
  const char *file, ccb_diag_list *diags, an_screen ***screens_io,
  size_t *nscreens_io, char **bind_keys, char **bind_vals, size_t nbind,
  char **onclick_methods, char **onclick_labels, size_t nonclick,
  char **graph_keys, char **graph_vals, size_t ngraph,
  an_pending_edge ***pending_io, size_t *npending_io);
// Whole-project function index. An index records every top-level
// fun name and the flow file holding it, over borrowed (label, text)
// pairs — the texts must outlive every parse that uses the index.
// an_flow_parse_indexed is an_flow_parse_full with an index: a
// click-handler method reference or a helper call that names a fun
// in another file resolves through the index when the name is unique
// across files; an ambiguous name (same fun in two files) records
// nothing and warns CCB-P1024. A NULL index behaves exactly like
// an_flow_parse_full. The index owns only its fun table; labels and
// texts stay borrowed and are never freed here.
typedef struct an_fun_index an_fun_index;
an_fun_index *an_fun_index_build(ccb_arena *arena, char **labels,
  char **texts, size_t nfiles);
void an_fun_index_free(an_fun_index *index);
// Warn CCB-P1025 for every nav call in the index files that no
// parse attributed to an edge (nested block, skipped statement, or
// helper never scanned from a button). Runs after all files are
// parsed, before the index is freed; a NULL index or diag list is
// a no-op.
void an_sweep_unattributed_navs(an_fun_index *index,
  ccb_diag_list *diags);
ccb_status an_flow_parse_indexed(ccb_arena *arena, const char *text,
  const char *file, ccb_diag_list *diags, an_screen ***screens_io,
  size_t *nscreens_io, char **bind_keys, char **bind_vals, size_t nbind,
  char **onclick_methods, char **onclick_labels, size_t nonclick,
  char **graph_keys, char **graph_vals, size_t ngraph,
  an_pending_edge ***pending_io, size_t *npending_io,
  an_fun_index *index);

// Render one edge's argument list into out, in tree format:
// "(...)" with literals quoted, named args as written, unknown args
// as "unknown"; nothing at all when the edge has no arguments.
void an_render_edge_args(ccb_str *out, const an_edge *e);

// Logic tree for the whole project: one block per screen, edges with
// their source labels, branch annotations, reachability marks.
// Format (exact, golden-tested). Edges with arguments show them in
// parens after the target: literals quoted, unknown args as
// "unknown", named args as written (name = value):
//   Home (entry)
//     -> Detail via "Open note"
//     -> Detail("note-42", unknown) via "Open note"
//     -> Detail via "Open note" [if ready: then]
//     -> unknown via "More"
//   Detail
//     branches: when state [is Loading, is Loaded, else]
//     -> Home via "Back"
void an_render_logic_tree(ccb_str *out, an_analysis *p);

// ---------- Orchestration (ccb_analyze_project.c) ----------

// Load a project: read every *.kt under cfg->preview_flow (sorted,
// deterministic) plus the real Kotlin Activities, merge, and
// diagnose the nav graph. Flow parsing uses cfg's
// [preview.bindings] table, and after all flow files are parsed
// the declared-beats-derived reconciliation drops derived edges
// that a declared edge for the same button duplicates or disagrees
// with (CCB-P1020 on disagreement). Returns CCB_ERR_CONFIG when
// the config has no usable [preview] section; that case is the
// caller's "analysis not applicable" path, not a failure. When
// diags is non-NULL, load parses into it and, on success,
// ownership of its contents transfers to the analysis (the caller's
// list is left empty and must not be freed again); on
// CCB_ERR_CONFIG the caller keeps ownership. When diags is NULL the
// analysis uses its own list. No SDK/toolchain is ever consulted.
ccb_status an_project_load(const ccb_config *cfg,
  ccb_diag_list *diags, an_analysis **out);
void an_project_free(an_analysis *p);

// Error classification for one diagnostic code: CCB-P1005 and
// CCB-P1008 are always errors; everything else is a warning. This
// is the single definition of the rule that an_project_diagnose
// counts with; keep the two in sync.
int an_diag_is_error(const char *code);
// Run the diagnostics pass: missing-target (error),
// duplicate-screen (error), unreachable (warning), empty-screen
// (warning), and no-screens (warning) diagnostics, and mark each
// screen reachable. Returns the number of errors. The layout
// checks (P1003/P1004/P1009) run separately via
// ccb_analyze_run_checks, not here.
long an_project_diagnose(an_analysis *p);

// Assemble an analysis from pre-parsed inputs: attach pending
// onClick edges, reconcile declared-beats-derived edges, resolve
// @string resources, record the defined resource sets (strings
// from resources_dir/strings.xml, layouts and drawables from
// res_root, or none when res_root is NULL), adopt the diag list,
// and record the defined/used string sets for the checks. The
// checks themselves
// run separately via ccb_analyze_run_checks (the load path calls
// it right after assembly, the LSP server likewise), never here —
// one runner, no double emission. Parse diagnostics for flow files
// are the caller's job (pushed before this call, in file order). an_project_load is
// this function over freshly parsed inputs; the LSP server calls
// it over cached per-file parses, so both paths share one assembly
// definition and one output shape. The analysis shell (arena) is
// already initialized; this function fills screens, diags, and
// checks. Does not diagnose (an_project_diagnose) and does not
// apply a trace — both stay caller steps, as in the CLI.
// Assembly also appends one node per nav-graph destination with
// no matching flow screen (graph_vals, normalized at scan time;
// matched with an_names_match, so a destination spelling like
// DetailActivity never duplicates a Detail screen), and records
// the package + manifest activities on the analysis for
// an_project_diagnose.
void an_project_assemble(an_analysis *p, an_screen **screens,
  size_t nscreens, an_pending_edge **pending, size_t npending,
  const char *resources_dir, const char *res_root,
  ccb_diag_list *diags,
  char **graph_vals, size_t ngraph, char **manifest_activities,
  size_t nmanifest_activities, const char *package);

// Scan the nav-graph and layout XML inputs for a config: the graph
// id -> screen name map and the onClick method -> bound label map
// (resolved through [preview.bindings]). The returned arrays are
// arena-grown; the scan's temporary string arrays are freed before
// return. A layout button with no binding warns (CCB-P1019) into
// diags, exactly as in an_project_load, which calls this before
// flow parsing. The LSP server reuses it on every rebuild
// (re-scanning only when the XML inputs change) so both paths share
// one scan definition.
void an_preview_scan_xml(const ccb_config *cfg, ccb_arena *arena,
  char ***graph_keys_io, char ***graph_vals_io, size_t *ngraph_io,
  char ***onclick_methods_io, char ***onclick_labels_io,
  size_t *nonclick_io, ccb_diag_list *diags);

// Location of the layout/nav-graph inputs: [preview] layout /
// nav_graph when set, else the first EXISTING directory among
// <paths res>/layout or navigation and <resources>/layout or
// navigation, else NULL. [paths] res is preferred: the build
// already knows the res root, and [preview] resources is
// documented as the values directory, whose /layout never exists —
// so a values-dir resources must fall through to res instead of
// shadowing it with an empty input set. Malloc'd, caller frees.
// Shared with the LSP server, which watches the same inputs.
char *an_preview_layout_path(const ccb_config *cfg);
char *an_preview_nav_path(const ccb_config *cfg);
// The Kotlin source dir for a config: [paths] kotlin, else [paths]
// java, else the kotlin/java dir next to the manifest. Malloc'd,
// or NULL when no candidate exists on disk.
char *an_real_kotlin_dir(const ccb_config *cfg);
// True when analysis applies to a config: a [preview] section with
// flow or real Kotlin sources to read. A [preview] section with
// neither is "analysis not applicable". The single definition
// shared by the loader and the LSP server.
int an_preview_applicable(const ccb_config *cfg);
// Parse the app's own Activities into screens, appended to
// *screens_io (pending android:onClick edges appended to
// *pending_io), reusing the flow parser over synthesized flow
// text (see ccb_analyze_real.c). graph_keys/vals and
// onclick_methods/labels are the scan_xml outputs, borrowed.
// The launcher screen name (stripped, e.g. "Main") is returned in
// *launcher_io (malloc'd, or NULL when the manifest names no
// launcher; the caller frees it). Always returns CCB_OK: an absent
// Kotlin dir or unreadable sources simply yield no screens, never
// an error.
ccb_status an_real_load(const ccb_config *cfg, ccb_arena *arena,
  ccb_diag_list *diags, char **graph_keys, char **graph_vals,
  size_t ngraph, char **onclick_methods, char **onclick_labels,
  size_t nonclick, an_screen ***screens_io, size_t *nscreens_io,
  an_pending_edge ***pending_io, size_t *npending_io,
  char **launcher_io, an_analysis *p);
// Normalize an Android class name for comparison: strip a leading
// '.', strip the project package prefix + '.', then take the
// simple name (after the last '.'). So ".DetailActivity",
// "com.example.DetailActivity", and "DetailActivity" all normalize
// to "DetailActivity". Malloc'd; NULL in gives NULL out. A NULL
// package only skips the prefix strip.
char *an_normalize_class(const char *package, const char *name);
// True when two names denote the same screen: equal after
// normalization, or equal after stripping one trailing "Activity"
// or "Fragment" from exactly one side (DetailActivity matches
// Detail, and Detail matches DetailActivity; DetailActivity does
// NOT match DetailFragment). Deterministic; anything else does
// not match, never a guess.
int an_names_match(const char *package, const char *a, const char *b);
// Find a screen by target name using an_names_match, preferring an
// exact normalized match over a suffix match, or NULL when no
// screen matches. The analysis's package (when set) drives
// normalization; a NULL package degrades to leading-dot + simple
// name only.
an_screen *an_screen_find(an_analysis *p, const char *target);
// Collect normalized activity names from the manifest at path
// (android:name on <activity> elements), or none when the path is
// NULL or the file is missing/unreadable. Arena-owned strings;
// the arrays themselves are arena-grown. A malformed manifest
// yields whatever tags scan cleanly, never an error: analysis must
// not fail on a manifest it cannot fully read.
void an_manifest_activities(ccb_arena *arena, const char *manifest_path,
  const char *package, char ***acts_io, size_t *nacts_io);

// ---------- Checks (ccb_analyze_checks.c) ----------
// The layout checks, extracted from the deleted CSS engine. They
// run on laid-out boxes: overlap (P1003) between
// non-ancestor-related boxes, off-screen (P1004) past the root
// box's bounds, clip (P1009) when a rendered label is wider than
// its box. Zero-sized boxes are skipped, so trees with no geometry
// (flow/real parses, before any layout) never warn spuriously.
// Each code is capped at 10 diagnostics per screen, as before.
// The unused-string check (P1013) runs on the analysis's
// defined/used string sets (see an_analysis); it is capped at 10
// diagnostics per project. The unused-layout and unused-drawable
// checks are the same shape over their own sets (same code,
// same cap, one function per kind). The unresolved-resource check
// (P1016) runs the other direction: a used layout or drawable
// name with no defined entry warns, capped at 10 per kind per
// project. ccb_analyze_run_checks runs all of
// them; the load path calls it after assembly, so checks run once.
void an_check_screen_boxes(const an_analysis *a, an_screen *screen,
  ccb_diag_list *diags);
void an_check_unused_strings(const an_analysis *a,
  ccb_diag_list *diags);
void an_check_unused_layouts(const an_analysis *a,
  ccb_diag_list *diags);
void an_check_unused_drawables(const an_analysis *a,
  ccb_diag_list *diags);
void an_check_unresolved_resources(const an_analysis *a,
  ccb_diag_list *diags);
// Rendered width of a leaf box's painted text in cells (the clip
// model's measure, shared with the real-layout geometry pass so
// wrap_content sizes and clip widths never drift apart), or -1
// when the box paints no text.
long an_box_rendered_width(const an_box *box);
// Display width of a string in cells (2 for wide CJK/emoji
// ranges, 1 otherwise), shared with the geometry pass.
long an_text_display_width(const char *s);

// ---------- JSON (ccb_analyze_json.c) ----------
// JSON form of the analysis: one object, no trailing newline,
// deterministic (stable order, no timestamps):
// {"event":"analyze","version":1,"screens":[{"name":...,
// "entry":bool,"reachable":bool,"edges":[{"from":...,"target":...|
// null,"unknown":bool,"args":[...],"branch":...|null}],
// "branches":[{"label":...,"entries":[...]}]}],"diagnostics":
// [{"code":...,"phase":...,"message":...,"file":...|null,"line":...}],
// "trace":{"steps":N}} (trace only when one was applied).
// Boxes are not emitted: there is no layout geometry to report
// anymore. The LSP server and the tree client consume this shape.
void an_project_json(ccb_str *out, an_analysis *p);
// JSON for one screen object, exactly as it appears in the
// "screens" array above. Used by the LSP server's ccb/screenInfo,
// so the screen object never drifts from the project JSON shape.
void an_project_json_screen(ccb_str *out, an_analysis *p,
  an_screen *screen);

#endif
