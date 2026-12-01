# `ccb deps`

[Docs index](index.md) · [Maven](maven.md)

*ccb-deps*

`ccb deps` prints the resolved dependency tree, with the version each
node came from, and the conflicts the resolver settled.

## Usage

```
ccb deps [--why GROUP:ARTIFACT[:VERSION]]
```

No Maven dependencies declared: prints `no Maven dependencies declared`
and exits 0. No flags other than `--why` take effect; `--json` is rejected
with exit code 2 (JSON output arrives with the MCP server).

## Output

```
dependencies (96 artifacts, 12 direct):
androidx.compose.runtime:runtime:1.13.0 (declared)
  androidx.compose.runtime:runtime-android:1.13.0
    ...

conflicts (197):
  org.jetbrains.kotlin:kotlin-stdlib: 2.0.0 requested by org.jetbrains.kotlinx:kotlinx-coroutines-core-jvm:1.9.0, resolved 2.2.20 (nearest wins)
  ...

heaviest: androidx.compose.material3:material3:1.5.0 pulls in 92 transitive artifacts
```

Three sections, in order: tree, conflicts, heaviest.

### Tree

Depth-first, from the direct dependencies in declaration order. Each node
carries a note in parentheses:

| Note | Meaning |
| ---- | ------- |
| `(declared)` | Direct dependency, exact version |
| `(declared, version spec <spec> resolved to <v>)` | Direct dependency, range / `LATEST` / `RELEASE` / `-SNAPSHOT` |
| `(nearest wins: <parent> wanted <v>)` | Transitive node whose requested version lost to a nearer one |
| `(cycle)` | Ancestor repeated on this path; the subtree is not re-printed |

A subtree already printed at its first occurrence is not repeated.
Later occurrences print with a `(*)` marker after the note:

```
com.example:util:1.0 (*)
```

The header counts resolved entries, including pom-packaged ones
(a multiplatform root that resolves to a pom, not a jar/aar). The tree
shows the *resolved* tree: artifacts the resolver dropped (for example a
`-jvm` variant with an `-android` sibling) never appear.

### Conflicts

One line per losing version, deduplicated by artifact, losing version and
requester:

```
  <group>:<artifact>: <losing> requested by <parent g:a:v>, resolved <winner> (nearest wins)
```

Version specs (ranges, `LATEST`, `RELEASE`, `-SNAPSHOT`) never appear
here: the spec's pick cannot be determined from the cached POM alone, so
a spec that resolved to a version is not a loss.

### Heaviest

The dependency that drags in the most transitive artifacts (unique
artifacts, excluding itself; ties go to the first in declaration order).
Omitted when every dependency is direct.

## `--why`

`ccb deps --why <coordinate>` prints the chain that brought a dependency
in, shortest-first through the same tree walk:

```
androidx.annotation:annotation:1.8.1 is brought in by:
androidx.compose.runtime:runtime:1.13.0 (declared)
  androidx.collection:collection:1.6.0
    androidx.annotation:annotation:1.8.1
```

- Direct dependency: `<coord> is declared directly in ccb.toml.`
- Version supplied but not selected: a `note:` line precedes the chain
  (`<supplied> was not selected; resolved version is <v>`).
- Last chain line carries a `(nearest wins: ... wanted ...)` note when the
  edge that brought it in was a losing one.
- Unknown coordinate: `error: no such dependency: ...`, exit code 2.
- Malformed coordinate: `error: malformed coordinate '...' (want
  group:artifact[:version])`, exit code 2.

## Cache-only

`ccb deps` never downloads. It reads the Maven cache only
([Maven cache](maven-cache.md)). If the project was never prefetched, the
resolver reports `CCB-E3021` (prefetch first: `ccb build` or
`ccb maven-prefetch`). The lockfile, when present, is enforced by the
resolver exactly as in a build.

## How the tree is rebuilt

The resolver's public API returns a flat list of resolved entries, no
edges. `ccb deps` rebuilds the edges by re-reading each artifact's POM
from the cache:

- Declared deps, `dependencyManagement` defaults, `<parent>` merging
  (child wins, nearest ancestor wins, depth cap 10), `<properties>`
  substitution (`${project.groupId}`, `${project.artifactId}`,
  `${project.version}`, `${env:VAR}`), active profiles, per-dependency
  exclusions.
- Only compile and runtime scopes, non-optional only. An edge counts
  only if its target is in the resolved set; exclusions are inherited
  down the walk.
- A POM that cannot be parsed, or a parent that cannot be located
  (range / `-SNAPSHOT` parent), degrades to a leaf or a lost edge — never
  an invented version. Unreached resolved artifacts are reported on
  stderr (`warning: N resolved artifact(s) not shown in the tree`).

## Known limitations

- `--json` is not supported yet (exit code 2).
- Version-spec losses are not listed as conflicts (see above).
- Range / `-SNAPSHOT` parent POMs cannot be located in the cache: that
  parent's contributions are skipped.
- XML entities in POM fields are not decoded.
- Profile property precedence is approximated: plain entries win over
  profile entries.
- A POM with a malformed section becomes a leaf for that section.
