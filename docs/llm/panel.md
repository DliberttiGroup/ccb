<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/panel.md. -->

# `ccb tui`

[文档索引](index.md)

*ccb-panel*

`ccb tui` 为当前项目打开项目面板。裸 `ccb` 仍打印用法——面板是 `ccb tui`，不是裸 `ccb`。

## 视图

五个视图，按顺序排列。`tab` 循环切换；每个视图保留自己的光标。首行列出各视图并高亮当前视图；第二行显示项目名、视图、行数和最近一次构建/检查的状态。

| 视图 | 显示内容 |
| ---- | ---- |
| Tasks | 按计划顺序的构建任务：状态、耗时、`skip_reason` |
| Diagnostics | 当前 `ccb_diag_list`，可用 `f` 过滤 |
| Modules | 库模块，带每个模块的任务扇入数 |
| Dependencies | 已解析的 Maven 图，仅顶层（直接）条目 |
| Cache | 缓存清单摘要：条目数、大小、最近一次验证 |

Tasks：每个图任务一行（`compile-code`、`dex` 等）。状态来自图引擎（`waiting`、`ready`、`running`、`done`、`failed`、`cancelled`）；跳过的任务显示 `skipped` 加原因，不显示耗时。从未运行的任务显示 `-`。

Diagnostics：每个诊断一行（`CODE  file:line  message`）。引擎诊断（`CCB-E*`）用错误样式渲染。`f` 循环过滤：全部、项目检查（`CCB-P*`）、引擎（`CCB-E*`）。

Modules：每个 `[modules.<name>]` 一行：名字、包名、其 `module-<name>` 任务的状态、扇入数——直接依赖它的任务数。单模块项目只显示一行说明。

Dependencies：每个直接 Maven 坐标一行（`group:artifact:version  packaging`）。不列出传递条目。Maven 依赖未解析（缓存缺失——先运行 `ccb check`）时显示一行说明；没有 Maven 依赖的项目同样显示说明。

Cache：`build/ccb-cache.json` 的五行：步骤条目、文件条目、清单大小（字节）、最近一次验证、工具指纹。最近一次验证是清单文件的 mtime：每次构建都会原子重写清单，因此其 mtime 就是最近一次验证。尚无清单（还未构建过）时只显示一行。

## 按键

| 按键 | 动作 |
| ---- | ---- |
| `j` / 下箭头 | 选中项下移（钳制） |
| `k` / 上箭头 | 选中项上移（钳制） |
| `tab` | 切换到下一个视图 |
| `b` | 构建（与 CLI 调用的 `ccb_pipeline_build` 相同） |
| `c` | 重新运行检查，刷新 Diagnostics |
| `f` | 循环切换 Diagnostics 过滤器 |
| `q` 或 Ctrl-C | 退出，恢复终端 |
| 其他 | 忽略 |

v1 没有鼠标。

## 面板内的构建与检查

`b` 会挂起面板：恢复终端，带着正常输出运行构建，然后重新打开面板。Tasks 视图随后显示该次构建的状态、耗时和跳过原因（从构建摘要应用而来）；Cache 视图重新加载；状态行显示 `built <path>`、`up to date: <path>` 或 `build failed`。构建失败时，诊断先打印到终端，面板再重新打开。构建期间按 Ctrl-C 会结束面板，与结束 CLI 构建一样。面板从不自己运行构建：一套实现，两个界面。

`c` 就地重新运行分析（不挂起：分析不打印任何内容），刷新 Diagnostics；状态行显示错误/告警数。

## 逻辑树视图（`--trace` / `--screen`）

给了 `--trace FILE` 或 `--screen NAME` 时，`ccb tui` 打开实时逻辑树面板，而不是五视图面板。

一个屏幕列表、一个详情窗格、内联诊断：

- 按项目顺序列出屏幕，标出入口屏幕。
- 选中屏幕的出边（按钮、目标、参数、分支）、入边与分支选择。
- 分析核心的诊断，内联显示在树下。
- 给了 `--trace` 时显示 trace 覆盖：trace 走过哪些边、选中了哪些分支条目。

编辑 flow 文件、布局或 `ccb.toml` 后会重新发布树，视图在光标下更新。选中项跟随被选屏幕的名字（仍存在时），否则钳制到之前的索引。树视图内没有构建、检查或监听操作：在命令行运行它们；项目变化时树会重新发布。

## 选项

| 选项 | 含义 |
| ---- | ---- |
| `--trace FILE` | 打开树视图；应用 trace 覆盖（与 `ccb lsp` 接受的是同一文件） |
| `--screen NAME` | 打开树视图；打开时选中该屏幕 |
| `--config PATH` | 用该 `ccb.toml`，不向上搜索 |

## 退出码

| 情况 | 退出码 |
| ---- | ---- |
| 干净退出（`q`、Ctrl-C、stdin EOF） | 0 |
| 构建后终端无法重新打开 | 1 |
| `--screen` 指定的屏幕不存在 | 1 |
| 服务端从未发布树就结束 | 1 |
| 服务端发布后结束 | 1 |
| 用法错误、无 `ccb.toml`、不是终端、服务端无法启动 | 2 |

`--screen` 错误时，在 stderr 列出可用的屏幕，与纯文本渲染一致。

## 工作原理

每个视图都是纯函数，根据引擎数据构建一个 `ccb_tui_screen` 帧——见 `src/ccb_panel.{h,c}` 和 [tui.md](tui.md)。数据源都由面板借用，构建或检查后刷新：

- Tasks：`ccb_pipeline_graph_build` 得到的任务图（仅配置，无需工具链——与 `ccb graph` 打印的是同一张图）。
- Diagnostics：`ccb_analyze_project` + `an_project_diagnose`——分析核心的列表，见 [check.md](check.md)。
- Dependencies：仅缓存的 Maven 解析（`readonly`，不下载）。
- Cache：`build/ccb-cache.json` 清单，每次构建后重新加载。

树视图从不自己解析项目。它把 `ccb lsp` 作为子进程启动，通过其 stdin/stdout 进行 JSON-RPC 通信，只渲染服务端发布的内容——静态树加 trace 覆盖，均带来源标记。服务端与编辑器对话的是同一个。树视图渲染纯文本；`ccb_tui` 的 cell/diff 库是独立的一层，见 [tui.md](tui.md)。每次退出时，树视图先关闭服务端（shutdown + exit、有界等待、SIGKILL 兜底），再恢复终端。

## 非终端使用

`ccb tui` 需要终端：stdin 与 stdout 都必须是 TTY。管道或重定向的 stdio 以退出码 2 退出，报错 `requires a terminal`，永不挂起。面板没有 `--json` 形式，也没有纯文本转储模式；树的数据形式是 LSP 服务端的 `ccb/publishTree` 通知（见 `src/ccb_analyze_tree.h`）。

## 已知限制

- 构建期间没有实时进度：构建在恢复的终端上运行，Tasks 视图在构建结束时更新。
- Dependencies 只显示直接条目；Modules 只显示 `[modules.<name>]`（不列出路径库）。
- Cache 的“最近一次验证”是清单文件的 mtime，不是记录的时间戳。
- 树视图只显示逻辑树。发布新树时会整体替换；没有按屏幕的增量更新。服务端只加载 flow 文件，从不加载真实 Kotlin 或布局 XML，因此真实布局几何告警（P1003/P1004/P1009）不会出现在这里，见 [check.md](check.md#已知限制)。
- 终端在 Termux 上的行为仍与 walk 模式时一样未经证实（raw 模式 + 输出处理），直到在手机上验证——实时检查靠用户手机，不是 CI。
