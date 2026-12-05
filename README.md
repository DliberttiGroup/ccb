<p align="center">
  <img src="assets/ccb-logo.svg" alt="CCB logo">
</p>

# CCB

[![CI](https://github.com/DliberttiGroup/ccb/actions/workflows/ci.yml/badge.svg)](https://github.com/DliberttiGroup/ccb/actions/workflows/ci.yml)
[![License](https://img.shields.io/badge/License-Apache%202.0-blue.svg)](LICENSE)
[![C17](https://img.shields.io/badge/C-C17-blue.svg)](CONTRIBUTING.md#code-rules)
[![Linux](https://img.shields.io/badge/Linux-FCC624?logo=linux&logoColor=black)](docs/setup.md)
[![Android](https://img.shields.io/badge/Android-3DDC84?logo=android&logoColor=white)](docs/setup.md)
[![Termux](https://img.shields.io/badge/Termux-000000?logo=termux&logoColor=white)](docs/setup.md)
[![Last commit](https://img.shields.io/github/last-commit/DliberttiGroup/ccb)](https://github.com/DliberttiGroup/ccb/commits)
[![PRs Welcome](https://img.shields.io/badge/PRs-welcome-brightgreen.svg)](CONTRIBUTING.md)
[![Downloads](https://img.shields.io/github/downloads/DliberttiGroup/ccb/total)](https://github.com/DliberttiGroup/ccb/releases)

CCB is an experimental prototype: a fast, headless build system for Android apps. One static binary,
no Gradle, no daemon. It turns a project described by a single `ccb.toml`
file into a signed, installable APK — Kotlin first, Java second, native
libs via the NDK — with per-stage caching, plain-language errors, and a
JSON event stream (`--json`) an agent can drive from a terminal.

## Install

CCB itself has almost no requirements — your machine must also be able to run
JDK 17, adb, and the Android SDK tools, which `ccb setup` installs.

### Standalone binary

Download the asset for your machine from the
[Releases page](https://github.com/DliberttiGroup/ccb/releases), plus its
`.sha256` file:

- `ccb-linux-x86_64` — Linux x86-64, static, kernel 3.2+.
- `ccb-linux-aarch64` — Linux aarch64, static.
- `ccb-termux-aarch64` — Termux on aarch64 Android (API 24+), dynamic.
  Static binaries do not run on Termux.

Then (asset name below is the x86-64 one — swap in yours):

```sh
sha256sum -c ccb-linux-x86_64.sha256
chmod +x ccb-linux-x86_64
mv ccb-linux-x86_64 ~/.local/bin/ccb   # any directory on your PATH
ccb version
```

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

`ccb init myapp` creates a starter app. Without `--package` or `--name`, it is called `hello` with package `com.example.hello`, whatever the folder is named.
The starter layout keeps your content below the status bar.
`ccb init --help` lists the options.
The same starter app is in the repo at `examples/hello` — build it with `cd examples/hello && ccb build`.
Every config option, with its default and limits, is documented in the commented `examples/ccb.toml`.

## Built with CCB

See [SHOWCASE.md](SHOWCASE.md) for apps made with CCB, or open a pull request to add your own.

## Bug reports

Report bugs at [GitHub Issues](https://github.com/DliberttiGroup/ccb/issues)
— include the `ccb version` output, the project `ccb.toml`, and the
full error text.

## Benchmarks

Cold build time (wall clock, median of 3 runs, 2026-12-01) grows with module count on both machines. Cold is `ccb clean` plus the global stdlib dex cache emptied. Laptop: x86_64, 12 CPUs, 7.7 GiB RAM, Java 27. Termux: Pixel 7 Pro, 6 CPUs, 11.5 GiB RAM, Java 17. Method and full per-run results: [benchmarks/README.md](benchmarks/README.md).

![Cold build time by workload, laptop vs Termux](assets/benchmark-cold-build.svg)

| workload | laptop (s) | Termux (s) |
| --- | --- | --- |
| hello | 10.6 | 79.5 |
| modules-5 | 23.2 | 147.3 |
| modules-15 | 48.7 | 208.0 |
| modules-25 | 75.6 | 386.4 |
| modules-50 | 140.0 | TBD |

* modules-50 Termux: TBD — no median recorded yet.

## Links

- [Documentation](docs/index.md)
- [Specification](requirement.md)

## License

[Apache License 2.0](LICENSE).
