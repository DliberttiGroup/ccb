# `ccb tui`

[Docs index](index.md)

*ccb-panel*

`ccb tui` opens the project panel for the current project. Bare
`ccb` keeps printing usage — the panel is `ccb tui`, not bare
`ccb`.

## Views

Five views, in order. `tab` cycles them; each view keeps its own
cursor. The header lists the views with the current one
highlighted; the second line shows the project name, the view, its
row count, and the last build/check status.

| View | Shows |
| ---- | ----- |
| Tasks | Build tasks in plan order: state, duration, `skip_reason` |
| Diagnostics | The current `ccb_diag_list`, filterable with `f` |
| Modules | Library modules with per-module task fan-in |
| Dependencies | The resolved Maven graph, top-level (direct) entries only |
| Cache | Cache manifest summary: entries, size, last validation |

Tasks: one row per graph task (`compile-code`, `dex`, ...). State
is the graph engine's (`waiting`, `ready`, `running`, `done`,
`failed`, `cancelled`); a skipped task shows `skipped` plus the
reason instead of a duration. A task that never ran shows `-`.

Diagnostics: one row per diagnostic (`CODE  file:line  message`).
Engine diagnostics (`CCB-E*`) render in the error style. `f`
cycles the filter: all, project checks (`CCB-P*`), engine
(`CCB-E*`).

Modules: one row per `[modules.<name>]`: name, package, its
`module-<name>` task state, and fan-in — the number of tasks that
directly depend on it. A single-module project shows one line
saying so.

Dependencies: one row per direct Maven coordinate
(`group:artifact:version  packaging`). Transitive entries are not
listed. Unresolved Maven deps (cache miss — run `ccb check`
first) show one line saying so; a project with no Maven deps says
so.

Cache: five rows from `build/ccb-cache.json`: step entries, file
entries, manifest size in bytes, last validation, tool
fingerprint. Last validation is the manifest file's mtime: every
build rewrites the manifest atomically, so its mtime is the last
validation. No manifest (nothing built yet) shows one line.

## Keys

| Key | Action |
| ---- | ---- |
| `j` / down arrow | Move selection down (clamps) |
| `k` / up arrow | Move selection up (clamps) |
| `tab` | Switch to the next view |
| `b` | Build (the same `ccb_pipeline_build` the CLI calls) |
| `c` | Re-run the checks, refresh Diagnostics |
| `f` | Cycle the Diagnostics filter |
| `q` or Ctrl-C | Quit, restore the terminal |
| Anything else | Ignored |

No mouse in v1.

## Build and check from the panel

`b` suspends the panel: it restores the terminal, runs the build
with its normal output visible, then reopens the panel. The Tasks
view then shows the build's states, durations, and skip reasons
(applied from the build summary); the Cache view reloads; the
status line shows `built <path>`, `up to date: <path>`, or `build
failed`. A failed build prints its diagnostics to the terminal
before the panel reopens. Ctrl-C during a build ends the panel,
like it ends a CLI build. The panel never runs a build itself:
one implementation, two surfaces.

`c` re-runs the analysis in place (no suspend: the analysis
prints nothing) and refreshes Diagnostics; the status line shows
the error/warning counts.

## The logic-tree view (`--trace` / `--screen`)

With `--trace FILE` or `--screen NAME`, `ccb tui` opens the live
logic-tree panel instead of the five-view panel.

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
previous index. No build, check, or watch action from the tree
view: run those on the command line; the tree re-publishes when
the project changes.

## Flags

| Flag | Meaning |
| ---- | ---- |
| `--trace FILE` | Open the tree view; apply the trace overlay (same file `ccb lsp` takes) |
| `--screen NAME` | Open the tree view; select this screen at open |
| `--config PATH` | Use this `ccb.toml` instead of upward search |

## Exit codes

| Situation | Exit |
| ---- | ---- |
| Clean quit (`q`, Ctrl-C, stdin EOF) | 0 |
| Terminal cannot be reopened after a build | 1 |
| `--screen` names no screen | 1 |
| Server ends without ever publishing a tree | 1 |
| Server ends after publishing | 1 |
| Usage error, no `ccb.toml`, not a terminal, server cannot start | 2 |

A bad `--screen` lists the available screens on stderr, like the
plain render does.

## How it works

Each view is a pure function that builds a `ccb_tui_screen` frame
from engine data — see `src/ccb_panel.{h,c}` and [tui.md](tui.md).
Data sources, all borrowed by the panel and refreshed after a
build or a check:

- Tasks: the task graph from `ccb_pipeline_graph_build` (config
  only, no toolchain — the same graph `ccb graph` prints).
- Diagnostics: `ccb_analyze_project` + `an_project_diagnose` —
  the analysis core's list, see [check.md](check.md).
- Dependencies: cache-only Maven resolution (`readonly`, no
  downloads).
- Cache: the `build/ccb-cache.json` manifest, reloaded after
  every build.

The tree view never parses the project itself. It spawns `ccb lsp`
as a child process, talks JSON-RPC over its stdin/stdout, and
renders exactly what the server publishes — the static tree plus
the trace overlay, provenance-marked. The server is the same one
an editor talks to. The tree view renders plain text; the
`ccb_tui` cell/diff library is a separate layer — see
[tui.md](tui.md). On every exit path the tree view shuts the
server down (shutdown + exit, bounded wait, SIGKILL fallback) and
restores the terminal first.

## Non-terminal use

`ccb tui` needs a terminal: stdin and stdout must both be TTYs.
Piped or redirected stdio exits 2 with `requires a terminal` and
never hangs. There is no `--json` form and no plain-text dump mode
for the panel; the tree as data is the LSP server's `ccb/publishTree`
notification (see `src/ccb_analyze_tree.h`).

## Known limitations

- No live progress during a build: the build runs on the restored
  terminal and the Tasks view updates when it finishes.
- Dependencies shows direct entries only; Modules shows
  `[modules.<name>]` only (path libraries are not listed).
- Cache "last validation" is the manifest file's mtime, not a
  recorded timestamp.
- The tree view shows the logic tree only. A publish that changes
  the tree replaces it wholesale; there is no per-screen
  incremental update. The server loads flow files only, never real
  Kotlin or layout XML, so real-layout geometry warnings
  (P1003/P1004/P1009) do not appear there — see
  [check.md](check.md#known-limitations).
- The terminal still misbehaves the same way walk mode did on
  Termux (raw mode + output processing) until proven on the phone
  — the live check is the user's phone, not CI.
