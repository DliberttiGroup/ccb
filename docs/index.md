# CCB documentation

*ccb-docs*

Human docs, English. Agent docs (Chinese) live in `docs/llm/` — see
[docs/llm/index.md](llm/index.md). The specification is `requirement.md`.

## Start here

| Doc | What it is |
| --- | --- |
| [setup.md](setup.md) | Toolchain: JDK, SDK, kotlinc, NDK, r8, host tools |
| [setup-tools.md](setup-tools.md) | Installing tools: JDK, kotlinc, NDK, r8, host tools, custom paths |
| [build.md](build.md) | Pipeline stages, dex, AAB, caching, reproducible builds, limits |
| [graph.md](graph.md) | Task graph engine: task model, validation, plan, build summary |
| [cache-fingerprints.md](cache-fingerprints.md) | Fingerprint table: task → fingerprint inputs, config coverage, verified against the code by test_cache_meta |
| [reproducibility.md](reproducibility.md) | Reproducibility contract: guaranteed inputs/outputs, what is not guaranteed, how to verify, known gaps |
| [build-daemon.md](build-daemon.md) | Opt-in kotlinc daemon |
| [build-release.md](build-release.md) | Static + stripped release binary |
| [build-tests.md](build-tests.md) | Running the test suite |

## Reference

| Doc | What it is |
| --- | --- |
| [diagnostics.md](diagnostics.md) | Every `CCB-E` / `CCB-P` code and exit code |
| [check.md](check.md) | `ccb check`: config + toolchain validation and project warnings |
| [examples/ccb.toml](../examples/ccb.toml) | Annotated `ccb.toml`: every field, default, and limit |
| [apk.md](apk.md) | `ccb apk`: inspect one APK — size, manifest, signature, alignment, dex |
| [profiler.md](profiler.md) | Build profiler and explainer: `--profile`, `explain`, `cache explain`, `bench` |
| [panel.md](panel.md) | `ccb tui`: project panel (tasks, diagnostics, modules, dependencies, cache) |
| [json-protocol.md](json-protocol.md) | `--json` output, `--explain`, `--dry-run` |
| [mcp.md](mcp.md) | `ccb mcp`: MCP server for LLMs (JSON-RPC over stdio) |
| [modules.md](modules.md) | Library modules in `ccb.toml` |
| [library.md](library.md) | Standalone library projects: `[library]`, path/Maven consumption, resource namespacing, `check` report |
| [maven.md](maven.md) | Remote Maven dependencies: declare, plugins, repos, packaging |
| [maven-resolve.md](maven-resolve.md) | Maven resolution: transitive dependencies, profiles |
| [maven-cache.md](maven-cache.md) | Maven cache, hermeticity, lockfile |
| [maven-troubleshooting.md](maven-troubleshooting.md) | Maven troubleshooting by diagnostic code |
| [deps.md](deps.md) | `ccb deps`: resolved dependency tree, conflicts, `--why` |
| [tui.md](tui.md) | Terminal UI library: cells, diffing, input, terminal |
| [device-setup.md](device-setup.md) | Connecting a device over wireless debugging |
| [watch.md](watch.md) | `ccb watch`: rebuild on save |

## Where facts live

One home per fact. Toolchain → [setup.md](setup.md). Installing tools →
[setup-tools.md](setup-tools.md). Build commands → [README](../README.md).
Pipeline → [build.md](build.md). Daemon → [build-daemon.md](build-daemon.md).
Release binary → [build-release.md](build-release.md). Test counts →
[build-tests.md](build-tests.md). Terminal UI library → [tui.md](tui.md).
APK inspection → [apk.md](apk.md). Profiler and explainer → [profiler.md](profiler.md). Interactive panel → [panel.md](panel.md). Error-code meanings and exit codes →
[diagnostics.md](diagnostics.md). Measured numbers → [build.md](build.md).
Maven resolution → [maven-resolve.md](maven-resolve.md). Maven cache and
lockfile → [maven-cache.md](maven-cache.md). Maven troubleshooting →
[maven-troubleshooting.md](maven-troubleshooting.md). MCP server →
[mcp.md](mcp.md). Rebuild on save →
[watch.md](watch.md). Dependency tree,
conflicts, `--why` → [deps.md](deps.md). Config fields, defaults, and
limits → [examples/ccb.toml](../examples/ccb.toml).

## Tags

Every section carries a `*ccb-<slug>*` tag. Find a section by tag here.

| Tag | Page | Section |
| --- | --- | --- |
| `*ccb-build*` | build.md | Build pipeline |
| `*ccb-build-stages*` | build.md | Stages |
| `*ccb-build-dex*` | build.md | Dex |
| `*ccb-build-aab*` | build.md | AAB output |
| `*ccb-build-cache*` | build.md | Caching |
| `*ccb-cache-fingerprints*` | cache-fingerprints.md | Task → fingerprint inputs table |
| `*ccb-reproducibility*` | reproducibility.md | Reproducibility contract |
| `*ccb-build-reproducible*` | build.md | Reproducible builds |
| `*ccb-build-limits*` | build.md | Known limits |
| `*ccb-build-daemon*` | build-daemon.md | Kotlinc daemon |
| `*ccb-build-release*` | build-release.md | Release binary |
| `*ccb-build-tests*` | build-tests.md | Running the tests |
| `*ccb-graph*` | graph.md | Task graph engine |
| `*ccb-graph-task*` | graph.md | Task model |
| `*ccb-graph-builder-inputs*` | graph.md | What the builder declares per task |
| `*ccb-graph-validation*` | graph.md | Validation |
| `*ccb-graph-execution*` | graph.md | Execution |
| `*ccb-graph-parallel*` | graph.md | Parallel execution |
| `*ccb-graph-plan*` | graph.md | Inspecting the plan |
| `*ccb-graph-summary*` | graph.md | Build summary and task events |
| `*ccb-graph-equivalence*` | graph.md | Equivalence proof |
| `*ccb-graph-not-done*` | graph.md | What the graph deliberately does not do |
| `*ccb-setup*` | setup.md | Toolchain setup |
| `*ccb-setup-needs*` | setup.md | What CCB needs |
| `*ccb-setup-resolution*` | setup.md | Resolution order |
| `*ccb-setup-steps*` | setup.md | ccb setup |
| `*ccb-setup-verify*` | setup.md | Final verification pass |
| `*ccb-setup-upgrade*` | setup.md | --upgrade and --print-env |
| `*ccb-setup-proxy*` | setup.md | Authenticated egress proxies |
| `*ccb-setup-tools*` | setup-tools.md | Installing tools |
| `*ccb-setup-rules*` | setup-tools.md | Rules that apply to every tool |
| `*ccb-setup-jdk*` | setup-tools.md | Installing a missing JDK |
| `*ccb-setup-kotlinc*` | setup-tools.md | Installing a missing kotlinc |
| `*ccb-setup-ndk*` | setup-tools.md | Installing the NDK |
| `*ccb-setup-r8*` | setup-tools.md | r8 |
| `*ccb-setup-host-tools*` | setup-tools.md | Host tools |
| `*ccb-setup-rendiix*` | setup-tools.md | Third-party Termux repos |
| `*ccb-setup-custom-paths*` | setup-tools.md | Custom tool paths |
| `*ccb-setup-download-cache*` | setup-tools.md | Download cache |
| `*ccb-maven*` | maven.md | Remote Maven dependencies |
| `*ccb-maven-declare*` | maven.md | Declaring dependencies |
| `*ccb-maven-plugins*` | maven.md | Compiler plugins |
| `*ccb-maven-repos*` | maven.md | Repositories |
| `*ccb-maven-packaging*` | maven.md | Packaging |
| `*ccb-maven-pgp*` | maven.md | PGP verification |
| `*ccb-maven-transitive*` | maven-resolve.md | Transitive dependencies |
| `*ccb-maven-profiles*` | maven-resolve.md | Profiles |
| `*ccb-maven-cache*` | maven-cache.md | Cache and checksums |
| `*ccb-maven-hermetic*` | maven-cache.md | Hermeticity |
| `*ccb-maven-lockfile*` | maven-cache.md | Lockfile |
| `*ccb-maven-limits*` | maven.md | Limitations |
| `*ccb-maven-troubleshooting*` | maven-troubleshooting.md | Troubleshooting |
| `*ccb-deps*` | deps.md | `ccb deps` |
| `*ccb-diagnostics*` | diagnostics.md | Diagnostic codes |
| `*ccb-check*` | check.md | `ccb check` and project warnings |
| `*ccb-apk*` | apk.md | `ccb apk` and APK inspection |
| `*ccb-profiler*` | profiler.md | Build profiler and explainer |
| `*ccb-profiler-profile*` | profiler.md | Profile |
| `*ccb-profiler-explain*` | profiler.md | Explain a task |
| `*ccb-profiler-why*` | profiler.md | Explain a file |
| `*ccb-profiler-cache*` | profiler.md | Cache explain |
| `*ccb-profiler-bench*` | profiler.md | Bench |
| `*ccb-profiler-record*` | profiler.md | Last-build record |
| `*ccb-profiler-limits*` | profiler.md | Limits |
| `*ccb-profiler-tests*` | profiler.md | Tests |
| `*ccb-panel*` | panel.md | `ccb tui` project panel |
| `*ccb-diagnostics-config*` | diagnostics.md | Config |
| `*ccb-diagnostics-toolchain*` | diagnostics.md | Toolchain |
| `*ccb-diagnostics-build*` | diagnostics.md | Build |
| `*ccb-diagnostics-analysis*` | diagnostics.md | Analysis |
| `*ccb-diagnostics-device*` | diagnostics.md | Device |
| `*ccb-modules*` | modules.md | Library modules |
| `*ccb-modules-config*` | modules.md | Config |
| `*ccb-modules-graph*` | modules.md | Graph rules |
| `*ccb-modules-flow*` | modules.md | Build flow |
| `*ccb-modules-r*` | modules.md | R semantics |
| `*ccb-modules-incremental*` | modules.md | Incremental builds |
| `*ccb-modules-limits*` | modules.md | Limitations |
| `*ccb-library*` | library.md | Standalone library projects |
| `*ccb-library-config*` | library.md | Declaring a library project |
| `*ccb-library-aar*` | library.md | AAR contents |
| `*ccb-library-consume*` | library.md | Consuming a library from a path |
| `*ccb-library-r*` | library.md | Resource merging and namespacing |
| `*ccb-library-check*` | library.md | `ccb check` reports libraries |
| `*ccb-device*` | device-setup.md | Connecting a device |
| `*ccb-device-wireless*` | device-setup.md | Wireless debugging over Tailscale |
| `*ccb-device-no-device*` | device-setup.md | No device attached |
| `*ccb-device-notes*` | device-setup.md | Notes |
| `*ccb-json*` | json-protocol.md | JSON protocol |
| `*ccb-json-build-events*` | json-protocol.md | Build events |
| `*ccb-json-diagnostics*` | json-protocol.md | Diagnostics |
| `*ccb-json-commands*` | json-protocol.md | Other commands |
| `*ccb-json-explain*` | json-protocol.md | --explain and --dry-run |
| `*ccb-mcp*` | mcp.md | MCP server for LLMs |
| `*ccb-tui*` | tui.md | Terminal UI library |
| `*ccb-tui-model*` | tui.md | Frame model |
| `*ccb-tui-modules*` | tui.md | Modules |
| `*ccb-tui-pipeline*` | tui.md | Render pipeline |
| `*ccb-tui-ansi*` | tui.md | ANSI subset |
| `*ccb-tui-input*` | tui.md | Input |
| `*ccb-tui-resize*` | tui.md | Resize and signals |
| `*ccb-tui-limits*` | tui.md | What it does not do |
| `*ccb-tui-tests*` | tui.md | Tests |
| `*ccb-watch*` | watch.md | `ccb watch` rebuild on save |
