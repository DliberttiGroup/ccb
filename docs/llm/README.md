<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file explains the layout of docs/llm/. -->

# CCB LLM 文档布局

本文档说明 `docs/llm/` 目录的布局。人类可读的英文文档位于 `docs/`；本目录是其中文版本，内容与英文版相同，供 LLM / AI 代理阅读。每个中文文档开头都有一行英文注释，注明它对应的英文原文。

## 文件对照

| LLM 文档（中文） | 人类文档（英文） | 内容 |
|---|---|---|
| `docs/llm/README.md` | `README.md`（仓库根目录） | 本布局说明；项目总览见英文 README。英文 README 中的 init 默认值：未传 `--package` / `--name` 时，`init` 脚手架的名称为 `hello`、包为 `com.example.hello`，与目录名无关 |
| `docs/llm/index.md` | `docs/index.md` | 文档索引、入口与参考表、全部小节标签 |
| `docs/llm/setup.md` | `docs/setup.md` | 通过 `ccb setup` 配置工具链、解析顺序、setup 步骤、最终验证、`--upgrade`/`--print-env`、代理限制 |
| `docs/llm/setup-tools.md` | `docs/setup-tools.md` | 安装缺失的 JDK、kotlinc、NDK、r8、主机工具、第三方 Termux 仓库、自定义工具路径、下载缓存 |
| `docs/llm/build.md` | `docs/build.md` | 构建流水线、dex、AAB、缓存、可复现构建、已知限制 |
| `docs/llm/graph.md` | `docs/graph.md` | 任务图引擎：任务模型、验证、计划、构建摘要 |
| `docs/llm/cache-fingerprints.md` | `docs/cache-fingerprints.md` | 指纹表：任务 → 指纹输入、配置覆盖、经 test_cache_meta 对照代码验证 |
| `docs/llm/reproducibility.md` | `docs/reproducibility.md` | 可复现性契约：保证的输入/输出、未保证的部分、如何验证、已知缺口 |
| `docs/llm/build-daemon.md` | `docs/build-daemon.md` | 可选加入的 kotlinc daemon、空闲关闭、回退、实测耗时 |
| `docs/llm/build-release.md` | `docs/build-release.md` | 静态 + stripped 发布二进制、实测大小 |
| `docs/llm/build-tests.md` | `docs/build-tests.md` | 运行测试套件、fast/slow 标签、CI |
| `docs/llm/diagnostics.md` | `docs/diagnostics.md` | CCB-E、CCB-P 诊断代码完整目录与退出码 |
| `docs/llm/check.md` | `docs/check.md` | `ccb check`：配置 + 工具链校验与项目告警 |
| `docs/llm/apk.md` | `docs/apk.md` | `ccb apk`：检查一个 APK——大小、manifest、签名、对齐、dex |
| `docs/llm/profiler.md` | `docs/profiler.md` | 构建性能分析与解释器：`--profile`、`explain`、`cache explain`、`bench` |
| `docs/llm/panel.md` | `docs/panel.md` | `ccb tui`：项目面板（任务、诊断、模块、依赖、缓存） |
| `docs/llm/json-protocol.md` | `docs/json-protocol.md` | `--json` 事件流、`--explain` 与 `--dry-run` |
| `docs/llm/mcp.md` | `docs/mcp.md` | `ccb mcp`：面向 LLM 的 MCP 服务器（stdio 上的 JSON-RPC） |
| `docs/llm/modules.md` | `docs/modules.md` | 声明库模块、图规则、构建流程、R 语义、增量构建、限制 |
| `docs/llm/library.md` | `docs/library.md` | 独立库项目、路径/Maven 消费、资源合并与命名空间、`check` 报告 |
| `docs/llm/maven.md` | `docs/maven.md` | 声明 Maven 坐标、PGP 验证、编译器插件、仓库、打包类型、限制 |
| `docs/llm/maven-resolve.md` | `docs/maven-resolve.md` | Maven 解析：传递依赖、Profiles |
| `docs/llm/maven-cache.md` | `docs/maven-cache.md` | Maven 缓存、封闭性、锁文件 |
| `docs/llm/maven-troubleshooting.md` | `docs/maven-troubleshooting.md` | 按诊断代码排查 Maven 故障 |
| `docs/llm/deps.md` | `docs/deps.md` | `ccb deps`：已解析依赖树、冲突、`--why` |
| `docs/llm/tui.md` | `docs/tui.md` | 终端 UI 库：cell、diff、输入、终端 |
| `docs/llm/device-setup.md` | `docs/device-setup.md` | 通过 Tailscale 无线调试连接设备、adb 安全、无设备时的行为 |
| `docs/llm/watch.md` | `docs/watch.md` | `ccb watch`：按保存重建 |

## 未翻译的文件

- `requirement.md`（仓库根目录）：唯一的英文规范，特意不翻译；它是权威的规格说明。

## 约定

- 每个中文文档开头都有一行英文注释，说明它是 LLM 工具文档，以及它对应的英文原文。
- 正文为简体中文；代码块、命令、标识符、文件路径和错误代码（如 `CCB-E1001`）保持英文原文，不翻译。
- 标题与英文原文一一对应，顺序相同；英文原文删除的小节，中文版同样删除；英文原文新增的小节，中文版同样新增。
- 工具术语按标识符保留英文（如 daemon、minify、dexcheck）；`minification` 译为精简。
- 如中英文版本出现不一致，以英文人类文档和 `requirement.md` 为准。
