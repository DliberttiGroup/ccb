![CCB logo](assets/ccb-logo.svg)

# CCB

[![CI](https://github.com/DliberttiGroup/ccb/actions/workflows/ci.yml/badge.svg)](https://github.com/DliberttiGroup/ccb/actions/workflows/ci.yml)
[![License](https://img.shields.io/badge/License-Apache%202.0-blue.svg)](LICENSE)
[![C17](https://img.shields.io/badge/C-C17-blue.svg)](CONTRIBUTING.md#code-rules)
[![Linux](https://img.shields.io/badge/Linux-FCC624?logo=linux&logoColor=black)](docs/setup.md)
[![Android](https://img.shields.io/badge/Android-3DDC84?logo=android&logoColor=white)](docs/setup.md)
[![Termux](https://img.shields.io/badge/Termux-000000?logo=termux&logoColor=white)](docs/setup.md)
[![Last commit](https://img.shields.io/github/last-commit/DliberttiGroup/ccb)](https://github.com/DliberttiGroup/ccb/commits)
[![PRs Welcome](https://img.shields.io/badge/PRs-welcome-brightgreen.svg)](CONTRIBUTING.md)

CCB is an experimental prototype: a fast, headless build system for Android apps. One static binary,
no Gradle, no daemon. It turns a project described by a single `ccb.toml`
file into a signed, installable APK — Kotlin first, Java second, native
libs via the NDK — with per-stage caching, plain-language errors, and a
JSON event stream (`--json`) an agent can drive from a terminal.

## Install

### Standalone binary

Download `ccb-linux-x86_64` and `ccb-linux-x86_64.sha256` from the
[Releases page](https://github.com/DliberttiGroup/ccb/releases), then:

```sh
sha256sum -c ccb-linux-x86_64.sha256
chmod +x ccb-linux-x86_64
mv ccb-linux-x86_64 ~/.local/bin/ccb   # any directory on your PATH
ccb version
```

The first release (`v0.1.0-prototype`) is not published yet — until it
lands, there is nothing to download. Build from source below in the
meantime.

### Build from source

```sh
cmake --preset dev
cmake --build build
./build/ccb version        # ccb 0.1.0 + config format, default SDK, kotlinc
```

## Quickstart

```sh
ccb init myapp
cd myapp
ccb setup                  # installs the JDK, SDK, and kotlinc if missing
ccb build                  # → build/outputs/debug/app.apk
ccb install                # needs a connected device
```

Without `--package` / `--name`, `init` scaffolds name `hello` and package
`com.example.hello` regardless of the directory name. The scaffold layout
sets `android:fitsSystemWindows="true"` on the root view, so content does
not draw under the status bar. `ccb init --help` (or `ccb help init`)
prints the init options. The same hello
project ships in the repo as [`examples/hello`](examples/hello) —
`cd examples/hello && ccb build` builds it. The full configuration
reference is the annotated [`examples/ccb.toml`](examples/ccb.toml):
every field, its default, and its limits, with the same active core
`ccb init` generates.

## Limitations

- Native libraries need an x86_64 Linux host: the NDK ships only
  `linux-x86_64` clang, so projects with native code do not build on
  ARM hosts (e.g. a Termux phone). Pure Kotlin/Java projects build
  fine on ARM.
- Cold builds miss the <10 s target in `requirement.md` §8; JVM
  startup in kotlinc/d8/apksigner dominates wall time. See
  [Known limits and costs](docs/build.md#known-limits-and-costs)
  for measured figures.

## Bug reports

Report bugs at [GitHub Issues](https://github.com/DliberttiGroup/ccb/issues)
— include the `ccb version` output, the project `ccb.toml`, and the
full error text.

## Links

- [Changelog](CHANGELOG.md)
- [Documentation](docs/index.md)
- [LLM docs](docs/llm/index.md)
- [Specification](requirement.md)

## License

[Apache License 2.0](LICENSE).
