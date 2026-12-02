# Build pipeline and caching

[Docs index](index.md)

*ccb-build*

Sub-pages: [kotlinc daemon](build-daemon.md) · [release binary](build-release.md) ·
[running the tests](build-tests.md)

## Stages (in order)

*ccb-build-stages*

One task per stage, run in topological order by the [graph engine](graph.md).
The order is the legacy fixed pipeline order; only the driver changed.

| # | Stage | What it does |
| - | ----- | ------------ |
| 0 | Load | Load + validate `ccb.toml`, report all problems at once. Resolve the toolchain. Release verifies signing config first. |
| 1 | deps | Extract AARs (classes, resources, assets, JNI). |
| 2 | libraries | Build each `[deps.library.<name>]` into `build/intermediates/libraries/<name>/<name>.aar`. Skipped with no path libraries. See [library.md](library.md). |
| 3 | modules | Build each `[modules.<name>]` into `build/intermediates/modules/<name>/<name>.aar`, topological order. Skipped with no modules. See [modules.md](modules.md). |
| 4 | merge-manifest | Merge AAR manifests into the app manifest, config order. Output: `build/intermediates/merged-manifest/`. Skipped with no AARs. |
| 5 | compile-res | `aapt2 compile` each resource dir into a `.flat` zip. |
| 6 | link | `aapt2 link` into `linked.ap_`, generates `R.java`. Merged manifest with AARs, else app manifest. `package` must match `[project] package`. Library zips link as `-R` overlays, app last, so the app wins conflicts; a resource from more than one source warns, naming the winner. See [library.md](library.md). |
| 7 | compile-code | `kotlinc` (Kotlin + `R.java` + Java), then `javac` (Java + `R.java`). kotlinc resolves R symbols but emits no R.class, so javac must compile them. Classpath: `android.jar` + `deps.jars` + AAR `classes.jar` files. Java-only projects skip kotlinc. `[paths] java_extra` roots compile with `java_dir`; javac runs with `-encoding UTF-8`. `[build] kotlin_plugins` adds `-Xplugin=<jar>` and `-P plugin:<id>:<key>=<value>` per option; plugins join the fingerprint. See [maven](maven.md). |
| 8 | dex | `d8` (or `r8` for release + minify). See below. |
| 9 | dexcheck | Parse dex, verify every referenced class is defined. Undefined program class fails with `CCB-E3025` before packaging. Platform classes (`java.*`, `android.*`) are allowlisted. Runs even when dex was skipped, and for AAB. Milliseconds, no cache, not counted in `steps_run`. |
| 10 | native | NDK clang per ABI, only with `[ndk]`. Each compile writes a depfile (`-MMD`); the next build hashes the headers, so a header change rebuilds. arm64 links with `-Wl,-z,max-page-size=16384` (16 KB, Android 15+). `[cmake]` builds the project's `CMakeLists.txt` per ABI instead; `.so` files package the same. |
| 11 | package | CCB's ZIP writer: `linked.ap_` entries, dex, assets (app wins same-name conflicts), `lib/<abi>/*.so` (duplicate names are an error). |
| 12 | align | `zipalign -f 4`. |
| 13 | sign | `apksigner`. Debug uses `~/.android/debug.keystore` (created when missing). Release uses `env:VAR` passwords; passwords never appear in commands or logs. |
| 14 | verify | `apksigner verify` + `aapt2 dump badging`. An APK counts as built only when both pass. |

A library project (`[library]` in `ccb.toml`) runs only stages 0–2 —
deps, then its single module build into `build/<name>-<version>.aar` —
and stops. See [library.md](library.md).

Merge rules (stage 4):

- Name conflict: app entry wins, warning names the AAR and entry.
- Identical entries from two AARs dedup silently.
- Same name, different attributes: first AAR's version wins, warning names both AARs.
- Merged: application components (`activity`, `service`, `receiver`, `provider`, `activity-alias`), `uses-permission`, `uses-feature`. Everything else in a library manifest is ignored.
- Relative component names resolve against the owning manifest's package and are rewritten fully-qualified.
- Malformed AAR manifest fails with `CCB-E3018` before packaging; an AAR with no manifest merges as nothing.
- Fingerprinted from inputs, so `link` re-runs when any manifest changes.

### Dex (stage 8)

*ccb-build-dex*

`.class` files pass individually, not as a directory: kotlinc also writes
`META-INF/*.kotlin_module` files, and d8 rejects non-class files in
directory inputs. For Kotlin projects the kotlinc stdlib jar is a program
input automatically (skipped when the project already supplies it via
`[deps]` or Maven); for release + minify it is a program input to R8,
not a `--lib`.

**Stdlib dex cache.** The stdlib jar is dexed once into the global cache
`$XDG_CACHE_HOME/ccb/dex-stdlib` (else `~/.cache/ccb/dex-stdlib`, same
root as the Maven cache, survives `ccb clean`), keyed by stdlib jar hash +
min-api + build-tools version. Later builds pass the cached `.dex` to d8
instead of the jar. Validated on read (dex magic + header file size).
Missing or corrupt entry falls back to the jar, never fails the build.
Release + minify excluded: R8 takes the stdlib as a program-input JAR,
not dex.

**R8 keep rules (release + minify).** CCB generates keep rules
(`build/intermediates/r8-keep.pro`, passed to R8 ahead of the project's
own `proguard_rules` file): the app's whole package, the
`<application android:name>`, every manifest component, and view classes
from layout XML. Generated text joins the dex fingerprint, so a manifest
or layout change re-runs dex. R8 tolerates a keep for a nonexistent class
(warning only). Reflection-only references (`Class.forName` strings)
can't be kept automatically: put those keeps in the project's own
`proguard_rules` file, still required when `minify = true`. It may hold only a comment when the app needs no extra keeps.

**d8 heap.** CCB passes `-JXmx<N>m` to d8, N = 256 + 16 per MiB of dex
program inputs, capped at 1024 MB. Heap never changes dex output, so it
is not in the dex fingerprint. R8 untouched: its 1G cap already equals
the cap here.

**Measured, Showcase:** clean 57s, 63s cold cache (one-time populate),
33–34s warm cache. Release + minify: APK 2,651,777 → 75,393 bytes;
dex 2,615,024 → 37,160.

## AAB output (`--aab`)

*ccb-build-aab*

Same stages, bundle differences (spec §5.10):

- link runs with `--proto-format` into `linked-aab.ap_` (own cache key).
- package lays out the base module (`base/manifest/`, `base/resources.pb`,
  `base/res/`, `base/dex/`, `base/assets/`, `base/lib/<abi>/`) plus a
  hand-encoded `BundleConfig.pb`.
- align skipped; sign adds `--min-sdk-version`; verify is
  `jarsigner -verify` plus a structural entry check (apksigner verify
  can't verify a bundle — it requires a root manifest).
- Output: `build/outputs/<variant>/app.aab`. `bundletool validate`
  passes on CCB-built bundles.

## Caching

*ccb-build-cache*

Per step: each fingerprint hashes inputs (file contents + relevant config
values + tool versions). Unchanged step skips, previous outputs reused.
The full task → fingerprint-input table is
[cache-fingerprints.md](cache-fingerprints.md); it is verified against the
code by `test_cache_meta`.

- Comment-only Kotlin change re-runs kotlinc (source hash changed) but
  skips dex and downstream: `.class` files — and every downstream
  fingerprint — are identical.
- String-*value* change re-runs compile, link, package, align, sign,
  verify, but skips kotlinc and dex (`R.java` unchanged).
- Tool upgrade changes the tool fingerprint, invalidates all steps.
- `--explain` prints the run/skip plan without executing. It prints
  the task-graph plan first (see [graph engine](graph.md)), then the
  per-step lines. Conservative downstream of `link` — see
  [json-protocol.md](json-protocol.md).
- `--dry-run` prints the exact commands, executes nothing.

**Output validation (Step 2).** A fingerprint match alone never
skips a step: the skip also requires the step's outputs to still
be present and whole.

- Existence, everywhere a skip is decided.
- Content checks only where cheap and a corrupt output would otherwise
  ship: `.class` files start with `CAFEBABE`, `.dex` files carry dex
  magic with a header size matching the file, native `.so` files start
  with ELF magic, the signed APK/AAB starts with ZIP magic (`PK\x03\x04`)
  — the signer truncates its output on failure, so mere existence would
  let a 0-byte artifact skip signing forever. The classes dir must also
  hold the `R.class` for every generated `R.java`: a failed `javac`
  leaves it without `R.class`, and without that check every build after
  would ship an APK without it.
- A step whose outputs are missing or corrupt re-runs; a step that
  cannot produce its outputs fails loudly instead of skipping
  (`CCB-E3006` dex, `CCB-E3025` dexcheck, `CCB-E3004` no `.class` files).
  None of these silently ship an APK without the app's code.
- Downstream invalidation is by content, not step order: identical bytes
  skip, changed bytes re-run.
- The cache publishes atomically (temp file in the same directory +
  rename), so an interrupted save leaves the previous `ccb-cache.json`
  intact instead of a torn file.

**Environment inputs.** Environment variables are not fingerprinted.
What a step keys on is the *resolved* toolchain identity: tool paths
(aapt2, zipalign), kotlinc version, java major, compile SDK. Changing
`JAVA_HOME` between two JDKs of the same major version therefore
invalidates nothing — accepted deliberately, since same-major JDKs
produce the same output. Signing passwords are never fingerprinted or
stored; only the keystore path and the input APK hash are.

Cache lives at `build/ccb-cache.json`. Missing or corrupt cache means
"rebuild everything", never an error. `ccb clean` removes `build/`,
cache included. Every build also writes `build/ccb-last-build.json`,
the record `ccb explain` reads; see [profiler.md](profiler.md).

## Reproducible builds

*ccb-build-reproducible*

ZIP writer uses fixed 1980-01-01 timestamps and deterministic entry order
(linked resources in aapt2 order, then sorted dex, assets, native libs).
Two clean builds of the same inputs produce byte-identical APKs:

```
ccb clean && ccb build && sha256sum build/outputs/debug/app.apk
ccb clean && ccb build && sha256sum build/outputs/debug/app.apk
```

apksigner also writes a sidecar `app.apk.idsig` next to the APK; the APK
bytes are what's compared.

## Known limits and costs

*ccb-build-limits*

- **JVM startup dominates wall time.** kotlinc, d8, apksigner each boot a
  JVM. Spec §8 targets (<10 s cold, <2 s incremental Kotlin) are not met:
  bench cold hello-world 10,595 ms on a laptop, 79,503 ms on Termux
  (medians of 3, 2026-12-01; bench cold is `ccb clean` + dex cache
  emptied); one-file Kotlin rebuild 3,608 ms on a laptop, 28,003 ms on
  Termux. The opt-in kotlinc daemon ([build-daemon.md](build-daemon.md))
  removes kotlinc JVM startup from warm rebuilds only.
- **Tool probe cache.** `kotlinc -version` / `java -version` probes are
  cached in `build/intermediates/tool-probes.json`, keyed by tool path +
  mtime + size. Repeat build with unchanged tools skips both probes (warm
  no-op 137 ms on a laptop, 455 ms on Termux, 2026-12-01). Mismatch, missing entry, or corrupt file re-probes;
  `ccb clean` removes it with `build/`. Never changes build outputs: only
  feeds the tool fingerprint.
- **d8 input size.** `.class` files pass as individual arguments;
  extremely large projects could approach the OS argument limit. d8
  argfiles are the fix if that ever bites.
- **Build-tools wrapper scripts** (`d8`, `apksigner`) exec plain `java`
  from PATH and ignore `JAVA_HOME`, so CCB prefixes the resolved JDK
  `bin` directory onto PATH for JVM tool runs.
- **No device or emulator** here, so install/launch are verified only up
  to the device boundary (see [device-setup.md](device-setup.md)).
