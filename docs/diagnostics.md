# Diagnostic codes

[Docs index](index.md)

*ccb-diagnostics*

Every failure carries a stable code. Exit codes: 0 success, 1 build
failure, 2 config error, 3 toolchain missing/wrong version, 4 signing
error, 5 device error.

Tool failures include the exact command that failed and the tail of its
stderr. Keystore passwords never appear: release signing passes them to
apksigner as `env:VAR` references only.

Human-mode diagnostics all print with an `error[...]` prefix,
regardless of severity: a warning such as CCB-P1009 prints as
`error[CCB-P1009] ...` on stderr. Judge pass/fail by the diagnostic's
severity in the tables below and by the exit code, not by the prefix.

## Config (exit 2)

*ccb-diagnostics-config*

`ccb check` reports every config problem at once, not just the first.

| Code | Meaning |
| ---- | ------- |
| CCB-E1001 | Unknown key in `ccb.toml` (hard error; key and table named) |
| CCB-E1002 | Missing required `ccb_version` |
| CCB-E1003 | Unsupported `ccb_version` (only 1 is supported) |
| CCB-E1004 | Missing required key |
| CCB-E1005 | Invalid value (bad variant, SDK range, min > target, manifest package mismatch, minify on debug, …) |
| CCB-E1006 | Declared path does not exist |
| CCB-E1007 | Wrong value type for a key |
| CCB-E1008 | TOML parse error (with line number) |
| CCB-E1009 | Config file not found |
| CCB-E1010 | Module dependency cycle (names the cycle path, e.g. `a -> b -> a`) |
| CCB-E1011 | Module depends on an unknown module (names the module and the dependency) |
| CCB-E1012 | Duplicate task ID in the build graph (names the ID) |
| CCB-E1013 | Invalid task-graph reference: unknown dependency; GENERATED input produced by no task, produced by the task itself, or produced by a task the consumer does not depend on (directly or transitively); two tasks claiming the same output; a dependency, input, or output declared twice on one task; one input declared with conflicting kinds (e.g. as both SOURCE and GENERATED, or SOURCE and ENV); a SOURCE input that is also the task's own output (names the task and the reference) |
| CCB-E1014 | Task dependency cycle (names the cycle path, e.g. `a -> c -> b -> a`) |
| CCB-E1015 | Task has a missing required SOURCE input file (names the task and the input). Reported only by `ccb_graph_check_source_inputs`, which the pipeline does not run (see [graph engine](graph.md)): config load already rejects missing declared paths, and the steps diagnose the rest with their own codes. Optional SOURCE inputs never report it. |
| CCB-E1016 | Parallel executor created with zero workers (needs at least 1) |
| CCB-E1017 | Removed `[preview]` section in `ccb.toml` (names the table; delete it — flow sketches now live in `<project>/flow`, resources come from `[paths] res`) |

## Toolchain (exit 3)

*ccb-diagnostics-toolchain*

| Code | Meaning |
| ---- | ------- |
| CCB-E2001 | Android SDK not found (set `[sdk] home` or `ANDROID_HOME`) |
| CCB-E2002 | Requested build-tools version not installed |
| CCB-E2003 | Requested platform `android.jar` not found |
| CCB-E2004 | kotlinc not found (set `[sdk] kotlin_home` or `KOTLIN_HOME`) |
| CCB-E2005 | java missing or older than 17 |
| CCB-E2006 | kotlinc is not 2.x |
| CCB-E2007 | NDK not installed for the requested version |
| CCB-E2008 | NDK revision mismatch |
| CCB-E2009 | Required tool binary missing or not executable, and no candidate anywhere is usable (message names the SDK path). A broken explicit tool override does not fail here: it warns as CCB-W2009 and falls back to the next candidate. |
| CCB-W2009 | Warning: an explicit tool override (or a default SDK copy) was skipped because it is missing, not executable, or cannot run, and the next candidate is used instead. Names the override source and path. Never fails the build; prints on stderr in both modes, and never counts toward `check --warnings-as-errors`. |

## Build (exit 1 unless noted)

*ccb-diagnostics-build*

| Code | Meaning |
| ---- | ------- |
| CCB-E3001 | Release signing pre-check failed (exit 4) |
| CCB-E3002 | aapt2 compile failed |
| CCB-E3003 | aapt2 link failed |
| CCB-E3004 | kotlinc failed |
| CCB-E3005 | javac failed |
| CCB-E3006 | d8 failed |
| CCB-E3007 | APK packaging failed (includes duplicate native libraries) |
| CCB-E3008 | zipalign failed |
| CCB-E3009 | Signing failed (exit 4) |
| CCB-E3010 | apksigner verify failed |
| CCB-E3011 | aapt2 dump badging failed |
| CCB-E3012 | NDK compile failed |
| CCB-E3013 | NDK link failed |
| CCB-E3014 | r8 requested but no `[sdk] r8_jar` set (release + minify) |
| CCB-E3015 | AAR extraction failed |
| CCB-E3016 | Cannot create or write a build directory or file |
| CCB-E3017 | r8 failed |
| CCB-E3018 | Malformed manifest during merge (names the AAR or the app manifest) |
| CCB-E3019 | Maven resolution failed: unresolvable coordinate, malformed or unsupported POM, or artifact not found in any configured repository |
| CCB-E3020 | Maven checksum mismatch: downloaded or cached file does not match its published or recorded checksum |
| CCB-E3021 | Maven artifact not in the local cache; run `ccb setup` to prefetch it (builds never download) |
| CCB-E3022 | Library module or path-library name collides with a declared AAR's base name (their extraction paths would overwrite each other) |
| CCB-E3023 | Maven lockfile mismatch: resolved tree deviates from `ccb.lock` (version, packaging, hash, missing, or stale entry), or the lockfile is malformed; run `ccb setup` to regenerate it |
| CCB-E3024 | Maven parent POM chain error: a cycle in the chain, or more than 10 ancestors, naming the chain |
| CCB-E3025 | Dex check failed: the dex references one or more classes it does not define (first 10 named, then "+ N more"), or a dex file is malformed/truncated; the build stops before packaging |
| CCB-E3026 | Maven PGP verification failed: no `.asc` published, a bad signature, no trusted key matching the issuer, an unreadable key file, or an unsupported algorithm or version; without `[deps] maven_pgp_keys` there is no PGP check |

## Analysis (exit 1 unless noted)

<a id="analysis-exit-1-unless-noted"></a>

*ccb-diagnostics-analysis*

Analysis warnings exit 0; only CCB-P1005 and CCB-P1008 exit 1 — unless
`ccb check --warnings-as-errors` is set, which fails on any warning.
A project with no flow sketches and no Kotlin sources is not a
diagnostic at all: analysis reports it as not applicable (the LSP
server fails to open such a project). The visual preview is gone:
there is no `ccb preview` subcommand, no CSS engine, no scenarios,
and no rendered wireframes. CCB-P1003/P1004/P1009 run on laid-out
boxes (real-layout geometry) only; flow-only screens carry no
geometry and never warn spuriously.

| Code | Meaning |
| ---- | ------- |
| CCB-P1003 | Overlapping boxes with layout geometry (warning) |
| CCB-P1004 | Box with layout geometry extends past the interior bounds (warning) |
| CCB-P1005 | Navigation to a target matching nothing: no screen, no nav-graph destination, and no manifest activity (error) |
| CCB-P1006 | Unreachable screen, nothing navigates to it (warning) |
| CCB-P1007 | Empty screen, no components (warning) |
| CCB-P1008 | Duplicate screen name, 2nd and later occurrences (error) |
| CCB-P1009 | Text clipped to its box with layout geometry (warning) |
| CCB-P1010 | Flow parse error, partial parse kept (warning) |
| CCB-P1011 | No screens found (warning) |
| CCB-P1012 | Unknown Kotlin construct, kept as a generic box (warning) |
| CCB-P1013 | Unused resource: a string defined in `strings.xml`, a layout defined in `res/layout` (or `layout-*`), or a drawable defined in `res/drawable*`, referenced nowhere — strings by no component label, no `R.string` use in Kotlin, and no `@string/` use in the manifest or any res XML file; layouts by no `R.layout` use in Kotlin and no `@layout/` use in the manifest or any res XML file; drawables by no `R.drawable` use in Kotlin and no `@drawable/` use in the manifest or any res XML file (warning; capped at 10 per kind per project) |
| CCB-P1016 | Unresolved `@string/`, `@layout/`, or `@drawable/` reference, or a malformed strings entry skipped (warning; literal kept). `@color/` is no longer an input: colors.xml is never read. Layout/drawable references come from plain text scans, so a reference in a comment can warn. |
| CCB-P1019 | Handler found, button not bound: a click handler whose receiver matches no button (warning, always; no edge recorded) |
| CCB-P1020 | Declared navigation disagrees with a derived edge for the same button; the declared edge stands, the derived edge is dropped (warning, always) |
| CCB-P1021 | XML `android:onClick` button not found in any screen: the bound component label appears in no screen's component tree, so its derived edges have nowhere to attach (warning, always; no edge recorded) |
| CCB-P1023 | Trace step does not match the project (warning, always; a trace never fails the build gate) |
| CCB-P1024 | Ambiguous function reference: a click-handler method reference or a helper call names a top-level fun defined in more than one flow file, so no edge is recorded for it — the reference is never guessed. Warns once per (file, name) (warning, always; never fails the build gate) |
| CCB-P1025 | Unattributed navigation: a nav call in a flow file that no parse recorded as an edge — inside a nested block, a skipped statement, or a helper never scanned from a button. Reported with file:line so it is never silently dropped; never invents an edge. Navs already reported by CCB-P1019 (unbound handler) or CCB-P1024 (ambiguous reference) are not repeated here (warning, always; never fails the build gate) |

## Device (exit 5)

*ccb-diagnostics-device*

| Code | Meaning |
| ---- | ------- |
| CCB-E5001 | adb command failed or no device connected (see [device-setup.md](device-setup.md)) |
| CCB-E5002 | No APK to install (run `ccb build` first) |
