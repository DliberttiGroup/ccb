<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/index.md. -->

# CCB 文档

人类文档，英文。代理文档（中文）位于 `docs/llm/`，本文件是其索引。规范是 `requirement.md`。

## 从这里开始

| 文档 | 内容 |
| --- | --- |
| [setup.md](setup.md) | 工具链：JDK、SDK、kotlinc、NDK、r8、主机工具 |
| [setup-tools.md](setup-tools.md) | 安装工具：JDK、kotlinc、NDK、r8、主机工具、自定义路径 |
| [build.md](build.md) | 流水线阶段、dex、AAB、缓存、可复现构建、限制 |
| [graph.md](graph.md) | 任务图引擎：任务模型、验证、计划、构建摘要 |
| [cache-fingerprints.md](cache-fingerprints.md) | 指纹表：任务 → 指纹输入、配置覆盖、经 test_cache_meta 对照代码验证 |
| [reproducibility.md](reproducibility.md) | 可复现性契约：保证的输入/输出、未保证的部分、如何验证、已知缺口 |
| [build-daemon.md](build-daemon.md) | 可选加入的 kotlinc daemon |
| [build-release.md](build-release.md) | 静态 + stripped 发布二进制 |
| [build-tests.md](build-tests.md) | 运行测试套件 |

## 参考

| 文档 | 内容 |
| --- | --- |
| [diagnostics.md](diagnostics.md) | 每个 `CCB-E` / `CCB-P` 代码与退出码 |
| [check.md](check.md) | `ccb check`：配置 + 工具链校验与项目告警 |
| [examples/ccb.toml](../../examples/ccb.toml) | 带注释的 `ccb.toml`：全部字段、默认值与限制 |
| [apk.md](apk.md) | `ccb apk`：检查一个 APK——大小、manifest、签名、对齐、dex |
| [profiler.md](profiler.md) | 构建性能分析与解释器：`--profile`、`explain`、`cache explain`、`bench` |
| [panel.md](panel.md) | `ccb tui`：项目面板（任务、诊断、模块、依赖、缓存） |
| [json-protocol.md](json-protocol.md) | `--json` 输出、`--explain`、`--dry-run` |
| [mcp.md](mcp.md) | `ccb mcp`：面向 LLM 的 MCP 服务器（stdio 上的 JSON-RPC） |
| [modules.md](modules.md) | `ccb.toml` 中的库模块 |
| [library.md](library.md) | 独立库项目：`[library]`、路径/Maven 消费、资源命名空间、`check` 报告 |
| [maven.md](maven.md) | 远程 Maven 依赖 |
| [maven-resolve.md](maven-resolve.md) | Maven 解析：传递依赖、Profiles |
| [maven-cache.md](maven-cache.md) | Maven 缓存、封闭性、锁文件 |
| [maven-troubleshooting.md](maven-troubleshooting.md) | 按诊断代码排查 Maven 故障 |
| [deps.md](deps.md) | `ccb deps`：已解析依赖树、冲突、why |
| [tui.md](tui.md) | 终端 UI 库：cell、diff、输入、终端 |
| [device-setup.md](device-setup.md) | 通过无线调试连接设备 |
| [watch.md](watch.md) | `ccb watch`：按保存重建 |

## 事实的归属

每个事实只有一个归属。工具链 → [setup.md](setup.md)。安装工具 → [setup-tools.md](setup-tools.md)。构建命令 → [README](../../README.md)。流水线 → [build.md](build.md)。Daemon → [build-daemon.md](build-daemon.md)。发布二进制 → [build-release.md](build-release.md)。测试数量 → [build-tests.md](build-tests.md)。终端 UI 库 → [tui.md](tui.md)。APK 检查 → [apk.md](apk.md)。性能分析与解释器 → [profiler.md](profiler.md)。交互式面板 → [panel.md](panel.md)。错误代码含义与退出码 → [diagnostics.md](diagnostics.md)。实测数字 → [build.md](build.md)。Maven 解析 → [maven-resolve.md](maven-resolve.md)。Maven 缓存与锁文件 → [maven-cache.md](maven-cache.md)。Maven 故障排查 → [maven-troubleshooting.md](maven-troubleshooting.md)。MCP 服务器 → [mcp.md](mcp.md)。按保存重建 → [watch.md](watch.md)。依赖树、冲突、`--why` → [deps.md](deps.md)。配置字段、默认值与限制 → [examples/ccb.toml](../../examples/ccb.toml)。

## 标签

每个小节都带一个 `*ccb-<slug>*` 标签。在此按标签查找小节。

| 标签 | 页面 | 小节 |
| --- | --- | --- |
| `*ccb-build*` | build.md | 构建流水线 |
| `*ccb-build-stages*` | build.md | 各阶段 |
| `*ccb-build-dex*` | build.md | Dex |
| `*ccb-build-aab*` | build.md | AAB 输出 |
| `*ccb-build-cache*` | build.md | 缓存 |
| `*ccb-cache-fingerprints*` | cache-fingerprints.md | 任务 → 指纹输入表 |
| `*ccb-reproducibility*` | reproducibility.md | 可复现性契约 |
| `*ccb-build-reproducible*` | build.md | 可复现构建 |
| `*ccb-build-limits*` | build.md | 已知限制 |
| `*ccb-build-daemon*` | build-daemon.md | Kotlinc daemon |
| `*ccb-build-release*` | build-release.md | 发布二进制 |
| `*ccb-build-tests*` | build-tests.md | 运行测试 |
| `*ccb-graph*` | graph.md | 任务图引擎 |
| `*ccb-graph-task*` | graph.md | 任务模型 |
| `*ccb-graph-builder-inputs*` | graph.md | 每个任务构建器声明什么 |
| `*ccb-graph-validation*` | graph.md | 验证 |
| `*ccb-graph-execution*` | graph.md | 执行 |
| `*ccb-graph-parallel*` | graph.md | 并行执行 |
| `*ccb-graph-plan*` | graph.md | 检查计划 |
| `*ccb-graph-summary*` | graph.md | 构建摘要与任务事件 |
| `*ccb-graph-equivalence*` | graph.md | 等价性证明 |
| `*ccb-graph-not-done*` | graph.md | 图刻意不做的事 |
| `*ccb-setup*` | setup.md | 工具链设置 |
| `*ccb-setup-needs*` | setup.md | CCB 需要什么 |
| `*ccb-setup-resolution*` | setup.md | 解析顺序 |
| `*ccb-setup-steps*` | setup.md | ccb setup |
| `*ccb-setup-verify*` | setup.md | 最终验证 |
| `*ccb-setup-upgrade*` | setup.md | --upgrade 与 --print-env |
| `*ccb-setup-proxy*` | setup.md | 需要认证的出口代理 |
| `*ccb-setup-tools*` | setup-tools.md | 安装工具 |
| `*ccb-setup-rules*` | setup-tools.md | 适用于所有工具的规则 |
| `*ccb-setup-jdk*` | setup-tools.md | 安装缺失的 JDK |
| `*ccb-setup-kotlinc*` | setup-tools.md | 安装缺失的 kotlinc |
| `*ccb-setup-ndk*` | setup-tools.md | 安装 NDK |
| `*ccb-setup-r8*` | setup-tools.md | r8 |
| `*ccb-setup-host-tools*` | setup-tools.md | 主机工具 |
| `*ccb-setup-rendiix*` | setup-tools.md | 第三方 Termux 仓库 |
| `*ccb-setup-custom-paths*` | setup-tools.md | 自定义工具路径 |
| `*ccb-setup-download-cache*` | setup-tools.md | 下载缓存 |
| `*ccb-maven*` | maven.md | 远程 Maven 依赖 |
| `*ccb-maven-declare*` | maven.md | 声明依赖 |
| `*ccb-maven-plugins*` | maven.md | 编译器插件 |
| `*ccb-maven-repos*` | maven.md | 仓库 |
| `*ccb-maven-packaging*` | maven.md | 打包类型 |
| `*ccb-maven-pgp*` | maven.md | PGP 校验 |
| `*ccb-maven-transitive*` | maven-resolve.md | 传递依赖 |
| `*ccb-maven-profiles*` | maven-resolve.md | Profiles |
| `*ccb-maven-cache*` | maven-cache.md | 缓存与校验和 |
| `*ccb-maven-hermetic*` | maven-cache.md | 封闭性 |
| `*ccb-maven-lockfile*` | maven-cache.md | 锁文件 |
| `*ccb-maven-limits*` | maven.md | 限制 |
| `*ccb-maven-troubleshooting*` | maven-troubleshooting.md | 故障排查 |
| `*ccb-deps*` | deps.md | `ccb deps` |
| `*ccb-diagnostics*` | diagnostics.md | 诊断代码 |
| `*ccb-check*` | check.md | `ccb check` 与项目告警 |
| `*ccb-apk*` | apk.md | `ccb apk` 与 APK 检查 |
| `*ccb-profiler*` | profiler.md | 构建性能分析与解释器 |
| `*ccb-profiler-profile*` | profiler.md | Profile |
| `*ccb-profiler-explain*` | profiler.md | 解释一个任务 |
| `*ccb-profiler-why*` | profiler.md | 解释一个文件 |
| `*ccb-profiler-cache*` | profiler.md | 缓存解释 |
| `*ccb-profiler-bench*` | profiler.md | Bench |
| `*ccb-profiler-record*` | profiler.md | 上次构建记录 |
| `*ccb-profiler-limits*` | profiler.md | 限制 |
| `*ccb-profiler-tests*` | profiler.md | 测试 |
| `*ccb-panel*` | panel.md | `ccb tui` 项目面板 |
| `*ccb-diagnostics-config*` | diagnostics.md | 配置 |
| `*ccb-diagnostics-toolchain*` | diagnostics.md | 工具链 |
| `*ccb-diagnostics-build*` | diagnostics.md | 构建 |
| `*ccb-diagnostics-analysis*` | diagnostics.md | 分析 |
| `*ccb-diagnostics-device*` | diagnostics.md | 设备 |
| `*ccb-modules*` | modules.md | 库模块 |
| `*ccb-modules-config*` | modules.md | 配置 |
| `*ccb-modules-graph*` | modules.md | 图规则 |
| `*ccb-modules-flow*` | modules.md | 构建流程 |
| `*ccb-modules-r*` | modules.md | R 语义 |
| `*ccb-modules-incremental*` | modules.md | 增量构建 |
| `*ccb-modules-limits*` | modules.md | 限制 |
| `*ccb-library*` | library.md | 独立库项目 |
| `*ccb-library-config*` | library.md | 声明库项目 |
| `*ccb-library-aar*` | library.md | AAR 内容 |
| `*ccb-library-consume*` | library.md | 通过路径消费库 |
| `*ccb-library-r*` | library.md | 资源合并与命名空间 |
| `*ccb-library-check*` | library.md | `ccb check` 报告库 |
| `*ccb-device*` | device-setup.md | 连接设备 |
| `*ccb-device-wireless*` | device-setup.md | 通过 Tailscale 无线调试 |
| `*ccb-device-no-device*` | device-setup.md | 无设备连接时 |
| `*ccb-device-notes*` | device-setup.md | 说明 |
| `*ccb-json*` | json-protocol.md | JSON 协议 |
| `*ccb-json-build-events*` | json-protocol.md | 构建事件 |
| `*ccb-json-diagnostics*` | json-protocol.md | 诊断 |
| `*ccb-json-commands*` | json-protocol.md | 其他命令 |
| `*ccb-json-explain*` | json-protocol.md | --explain 与 --dry-run |
| `*ccb-mcp*` | mcp.md | 面向 LLM 的 MCP 服务器 |
| `*ccb-tui*` | tui.md | 终端 UI 库 |
| `*ccb-tui-model*` | tui.md | 帧模型 |
| `*ccb-tui-modules*` | tui.md | 模块 |
| `*ccb-tui-pipeline*` | tui.md | 渲染流水线 |
| `*ccb-tui-ansi*` | tui.md | ANSI 子集 |
| `*ccb-tui-input*` | tui.md | 输入 |
| `*ccb-tui-resize*` | tui.md | 尺寸调整与信号 |
| `*ccb-tui-limits*` | tui.md | 不做的事 |
| `*ccb-tui-tests*` | tui.md | 测试 |
| `*ccb-watch*` | watch.md | `ccb watch` 按保存重建 |
