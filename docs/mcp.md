# MCP server (`ccb mcp`)

[Docs index](index.md)

*ccb-mcp*

`ccb mcp` serves the build to LLM agents over stdio. JSON-RPC 2.0
with the same Content-Length framing as [`ccb lsp`](json-protocol.md)
(there is no LSP here: the methods are MCP's). No daemon, no
network, single-threaded: one request runs to completion before the
next is read.

## Start

Run it in a project directory:

```sh
ccb mcp
```

`initialize` takes the project root as `rootUri` (or the first
workspace folder, or `rootPath`), like the LSP server. A rootUri
holding a loadable `ccb.toml` re-roots the server; anything else
keeps the discovered project. The server reloads `ccb.toml` on
every tool call, so edits land on the next call.

## Methods

| Method | Result |
| ------ | ------ |
| `initialize` | `{"protocolVersion":"2024-11-05","capabilities":{"tools":{}},"serverInfo":{"name":"ccb mcp","version":"0.1.0"}}` |
| `tools/list` | The five tools, each with `name`, `description`, `inputSchema` |
| `tools/call` | `{"content":[{"type":"text","text":"..."}],"isError":false}` |
| `shutdown` | `null` (requests after it get `-32600`) |
| `exit` (notification) | Ends the server: exit 0 after shutdown, 1 otherwise |

Error codes: `-32700` unparseable JSON (null id), `-32601`
unknown method, `-32602` invalid params (including an unknown
tool or task name), `-32600` request after shutdown. Tool
execution failures are results with `"isError":true`, not
JSON-RPC errors.

## Tools

One tool per existing capability. No new logic, only exposure.
Each tool's `text` is one JSON object (or, for dry-run, one JSON
object holding the commands).

| Tool | Arguments | Returns |
| ---- | --------- | ------- |
| `build` | `aab?`, `dry_run?`, `explain?` | The `build_done` object; on a failed build, the `build_summary` object with `isError:true` |
| `check` | — | `{"ok":bool,"applicable":bool,"diagnostics":[...]}` |
| `explain` | `aab?`, `task?`, `file?` | The plan, one task, or the affected tasks |
| `deps` | — | `{"entries":[{"coordinate","packaging","path","sha256"}],"aars":N,"jars":N}` |
| `profile` | `aab?` | `{"total_ms":N,"tasks":[{"id","state","duration_ms","skipped","skip_reason","share"}]}`, slowest first |

Details, one per tool:

- `build` spawns this executable as a child (`ccb --json build`)
  in the project directory and captures its output, so the child
  never writes to the MCP channel. `dry_run` returns
  `{"dry_run":true,"commands":[...]}` and executes nothing.
  `explain` returns the `build_plan` object. `dry_run` and
  `explain` together are `-32602`.
- `check` runs the analysis core (`ccb_analyze_project` +
  `an_project_diagnose`) and returns its diagnostics — the same
  objects the LSP publishes, same codes, same order. It does not
  validate the toolchain: use [`ccb check`](check.md) for that.
  A project with neither a `flow/` directory nor real Kotlin sources returns
  `"applicable":false` with an empty diagnostics array.
- `explain` answers from the task graph, no toolchain needed.
  No arguments returns the `build_plan` object (as in
  `ccb graph --json`). `task` returns one task with `deps`,
  `inputs`, `outputs`, and `dependents`. `file` returns the
  `affected` object: the tasks a changed input invalidates (as in
  `ccb graph --affected`). `task` and `file` together are `-32602`.
- `deps` resolves `[deps] maven` cache-only (prefetch off,
  readonly on), the same call `ccb check` makes. An unprefetched
  artifact fails with `isError:true` and the `CCB-E3021`
  diagnostic. A project with no Maven coordinates returns empty
  `entries`.
- `profile` runs a real build (same child as `build`), then
  shapes its `tasks` array: sorted by `duration_ms` descending
  (never-run tasks last, ties by id), each with `share` of
  `total_ms`. `share` is `0` when the total is `0`.

## Limits

- Single-threaded: a `build` or `profile` call blocks the server
  until the child build finishes. There is no timeout and no
  cancellation.
- `build` and `profile` need a working toolchain; without one
  they return `isError:true` with the child's diagnostics.
- `profile` runs a real build every call. Do not call it to
  inspect a past build: there is no stored summary to read.
- The server never prints to stdout except framed responses.
  Diagnostics from a child build arrive inside the tool result,
  never on the channel.

## Tests

`tests/test_mcp.c` (`fast;analyze`): profile shaping and
build-result extraction as unit tests; socket sessions for
initialize, tools/list, check (diagnostics byte-equal in count
and codes to the load path on the check-demo fixture), explain,
deps (empty and unprefetched), error codes, shutdown/exit, and
EOF. The build tool's dry-run/explain calls run only with a
toolchain present and skip otherwise. Profile over the socket
needs a real build, so it is covered by the unit tests only.
