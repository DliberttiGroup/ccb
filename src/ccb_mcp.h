// ccb_mcp: `ccb mcp` — MCP server over stdio for LLMs.
//
// JSON-RPC 2.0 with the same Content-Length framing as `ccb lsp`
// (see ccb_lsp_rpc.c). No daemon, no network, single-threaded: one
// request runs to completion before the next is read. The server
// holds no project state; every tool call reloads ccb.toml, so
// edits on disk take effect on the next call.
//
// Methods: initialize, tools/list, tools/call, shutdown, exit.
// Tool execution failures are MCP results with "isError":true, not
// JSON-RPC errors; only malformed requests get -32602, unknown
// methods -32601, unparseable JSON -32700, requests after shutdown
// -32600. EOF without shutdown exits 1, shutdown + exit exits 0.
//
// Tools, one per existing capability (no new logic, only exposure):
//   build    runs `ccb build` in a child and returns its build_done
//            (or build_summary on failure) object
//   check    runs the analysis core and returns its diagnostics
//   explain  answers from the task graph: the plan, one task, or
//            the tasks a changed file invalidates
//   deps     resolves [deps] maven from the cache and returns the
//            resolved entries
//   profile  runs a build and returns per-task durations + shares
// The build/profile child is this executable (via /proc/self/exe),
// so the tools run the exact CLI, and its stdout never touches the
// MCP channel: ccb_proc_run captures it.
#ifndef CCB_MCP_H
#define CCB_MCP_H

#include "ccb_common.h"

// The server. Opaque: tests open one per project.
typedef struct ccb_mcp_server ccb_mcp_server;

// Open a server for the project at toml_path (absolute path to
// ccb.toml). Validates the config by loading it once; returns NULL
// with *err set (malloc'd, caller frees) on failure. Unlike the
// LSP server, a project without a [preview] section still opens:
// only the check tool needs analysis.
ccb_mcp_server *ccb_mcp_open(const char *toml_path, char **err);
void ccb_mcp_close(ccb_mcp_server *s);

// Test seam: the ccb binary the build/profile tools spawn. NULL
// restores the default (this executable, via /proc/self/exe).
// Borrowed: the caller keeps it alive while the server runs.
void ccb_mcp_set_ccb_path(ccb_mcp_server *s, const char *path);

// Run the server loop on in_fd/out_fd (normally stdin/stdout).
// Returns the process exit code: 0 when shutdown preceded
// exit/EOF, 1 otherwise.
int ccb_mcp_run(ccb_mcp_server *s, int in_fd, int out_fd);

// Profile shaping, pure and testable: build_json is one
// build_done / build_summary object (as text); returns a malloc'd
// profile object, or NULL with *err set (malloc'd, caller frees)
// when the input has no usable tasks array. Tasks sort by
// duration_ms descending (never-run tasks last, ties by id);
// share is duration_ms / total_ms, 0 when the total is 0.
char *ccb_mcp_profile_json(const char *build_json, char **err);

// Build-result extraction, pure and testable: the last JSONL line
// in child_stdout whose event is build_done or build_summary, as a
// malloc'd line without its newline, or NULL when there is none.
char *ccb_mcp_last_build_result(const char *child_stdout);

#endif
