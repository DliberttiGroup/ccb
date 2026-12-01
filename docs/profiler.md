# Build profiler and explainer

[Docs index](index.md) · [Build](build.md) · [Graph](graph.md)

*ccb-profiler*

Why a task ran or was skipped, and where build time went. Four
commands, one record file.

| Command | Question it answers |
| ------- | ------------------- |
| `ccb build --profile` | Where did the last build spend its time? |
| `ccb explain <task>` | Why did this task run or skip on the last build? |
| `ccb explain --why <file>` | Which tasks does this file feed? |
| `ccb cache explain <task>` | Would this task be cached on the next build? |
| `ccb bench [target]` | How long do the reference builds take? |

`--explain` (the build flag) is different: it prints the run/skip
plan before a build. `ccb explain` reports on the build that already
happened. See [json-protocol.md](json-protocol.md).

## Profile

*ccb-profiler-profile*

`ccb build --profile` prints a table after the build (human mode
only). Rows are tasks in plan order, sorted by wall time, longest
first. Columns: task, wall time, share of total, classpath size
(compile tasks only).

```
profile (total 5269 ms, 16 tasks):
  task          time   share  classpath
  compile-code  5211 ms  98.9%  42 entries, 18.0 MiB
  config          41 ms   0.8%  -
  dex             12 ms   0.2%  -
```

Timings come from the graph executor; no extra measurement code runs.
Classpath size counts entries and bytes (jars + class dirs) via the
same builders the pipeline uses; `-` means the task has no classpath.
A skipped task keeps its duration (`-` time when unknown) and its
share. The same rows go out as a `profile` array in `build_done` /
`build_summary` JSON: `{"id","duration_ms","skipped","share_pct",
"classpath_entries","classpath_bytes"}` (`share_pct` and the classpath
fields are `null` when unknown).

Profile runs on real builds only. `--explain` and `--dry-run` print
no profile. The table also prints when the build fails.

## Explain a task

*ccb-profiler-explain*

`ccb explain <task>` reads the last-build record (below) and the
task graph. Output is a verdict line plus evidence:

```
compile-code: ran on the last build (5211 ms)
  changed inputs (fingerprint mismatch):
    src/main/kotlin/com/example/hello/MainActivity.kt
  cache: step 'compile-code' fingerprint aaaa…...
```

- Skipped task: `skipped on the last build (reason)`, with the
  recorded `skip_reason`.
- Ran task: the changed inputs that the fingerprint recorded for
  that build, if any. A task can run with no changed input of its
  own — an upstream output changed, its outputs were missing, or the
  toolchain changed. The output says so instead of guessing.
- Failed / cancelled task: state plus duration, if known.
- Every task also gets its step-fingerprint line (first 12 hex
  chars), or the reason it has no single fingerprint (always-run
  task, fan-out task, unrecorded step).

Exit codes: 0 task found, 1 no build recorded yet, 2 unknown task
or usage error. With `--json` the event is `explain`, with
`changed_inputs`, `step`, and `step_fingerprint`.

`explain` attributes a changed file to a task when the file is a
declared input, or sits under a declared directory input (compile
tasks declare source directories, not files). Paths are normalized
against the project root, so relative and absolute forms match.

## Explain a file

*ccb-profiler-why*

`ccb explain --why <file>` lists the tasks the file feeds, in
execution order. It reuses the graph's affected-task calculation,
with the same directory-input expansion as `explain`:

```
tasks fed by src/main/kotlin/com/example/hello/MainActivity.kt:
  compile-code
  dex
```

A file no task declares prints `no tasks feed on <file>` and exits 0.
With `--json` the event is `explain_why`, with `file` and `tasks`.

## Cache explain

*ccb-profiler-cache*

`ccb cache explain <task>` predicts the next build from the cache
manifest (`build/ccb-cache.json`), without building. It diffs the
task's declared inputs against the manifest live: changed, new, and
missing inputs are listed by relative path. Output:

```
compile-code: would rebuild
  step 'compile-code': fingerprint aaaa…...
  toolchain: unchanged
  inputs: 1 changed, 0 new, 0 missing
    changed: src/main/kotlin/com/example/hello/MainActivity.kt
```

Verdict is `cached` only when every fingerprint is recorded, no
input changed / is new / is missing, and the toolchain matches (or
cannot be resolved — then it says `not compared`). Always-run tasks
(`config`, `dexcheck`) and tasks with nothing to cache print a
two-line verdict instead. With `--json` the event is `cache_explain`,
with `cached` (bool), `steps` (key → short fingerprint or `null`), `tool`
(`match` / `changed` / `unknown`), `reasons`, and the three input
lists.

Same limit as `ccb graph`: Maven-resolved jars and plugin jars are
not declared inputs, so a rebuild caused by one reports no changed
input for the task. See [graph.md](graph.md).

## Bench

*ccb-profiler-bench*

`ccb bench [all|hello|showcase|modules N] [results-file]` runs
`benchmarks/bench-builds.sh` with the invoked binary, and streams
its output. `modules` needs a count > 0. `modules` plus a custom
results file is not supported from the CLI — call the script
directly. `ccb bench` only works inside the CCB source tree; outside
it, it reports that and exits 2. Unknown target exits 2 and runs
nothing. Methodology lives in `benchmarks/README.md`.

## Last-build record

*ccb-profiler-record*

Every real build writes `build/ccb-last-build.json` (success or
failure; a failed save never fails the build). `ccb clean` removes
it with `build/`, so `explain` afterwards reports "no build
recorded yet". Format:

```json
{"event":"build_summary","tasks":[…],"changed_files":[…],
 "steps_run":2,"steps_skipped":8,"up_to_date":false,"aab":false}
```

- `tasks`: the graph summary, verbatim (same shape as `build_done`).
- `changed_files`: inputs whose recorded fingerprint hash changed
  during this build, in first-seen order. Empty on a first build
  and after a tool upgrade — nothing is blamed then, because the
  manifest held no previous hashes to compare against.
- `aab`: whether the build produced a bundle (task IDs differ
  between APK and AAB builds; `explain` reads this to find the
  right task).

Changed inputs are recorded at build time, in the pipeline, because
the manifest holds the *new* hashes after a build — a later
recompute could not blame the file that caused the rebuild. The
record never affects a skip decision; it is evidence only.

## Limits

*ccb-profiler-limits*

- Maven-resolved jars and plugin jars are not attributed by
  `explain` or `cache explain` (not declared inputs).
- A task that ran with no changed input of its own has no single
  pinpointable cause; `explain` lists the possibilities, it does
  not pick one.
- `ccb bench modules N` plus a custom results file is CLI-only
  unsupported; use the script.
- `ccb bench` requires the CCB source tree.
- Profile shares are wall-time shares of the graph total, not CPU
  time; parallel tasks overlap.

## Tests

*ccb-profiler-tests*

`test_profiler` (fast): rendering, classpath size, record
round-trip, changed-input attribution, step keys, bench lookup,
and CLI fixtures on hand-written records (no toolchain).
`test_profiler_build` (slow): real build on `examples/hello` —
`--profile` shows compile-code dominant, touching
`MainActivity.kt` makes `explain compile-code` blame it. Runs in
CI; skips on the VM (no toolchain). Counts:
[build-tests.md](build-tests.md).
