# `ccb tui`

[Docs index](index.md)

*ccb-panel*

`ccb tui` opens the live logic-tree panel for the current project.
Bare `ccb` keeps printing usage — the panel is `ccb tui`, not bare
`ccb`.

## What it shows

One screen list, one detail pane, diagnostics inline:

- Screens in project order, with the entry screen marked.
- The selected screen's outgoing edges (button, target, arguments,
  branch), incoming edges, and branch picks.
- Diagnostics from the analysis core, inline under the tree.
- A trace overlay, when `--trace` is given: which edges the trace
  took, and which branch entries it picked.

Editing a flow file, layout, or `ccb.toml` re-publishes the tree
and the view updates under the cursor. The selection follows the
selected screen's name when it still exists, else clamps to the
previous index.

## Keys

| Key | Action |
| ---- | ---- |
| `j` / down arrow | Move selection down (clamps) |
| `k` / up arrow | Move selection up (clamps) |
| `q` or Ctrl-C | Quit, restore the terminal |
| Anything else | Ignored |

No mouse in v1. No build, check, or watch action from the panel:
run those on the command line; the tree re-publishes when the
project changes.

## Flags

| Flag | Meaning |
| ---- | ---- |
| `--trace FILE` | Apply the trace overlay (same file `ccb lsp` takes) |
| `--screen NAME` | Select this screen at open |
| `--config PATH` | Use this `ccb.toml` instead of upward search |

## Exit codes

| Situation | Exit |
| ---- | ---- |
| Clean quit (`q`, Ctrl-C, stdin EOF) | 0 |
| `--screen` names no screen | 1 |
| Server ends without ever publishing a tree | 1 |
| Server ends after publishing | 1 |
| Usage error, no `ccb.toml`, not a terminal, server cannot start | 2 |

A bad `--screen` lists the available screens on stderr, like the
plain render does.

## How it works

The panel never parses the project itself. It spawns `ccb lsp` as
a child process, talks JSON-RPC over its stdin/stdout, and renders
exactly what the server publishes — the static tree plus the trace
overlay, provenance-marked. The server is the same one an editor
talks to. The diagnostics it shows are the analysis core's — see
[check.md](check.md). The panel renders plain text; the `ccb_tui`
cell/diff library is a separate layer — see [tui.md](tui.md). On
every exit path the panel shuts the server down (shutdown + exit,
bounded wait, SIGKILL fallback) and restores the terminal first.

## Non-terminal use

`ccb tui` needs a terminal: stdin and stdout must both be TTYs.
Piped or redirected stdio exits 2 with `requires a terminal` and
never hangs. There is no `--json` form and no plain-text dump mode
for the panel; the tree as data is the LSP server's `ccb/publishTree`
notification (see `src/ccb_analyze_tree.h`).

## Known limitations

- The panel shows the logic tree only. It has no build-task,
  module, dependency, or cache view.
- It renders plain text (clear screen + redraw each tick), not
  `ccb_tui` frames: the cell/diff library is unused by the panel
  so far. The terminal still misbehaves the same way walk mode did
  on Termux (raw mode + output processing) until proven on the
  phone — the live check is the user's phone, not CI.
- A publish that changes the tree replaces it wholesale; there is
  no per-screen incremental update.
- The server loads flow files only, never real Kotlin or layout
  XML, so real-layout geometry warnings (P1003/P1004/P1009) do not
  appear here — see [check.md](check.md#known-limitations).
