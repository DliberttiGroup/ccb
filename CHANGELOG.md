# Changelog

- Source of truth: `git log test`.
- No release yet; first tag (`v0.1.0-prototype`) is pending.
- Test suite at head: 63 tests (49 fast + 14 slow); see
  [docs/build-tests.md](docs/build-tests.md).
- Head: `66c9896` (2026-12-01).

## Unreleased

### Launch preparation (2026-11-30–12-01)

- P1009 false clip on `@string/` labels fixed; hello greeting
  workaround reverted (`0a98014`).
- Setup counts a component missing when its tools are missing
  (`525c05a`).
- CLI help regrouped: grouped overview + per-command pages
  (`744c08b`); no colors, no behavior change.
- Canonical annotated `examples/ccb.toml`, linked from README
  (`af86a9b`).
- CCB logo in repo (`assets/ccb-logo.svg`) + README top (`5ce2c10`).
- README badges: Linux / Android / Termux, last-commit, PRs welcome
  (`8c342c6`).
- D2 fixed: kotlinc found via PATH skipped the stdlib; `kotlin_home`
  now derived from it (`5bb15b4`). Verified end to end: install +
  cold launch, 0 crashes.
- Sample fixes: `fitsSystemWindows` on the hello layout (`e4b9e70`).
- README states experimental prototype, limitations, bug reporting
  (`b0ad344`).
- Test counts fixed 62 → 63 (`26b9665`); benchmark figures
  reconciled to 2026-12-01 (`66c9896`).
- Suite now 63 tests (49 fast + 14 slow).

### Parallel session (2026-11-30–12-01)

- 14 feature branches + daemon/cache-meta format fixes + docs/llm
  re-sync, all merged to `test` (`9ca842f`, CI run #80 green):
  stage-6 parallel module builds, `ccb tui` panel, `ccb mcp`,
  `ccb apk` doctor, `ccb watch`, profiler/explain/bench,
  check round 2, `ccb deps`, `[preview]` config removed, per-AAR
  dex cache, Maven round (PGP, ranges, profiles), hygiene,
  init gaps.
- Suite grew 51 → 62 tests across the session.

### Rewrite: Neovim-style docs, self-documented code (2026-11-29)

- Sample first, then the rest: Neovim-style `build.md`, self-documented
  `ccb_cache` (`555af98`).
- Preview UI removed; analysis core kept as `ccb_analyze` (`6fbb068`).
- Preview fuzz harnesses deleted with the split; CI job names
  62 → 49 tests (`b692124`).
- `ccb_tui` rewritten self-documented (`72cab73`).
- Graph engine rewritten (`65083f8`).
- Config and CLI rewritten (`73a5d80`).
- Maven resolver rewritten (`9fd9778`).
- Pipeline rewritten (`414e678`).
- Dexcheck, manifest, bundle rewritten (`8d8a69b`).
- Remaining modules rewritten (`7984de1`).
- Docs rewritten Neovim style; job records moved local-only (`fe14c95`).
- Rewrite totals, recorded at the time: src 50,728 → 44,018 lines;
  tests 62 → 49; docs 8,760 → 3,996 lines.

### Three jobs (2026-11-29)

- Job 1, small fixes: atomic probe store, pin clean-rebuild,
  winning-range prefetch (`632baf6`).
- Job 2, scheduler stage 6 (a)+(b): scoped module classpath/fingerprint,
  driver-owned join merge (`6a7cc0e`).
- Job 3, `ccb check` warnings (Phase B): real-layout geometry, P1013,
  check+LSP diagnostics (`4d54f22`).
- Suite grew 49 → 51 tests across the three jobs.

### Remediation job, steps 1–12 (2026-11-27–28)

- Step 1: remediation baseline and verified findings (`acece7d`).
- Step 2: validate cache outputs, publish cache atomically (`57ac37d`).
- Step 3: cache/fingerprint regression tests, fingerprint table
  (`345b546`).
- Step 4: graph validation and deterministic planning (`f54988b`).
- Step 5: explicit task inputs, outputs, dependencies, results
  (`6aeffec`).
- Step 6: consolidate duplicated pipeline providers (`a3e33e3`).
- Step 7: configuration/runtime-state boundaries and ownership
  (`7f70615`).
- Step 8: scheduler and parallelism (`f26f2f5`).
- Step 9: Maven resolver hardening (`9b90251`).
- Step 10: reproducibility contract and benchmark suite (`3bdb3a8`).
- Step 11: real multi-module scaling validation (`d123fb1`).
- Step 12: reassess advanced features, close the remediation job
  (`b727f16`).
- Cache can no longer lie: a fingerprint match cannot authorize a hit
  on a missing or corrupt output; publication is atomic.

### Graph engine V2 (2026-11-27)

- Phase 0: architecture audit, scope freeze, benchmark baseline
  (`25c7797`).
- Phase 1: core graph engine (DAG) drives the build (`665ec57`).
- Phases 2–8 not started; stopped after Phase 1 by maintainer order.

### Preview TUI (2026-11-27)

- TUI library: declarative frame-based renderer (`6831f1c`).
- Preview render engine swapped onto `ccb_tui` (`f41ef5e`).
- Preview UI later removed; see Rewrite above.

### Repositioning (2026-11-27)

- Spec rewritten from scratch: speed + LLM + human scope (`78039ec`).
- README rewritten: standalone binary install first (`100ecd8`).
- Code giants split: 7 files, 23,895 lines → 35 files, biggest 2,016
  lines (`cff423d`).
- Emerald port: cmake, 16KB pages, optional kotlinc, `java_extra`,
  header deps (`149fb4f`).
- CI: manual cmdline-tools install, drop `setup-android@v3`
  (`3d39b8b`).
- CI: skip runs on docs-only pushes (`f5935a5`).

### Library and Maven (2026-11-26–27)

- Library support: `[library]` module type, `.aar` build + consume
  (`85e2189`).
- Maven: full compiler-plugin + resolver support (`23c3c74`).
- Multi-module projects via intermediate AARs (`f136127`).
- Remote Maven dependencies, setup-time prefetch, cache-only builds
  (`a7acd2f`).

### Earlier (2026-10-25–11-26)

- Initial snapshot: M0–M4 + M5 plan (`c9bc692`).
- Setup that actually works: licenses first, Java pre-check, verify
  before ready (`2238acd`).
- AAB output via `ccb build --aab` (`ea7acd2`).
- Preview correctness chunks A–C (`2bdc555`, `3350768`, `10934ae`).
- First `test` branch push; CI live (`7bbf185`).
