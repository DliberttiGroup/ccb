# `ccb check`

[Docs index](index.md)

*ccb-check*

`ccb check` validates the config and the toolchain, then reports
project warnings from the static analysis core. One command, two
halves: the toolchain half fails the command, the warnings half
does not (unless an analysis error exists).

## Exit codes

| Situation | Exit |
| ---- | ---- |
| Config invalid | 2 |
| Toolchain missing / wrong version | 3 |
| Analysis error (`CCB-P1005`, `CCB-P1008`) | 1 |
| Warnings only, or clean | 0 |

Precedence: the first failure wins (config before toolchain
before analysis). Warnings print even when the toolchain is
missing: the analysis needs no SDK, so it runs before SDK
resolution.

## Output

- Human mode: the toolchain report on stdout, diagnostics on
  stderr with the `error[CODE]` prefix (warnings included — judge
  pass/fail by the code and the exit code, not the prefix; see
  [diagnostics](diagnostics.md)).
- `--json`: one `check` object. `"ok"` is false when an analysis
  error exists; `"diagnostics"` holds the analysis diagnostics
  (`code`, `phase`, `message`, `file`, `line`) when analysis
  applies. A project with no usable `[preview]` section has no
  `"diagnostics"` key at all: analysis is not applicable, not a
  failure.

## Platform fallback

`check` resolves `android.jar` for `compile_sdk` first. When that
platform is not installed, it uses the newest installed platform
above it (android-36 for a compile_sdk 35 project) and reports it:

- Human mode: a `platform: android-36` line, plus a note naming the
  missing compile_sdk.
- `--json`: `"platform":"android-36"`.

An older platform never satisfies a newer compile_sdk. No platform
at or above compile_sdk fails with `CCB-E2003` (exit 3).

## Warnings

Every warning is one diagnostic in the shared `ccb_diag_list` —
the same list the LSP publishes in the editor. Adding a warning
means adding one check function, one code, and one test.

| Code | Warning | Source |
| ---- | ---- | ---- |
| CCB-P1003 | Overlapping boxes | Real-layout geometry |
| CCB-P1004 | Box past the interior bounds | Real-layout geometry |
| CCB-P1009 | Text clipped to its box | Real-layout geometry |
| CCB-P1006 | Unreachable screen, nothing navigates to it | Nav graph |
| CCB-P1016 | Unresolved `@string/` reference | Resource table |
| CCB-P1013 | Unused string resource | Resource table |
| CCB-P1005 | Navigation to an unknown screen (error) | Nav graph |
| CCB-P1008 | Duplicate screen name (error) | Nav graph |

Full code meanings: [diagnostics](diagnostics.md). Other analysis
codes (flow parse, handlers, traces) also print here when they
fire; the table above is the warning set this command is for.

## Layout geometry: a static approximation

P1003/P1004/P1009 run on real-layout boxes only. Flow-only
screens carry no geometry and never warn spuriously. Geometry is
computed from the layout XML against the phone viewport
(`[preview]` `phone_width`/`phone_height`, default 390×844), in
dp units. Rules:

- `layout_width` / `layout_height`: a literal `Ndp` is N,
  `match_parent` fills the parent, `wrap_content` sizes from the
  painted text (same measure as the clip check). Anything else —
  `0dp`, `@dimen/...`, an unknown unit — carries no geometry, and
  the box is skipped, never warned on.
- `layout_margin` (and the side-specific margins) offset a box;
  a margin can push a box off-screen (P1004).
- `LinearLayout` stacks children vertically or horizontally.
  Every other container puts its children at its origin
  (FrameLayout semantics), so genuinely overlapping siblings
  there warn P1003.
- Not modelled: ConstraintLayout constraints, RelativeLayout
  rules, weights, gravity, RTL. A layout that relies on those
  gets approximate geometry; treat a warning there as a hint to
  look, not a verdict.

## Unused strings (CCB-P1013)

A string defined in `strings.xml` warns when nothing references
it. References counted: component labels (`android:text` and flow
labels), `R.string.<name>` in Kotlin, and any `@string/<name>` in
the manifest or any res XML file (hints, content descriptions,
nav-graph labels). Capped at 10 diagnostics per project.
Layouts and drawables are not checked yet (Phase G).

## Code mapping note

The post-preview plan numbered its four new checks P1010–P1013.
P1010–P1012 were already taken (flow parse error, no screens,
unknown Kotlin construct), so the plan's checks map to existing
codes instead — nothing was renumbered:

| Plan | Actual |
| ---- | ---- |
| P1010 dead screen | CCB-P1006 unreachable screen |
| P1011 unresolved resource | CCB-P1016 unresolved `@string/` |
| P1012 unknown nav target | CCB-P1005 unknown screen (error) |
| P1013 unused resource | CCB-P1013 unused string resource |

`@drawable/` and `@layout/` references are not resolved yet:
P1016 covers `@string/` only.

## Demo fixture

`tests/fixtures/preview/check-demo/` is a real-only project with
one warning of each kind: P1003, P1004, P1009, P1006, P1016,
P1013. `ccb check` there exits 0 (warnings are advisory).
`examples/hello` has no `[preview]` section, so analysis does
not apply and `ccb check` reports nothing extra.

## Known limitations

- The LSP publishes the same diagnostic list for flow-derived
  screens, but it never loads real Kotlin or layout XML, so
  real-layout geometry warnings (P1003/P1004/P1009) and
  `R.string` references for P1013 are CLI-only until the LSP
  loads real code.
- `--warnings-as-errors` does not exist yet. Add it later, once
  warnings are clean, for strict CI.
