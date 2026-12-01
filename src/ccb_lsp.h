// ccb_lsp: `ccb lsp` — JSON-RPC/LSP server over stdio for the
// analysis core.
//
// The server holds the project's logic tree in memory and serves it
// to any LSP client plus the terminal tree client. It never
// evaluates state: the served tree is the static tree plus the
// trace overlay, merged by the same code the loader uses. Runtime
// is a data input.
//
// Incrementality, honestly: flow files are parsed once into
// per-file staging arenas and re-parsed ONLY when that file changes
// (editor didChange, or a disk change seen by the watch snapshot
// diff). A rebuild deep-copies the staging fragments into a fresh
// analysis arena and runs the shared an_project_assemble, so staging
// data is never mutated by checks or overlays. ccb.toml, nav-graph,
// and layout XML are read from disk (unsaved editor changes to them
// take effect on save); resources are re-read on every build. Real
// Kotlin Activities are loaded fresh from disk on every rebuild,
// the same way, so layout warnings (P1003/P1004/P1009) and R.*
// references match the CLI; unsaved editor changes to them take
// effect on save. A bindings or nav/layout change invalidates the
// whole flow cache, because bindings and the graph are flow-parse
// inputs.
//
// Single-threaded, no threads (v1 rule): one loop polls stdin and
// the watch context's inotify wakeup. Disk changes debounce 200ms
// (the watch module's debounce); editor changes rebuild immediately.
//
// Protocol: JSON-RPC over stdio with LSP Content-Length framing.
// Standard methods: initialize, initialized, shutdown, exit,
// textDocument/didOpen, didChange (full sync), didSave, didClose.
// Custom methods: ccb/logicTree (the an_project_json object),
// ccb/screenInfo (one screen object plus its incoming edges),
// ccb/diagnostics (the project's diagnostics array). Push:
// ccb/publishTree, sent after initialize and after every rebuild
// that changes the tree JSON. Unknown methods with an id get
// -32601; unparseable JSON gets -32700 with a null id; requests
// after shutdown get -32600. Exit/EOF without a prior shutdown
// exits 1, with one exits 0.
#ifndef CCB_LSP_H
#define CCB_LSP_H

#include "ccb_analyze.h"

// One cached flow file: the screens + pending edges
// an_flow_parse_full produced for that file alone, in a staging
// arena that lives until the file is re-parsed or removed. Parse
// diagnostics are cached with the file and replayed into every
// build, so unchanged files keep their diagnostics without
// re-parsing. parse_count counts parses (1 after the initial
// parse); tests use it to prove a rebuild re-parsed only the
// changed file. dirty marks an entry for re-parse at the next build.
typedef struct {
  char *path; // malloc'd, owned by the entry
  ccb_arena *arena; // staging arena, owned by the entry
  an_screen **screens;
  size_t nscreens;
  an_pending_edge **pending;
  size_t npending;
  ccb_diag_list diags; // parse diagnostics, owned by the entry
  long parse_count;
  int dirty;
} ccb_lsp_flow_entry;

// The server. Opaque: tests use the accessors below.
typedef struct ccb_lsp_server ccb_lsp_server;

// Open a server for the project at toml_path (absolute path to
// ccb.toml). trace_path selects the trace overlay for the session
// (NULL for none); an unreadable/malformed trace file fails the
// open. Builds the initial project. Returns NULL with *err set
// (malloc'd, caller frees) on failure: analysis not applicable,
// config load failure, trace failure.
ccb_lsp_server *ccb_lsp_open(const char *toml_path,
  const char *trace_path, char **err);
void ccb_lsp_close(ccb_lsp_server *s);

// Current tree JSON (an_project_json over the current project), or
// NULL when no project is loaded. Borrowed: valid until the next
// rebuild or close.
const char *ccb_lsp_tree_json(ccb_lsp_server *s);
// Current project, or NULL. Borrowed, same lifetime as tree_json.
an_analysis *ccb_lsp_project(ccb_lsp_server *s);
// Parse counts for incrementality tests: parses so far for the file
// at path, or -1 when the file has no cache entry.
long ccb_lsp_parse_count(ccb_lsp_server *s, const char *path);

// Rebuild the served project when anything is dirty (file changes,
// open-doc updates, config reloads). Returns 1 when the tree JSON
// changed (caller publishes), 0 when it did not change, -1 when the
// rebuild failed and the last good project was kept.
int ccb_lsp_rebuild(ccb_lsp_server *s);

// Editor document updates (paths are absolute file paths, text is
// the document's full content). Open flow docs override disk
// content for parsing until closed; a didChange/didClose marks the
// file dirty. ccb.toml and nav/layout XML changes take effect on
// save (they are read from disk); resources changes trigger a
// rebuild, which re-reads them from disk. Files that are not
// analysis inputs (not a flow .kt, ccb.toml, nav/layout XML, or
// resources values file) are ignored.
void ccb_lsp_did_open(ccb_lsp_server *s, const char *path,
  const char *text);
void ccb_lsp_did_change(ccb_lsp_server *s, const char *path,
  const char *text);
void ccb_lsp_did_close(ccb_lsp_server *s, const char *path);

// Detect disk changes (watch wakeup + snapshot diff + extra-file
// stats for nav/layout/resources). Marks changed files dirty (disk
// changes debounce; see ccb_lsp_rebuild's caller). Returns 1 when
// anything was marked dirty, 0 when nothing changed.
int ccb_lsp_scan_disk(ccb_lsp_server *s);

// Run the server loop on in_fd/out_fd (normally stdin/stdout):
// JSON-RPC framing, method dispatch, publishTree pushes, and the
// single-threaded loop over input + inotify. Returns the process
// exit code: 0 when shutdown preceded exit/EOF, 1 otherwise.
int ccb_lsp_run(ccb_lsp_server *s, int in_fd, int out_fd);

#endif
