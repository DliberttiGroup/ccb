# `ccb watch`

[Docs index](index.md)

*ccb-watch*

`ccb watch` rebuilds on save: it watches the build inputs and
rebuilds the affected tasks whenever one changes. No TUI in v1:
plain line output. The panel (Phase C) can show watch status
later; watch does not depend on it.

## Usage

```
ccb watch [--aab] [--json] [--verbose] [--config PATH] [--variant debug|release]
```

- No arguments. `ccb watch <path>` is a usage error (exit 2).
- No initial build: the first build is your `ccb build`. Watch
  only reacts to saves after it starts.
- Ctrl-C / SIGTERM stops it (exit 0).
- `--aab` watches the AAB plan (package-aab, no align).
- `--verbose` lists the watched roots at startup.

## Exit codes

| Situation | Exit |
| ---- | ---- |
| Usage error, config invalid, graph invalid, watch error | 2 |
| Stopped by Ctrl-C / SIGTERM | 0 |

A failed rebuild does not stop watch: it prints its diagnostics
and keeps watching. The next save retries.

## Output

One line per rebuild: what ran, what was skipped, pass/fail.

Human mode, per change:

```
watching /path/to/project (Ctrl-C to stop)
changed: /path/to/project/src/main/res/layout/activity_main.xml
affected: compile-res, link, compile-code, dex, dexcheck, native, package, align, sign, verify
rebuild ok: ran config, deps, libraries, merge-manifest, compile-res, link, dexcheck, native; skipped 6
```

- `changed`: the saved paths, in root order.
- `affected`: the tasks the change invalidates, in plan order.
- `rebuild ok` / `rebuild failed`: the rebuild result. A failed
  rebuild names the failed task (`rebuild failed: sign; ran ...`).
- `ran` lists the tasks the build summary marks done without the
  skipped flag. That includes the `config` task (completed during
  stage 0, before execution) and `dexcheck` (always runs). The
  list is the summary's definition, not a second opinion: see
  [graph](graph.md#build-summary-and-task-events).
- `skipped` counts the tasks whose fingerprints matched.
- A change that affects no task prints `affected: none` and skips
  the rebuild.

`--json`: one `watching` object at startup, one
`watch_rebuild` object per rebuild, one `watch_noop` object when
nothing is affected.

```json
{"event":"watching","root":"/path/to/project","roots":["/path/to/project/ccb.toml","/path/to/project/src/main/AndroidManifest.xml","/path/to/project/src/main/res","/path/to/project/src/main/kotlin"]}
{"event":"watch_rebuild","ok":true,"changed":["/path/to/project/src/main/res/layout/activity_main.xml"],"affected":["compile-res","link","compile-code","dex","dexcheck","native","package","align","sign","verify"],"ran":["config","deps","libraries","merge-manifest","compile-res","link","dexcheck","native"],"skipped":6}
```

On a failed rebuild, `"ok"` is false and `"failed"` names the
failed task (or null when the build never reached the graph).
Diagnostics print on stderr, in the usual format
([json-protocol](json-protocol.md)).

## What is watched, and what a change invalidates

- The watched roots are the graph's distinct SOURCE inputs:
  every file or directory a task declares. Nothing else is
  watched, so build outputs can never retrigger a rebuild.
- A changed file matches an input when it is that input or lives
  under it (a directory input covers its whole tree). A bare
  prefix is not a match: `src/main/res2` is not under
  `src/main/res`.
- The matched inputs go to `ccb_graph_affected`, which adds every
  transitive dependent. See [graph](graph.md#inspecting-the-plan)
  for the affected-task rules.
- Editing a Kotlin file affects compile-code and downstream only;
  editing a layout affects compile-res and downstream only;
  editing `ccb.toml` or the manifest affects everything (every
  task consumes the config task's outputs).

## How it runs

- Loop: wait for a change, map it to affected tasks, rebuild
  with the pipeline, print the result.
- The rebuild is the same `ccb_pipeline_build` `ccb build`
  calls: its fingerprints skip every task whose inputs did not
  change, so only the affected tasks run.
- Debounce: one rebuild per quiet window, using the shared
  200 ms window from the change-detection loop
  (`ccb_watch_debounce`). Rapid saves coalesce into one rebuild.
- Change detection is the `ccb_watch` loop: inotify is a wakeup,
  the snapshot diff is the truth. A file rewritten with
  byte-identical size and a restored mtime is invisible to the
  diff (documented in the loop; content hashing is out of scope
  for a wakeup mechanism).
- Config reload: after every rebuild, watch reloads the config,
  rebuilds the graph, and re-derives the roots. A save made
  during a rebuild is pending input for the next round, never
  swallowed. A broken `ccb.toml` keeps the old graph and keeps
  watching; the next change retries the reload.

## Known limitations

- No TUI in v1. No `--once` mode: use `ccb build` for one shot.
- The 200 ms quiet window is the shared loop's value, not the
  plan's ~300 ms: the loop is reused unchanged instead of
  forked.
- A rebuild is a full pipeline run with fingerprint skipping,
  not a subgraph execution: the affected-task list is the
  conservative superset, the ran list is what the fingerprints
  actually re-ran.

## Tests

- `test_watch` (fast): roots, mapping, and affected sets on a
  pipeline-built graph, including the directory-prefix rule.
- `test_watch_build` (slow): spawns the real command, touches a
  layout file then a Kotlin file, asserts each rebuild line ran
  only its own tasks. Skips without a toolchain.
