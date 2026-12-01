<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/panel.md. -->

# `ccb tui`

[文档索引](index.md)

*ccb-panel*

`ccb tui` 为当前项目打开实时逻辑树面板。裸 `ccb` 仍打印用法——面板是 `ccb tui`，不是裸 `ccb`。

## 显示内容

一个屏幕列表、一个详情窗格、内联诊断：

- 按项目顺序列出屏幕，标出入口屏幕。
- 选中屏幕的出边（按钮、目标、参数、分支）、入边与分支选择。
- 分析核心的诊断，内联显示在树下。
- 给了 `--trace` 时显示 trace 覆盖：trace 走过哪些边、选中了哪些分支条目。

编辑 flow 文件、布局或 `ccb.toml` 后会重新发布树，视图在光标下更新。选中项跟随被选屏幕的名字（仍存在时），否则钳制到之前的索引。

## 按键

| 按键 | 动作 |
| ---- | ---- |
| `j` / 下箭头 | 选中项下移（钳制） |
| `k` / 上箭头 | 选中项上移（钳制） |
| `q` 或 Ctrl-C | 退出，恢复终端 |
| 其他 | 忽略 |

v1 没有鼠标。面板内没有构建、检查或监听操作：在命令行运行它们；项目变化时树会重新发布。

## 选项

| 选项 | 含义 |
| ---- | ---- |
| `--trace FILE` | 应用 trace 覆盖（与 `ccb lsp` 接受的是同一文件） |
| `--screen NAME` | 打开时选中该屏幕 |
| `--config PATH` | 用该 `ccb.toml`，不向上搜索 |

## 退出码

| 情况 | 退出码 |
| ---- | ---- |
| 干净退出（`q`、Ctrl-C、stdin EOF） | 0 |
| `--screen` 指定的屏幕不存在 | 1 |
| 服务端从未发布树就结束 | 1 |
| 服务端发布后结束 | 1 |
| 用法错误、无 `ccb.toml`、不是终端、服务端无法启动 | 2 |

`--screen` 错误时，在 stderr 列出可用的屏幕，与纯文本渲染一致。

## 工作原理

面板从不自己解析项目。它把 `ccb lsp` 作为子进程启动，通过其 stdin/stdout 进行 JSON-RPC 通信，只渲染服务端发布的内容——静态树加 trace 覆盖，均带来源标记。服务端与编辑器对话的是同一个。显示的诊断来自分析核心，见 [check.md](check.md)。面板渲染纯文本；`ccb_tui` 的 cell/diff 库是独立的一层，见 [tui.md](tui.md)。每次退出时，面板先关闭服务端（shutdown + exit、有界等待、SIGKILL 兜底），再恢复终端。

## 非终端使用

`ccb tui` 需要终端：stdin 与 stdout 都必须是 TTY。管道或重定向的 stdio 以退出码 2 退出，报错 `requires a terminal`，永不挂起。面板没有 `--json` 形式，也没有纯文本转储模式；树的数据形式是 LSP 服务端的 `ccb/publishTree` 通知（见 `src/ccb_analyze_tree.h`）。

## 已知限制

- 面板只显示逻辑树。没有构建任务、模块、依赖或缓存视图。
- 它渲染纯文本（每 tick 清屏 + 重绘），不用 `ccb_tui` 的帧：cell/diff 库目前未被面板使用。终端在 Termux 上的行为仍与 walk 模式时一样未经证实（raw 模式 + 输出处理），直到在手机上验证——实时检查靠用户手机，不是 CI。
- 发布新树时会整体替换；没有按屏幕的增量更新。
- 服务端只加载 flow 文件，从不加载真实 Kotlin 或布局 XML，因此真实布局几何告警（P1003/P1004/P1009）不会出现在这里，见 [check.md](check.md)。
