# `ccb apk`

[Docs index](index.md)

*ccb-apk*

`ccb apk <file>` inspects one APK and reports size breakdown,
manifest facts, signature status, 16KB alignment of native libs,
dex health, duplicate entries, and oversized assets. No project
needed, no SDK needed: it reads the file, nothing else.

## Exit codes

| Situation | Exit |
| ---- | ---- |
| Missing file argument, or file is not a ZIP | 2 |
| Defect found (see below) | 1 |
| Clean report | 0 |

Defects: manifest missing or unreadable, a dex entry unreadable
or malformed, a missing dex class, a misaligned native lib, a
duplicate entry name. An unsigned APK is reported, not a defect:
signing is the release step's job, and an unsigned APK is still
inspectable.

## Output

- Human mode: one `apk:` header line, then one line per section.
  Sections with nothing to report print `none`.
- `--json`: one `apk` object. `"breakdown"` buckets carry
  `{"bytes": N, "share": X.Y}`; `"manifest"` carries `present`,
  `package`, `min_sdk`, `target_sdk`, `permissions`; `"signature"`
  carries `signed`, `v1`, `v2`, `v3`, `signer`; `"alignment"`
  carries `page_size` and `misaligned`; `"dex"` carries `files`,
  `missing`, `error`; `"duplicates"` is a string array;
  `"oversized_assets"` is `[{"name", "bytes"}]`. Unknown numbers
  are `-1` in JSON (`min_sdk`/`target_sdk`); unknown strings are
  `null` (`package`, `signer`, dex `error`).

## Size breakdown

Buckets are by compressed (on-disk) bytes; buckets plus zip
overhead sum to the file size exactly. Zip overhead is the rest:
local headers, central directory, EOCD, and the APK Signing
Block when present.

| Bucket | Entries |
| ---- | ---- |
| dex | `classes*.dex` |
| resources | `res/`, `resources.arsc`, `AndroidManifest.xml` |
| native libs | `lib/` |
| assets | `assets/` |
| other | everything else (`META-INF/`, …) |

## Manifest

The manifest is binary XML (as `aapt2` produces); a text-XML
manifest is unreadable and counts as missing. Reported:
`package`, `minSdkVersion`, `targetSdkVersion`, and the
`uses-permission` names (deduplicated, in file order).

## Signature

- v1: `META-INF/MANIFEST.MF` plus a `.SF` plus a signature file
  (`.RSA`/`.DSA`/`.EC`). `signer` is the subject CN of the first
  signature file's certificate, or `null` when no certificate
  could be read.
- v2/v3: APK Signing Block ids (`0x7109871a` v2, `0xf05368c0` v3,
  `0x1b93ad61` v3.1) in the block just before the central directory.

## Alignment

Native libs need their data to start on a 16KB boundary for
direct loading (Android 15+ 16KB devices). Compressed libs
cannot be page-aligned, and an unreadable local header is
unverifiable, so both count as misaligned.

## Dex

Runs the `dexcheck` missing-class check (diagnostic `CCB-E3025`)
over all `classes*.dex` entries, merged: a class defined in any
dex satisfies a reference from any other. A malformed dex sets
the dex `error` instead of reporting classes.

## Duplicates and oversized assets

- Duplicates: entry names that appear more than once in the
  central directory, as `"name (N)"`. Same content under
  different names is not a duplicate.
- Oversized: `assets/` entries over 1 MiB, listed individually
  with uncompressed bytes.

## Known limitations

- `resources.arsc` is counted, not parsed: no per-resource
  breakdown, no unused-resource detection (that is `ccb check
  --unused`, Phase G).
- The signer comes from the v1 certificate only. A v2/v3-only
  APK reports the schemes but no signer.
- No signature verification: presence of signature files and
  the signing block is reported, validity is not checked
  (`apksigner verify` does that).
