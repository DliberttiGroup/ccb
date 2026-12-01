<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/tui.md. -->

# 终端 UI 库（ccb_tui）

*ccb-tui*

一个极简的 C 终端 UI 库，只用 libc，不用 ncurses，不用 terminfo 数据库。它还没有已发布的消费者：曾用它的预览渲染引擎已删除，`ccb tui` 面板渲染纯文本，不用这个库，见 [panel.md](panel.md)。布局由调用方负责；这个库只绘制 cell。

## 模型

*ccb-tui-model*

声明式、基于帧，不是 curses 风格。调用方构建一帧——一个 cell 网格，纯数据——交给库；库把它与上一帧做 diff，只把变化的 cell 以 ANSI 发出。相同的屏幕输入，每次产生相同的字节。没有全局状态，没有窗口、面板或表单，没有 widget 工具包。

一个 cell 是一个终端列：一个 Unicode 码点（UTF-8）加一个样式（fg、bg、粗体/暗淡/斜体/下划线/反色/删除线）。颜色按 cell 独立（没有颜色对注册表）：默认、16 色 ANSI、256 色或 24 位 RGB。宽字符（占 2 列）占据它的 cell 加一个延续 cell，延续 cell 从不单独绘制。一个 cell 高约为宽的两倍（`CCB_TUI_CELL_W_UNITS` 1、`CCB_TUI_CELL_H_UNITS` 2）——调用方做 dp→cell 缩放时用这两个单位补偿；库本身从不缩放。

## 模块

*ccb-tui-modules*

各负其责，`src/` 下每个模块一个 `.h`/`.c` 对：

| 模块 | 做什么 | 不做什么 |
| --- | --- | --- |
| `ccb_tui_cell` | cell 类型、UTF-8 编解码、显示宽度表（UAX #11） | 无 I/O，无终端状态 |
| `ccb_tui_screen` | 帧：cell 网格、put/box/line/fill、半块 cell、纯文本转储 | 无 I/O，无转义序列 |
| `ccb_tui_diff` | 纯函数：旧屏幕 + 新屏幕 → ANSI 字节 | 无终端状态，无写入 |
| `ccb_tui_term` | 唯一接触终端的模块：raw 模式、备用屏幕、DEC 模式、尺寸调整、呈现 | 无绘图，无输入解析 |
| `ccb_tui_input` | 字节流 → 按键/粘贴事件（状态机、ESC 超时、kitty 键盘、括号粘贴） | 无终端模式 |
| `ccb_tui_style` | 语义样式（边框、标题、选中、错误）、SGR 发出、颜色量化 | 无屏幕，无终端 |

## 流水线

*ccb-tui-pipeline*

```
构建帧（screen）-> 与上一帧 diff -> 一次 write()
```

应用每 tick 构建一帧新帧，然后调用 `ccb_tui_term_present()`，它做 diff，把字节包进 DEC 2026 同步输出（光标隐藏），发出一次 `write()`。帧不变时什么都不写。尺寸调整，或尺寸不同的帧，会强制全量重绘（与空白屏幕做 diff）。给管道的文本输出走 `ccb_tui_screen_dump()`，永不走终端路径。

## ANSI 子集

*ccb-tui-ansi*

硬编码的类 xterm 转义；不读 terminfo。

- 光标：`ESC[H`（home）、`ESC[<r>;<c>H`（CUP）、`ESC[<n>C` / `ESC[<n>D`（短跳）、CR/LF（下一行第 0 列）。
- 擦除：`ESC[K`（清除到行尾，背景为默认时用于尾部空白段）。
- 样式：`ESC[...m`（每次变化一个组合 SGR，用修饰符 diff 而不是全量重置）；颜色为 `30–37` / `90–97`（16 色）、`38;5;n` / `48;5;n`（256 色）、`38;2;r;g;b` / `48;2;r;g;b`（真彩色）、`39`/`49`（默认）。帧末用 `ESC[0m` 重置。
- 模式：`ESC[?1049h/l`（备用屏幕）、`ESC[?25l/h`（光标隐藏/显示）、`ESC[?2004h/l`（括号粘贴）、`ESC[?2026h/l`（同步输出）、`ESC[>3u` / `ESC[<u`（kitty 键盘标志 1|2，可选开启）。

不识别某个模式的终端会忽略它，因此 DEC 2026 与括号粘贴无条件发出。颜色级别只根据环境决定一次：`COLORTERM` 含 `truecolor`/`24bit` → RGB；`TERM` 含 `256color` → 256；其他 `TERM`（除 `dumb` 外）→ 16；设置了 `NO_COLOR`（任何值）或 `TERM=dumb` → 无。`$TERM` 本身永远不作为真彩色的依据。RGB 在发出时量化到当前级别（256 色用 6×6×6 立方体 + 灰度，ANSI 用最近的 16 色）。

## 输入

*ccb-tui-input*

按键以字节流到达，由状态机解析：纯 UTF-8 字符、控制字节（`Ctrl+字母`、Enter、Tab、Backspace）、传统 `ESC [ …` / `ESC O …` 序列（方向键、Home/End、PgUp/PgDn、Insert/Delete、F1–F12、Shift-Tab），以及 kitty 键盘协议（`CSI … u`，标志 1|2：无歧义的码点与按下/重复/释放事件类型）。单个 `ESC` 用 50 ms 超时区分——之后无输入就是一个 Esc 键。括号粘贴作为一个粘贴事件到达（字面文本，永不解释为按键）。v1 会消费并忽略 SGR/X10 鼠标报告与焦点事件。修饰键来自 CSI 参数（`1 +` Shift/Alt/Ctrl/Super 位掩码）。

## 尺寸调整与信号

*ccb-tui-resize*

`SIGWINCH` 经 self-pipe 投递：处理函数只写一个字节；poll 循环做 `ioctl`、重新分配、完全重绘。每次呈现时也会重新查询尺寸，作为兜底。启动时尺寸为 `0x0` 则回退到 `80x24`。`SIGINT`/`SIGTERM`/`SIGHUP`/`SIGQUIT` 作为中断事件到达（应用关闭终端并退出）；`Ctrl-Z` 在 poll 循环内处理——恢复终端、进程停止，继续时重新进入终端。`atexit` 处理函数会在进程未关闭终端就退出时恢复终端。同时最多打开一个终端。

## 不做的事

*ccb-tui-limits*

- 没有布局引擎、widget、窗口或图层。调用方在 diff 之前先合成为一个缓冲区。
- 没有鼠标处理（报告会被丢弃）、没有焦点跟踪、没有滚动区域、没有插入/删除行规划——尺寸调整由全量重绘覆盖。
- 没有字素簇：每个 cell 一个码点，组合标记在 v1 会被丢弃。宽度不明的字符按窄字符处理。
- 没有终端探测：能力来自环境，不是查询（尺寸除外）。
- Termux 的行为（kitty 键盘、DEC 2026、软键盘尺寸调整）在手机上测试之前都未经探测——上面通用规则适用，但没有任何 Termux 专属内容经过验证。

## 测试

*ccb-tui-tests*

`tests/test_tui.c`（`fast;tui`）：cell 编解码与宽度、样式解析与 SGR 字节、屏幕操作（文本、方框、裁剪、尺寸调整、填充、半块）、diff 输出的精确字节串（相同帧 → 零字节、单 cell 变化、连续段、间隙、样式变化、宽字符、尾部空白 EL）、输入解析（全部按键形式、kitty、粘贴、鼠标丢弃、单个 ESC 超时），以及用 pty 测试终端本身（打开、呈现、不变帧静默、尺寸调整、按键事件、拒绝第二次打开）。
