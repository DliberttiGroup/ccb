<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/check.md. -->

# `ccb check`

[文档索引](index.md)

*ccb-check*

`ccb check` 先校验配置与工具链，再报告静态分析核心给出的项目告警。一个命令，两个部分：工具链部分会让命令失败，告警部分不会（除非存在分析错误）。

## 退出码

| 情况 | 退出码 |
| ---- | ---- |
| 配置无效 | 2 |
| 工具链缺失 / 版本错误 | 3 |
| 分析错误（`CCB-P1005`、`CCB-P1008`） | 1 |
| 仅有告警，且带 `--warnings-as-errors` | 1 |
| 仅有告警，或干净 | 0 |

优先级：先遇到的失败为准（配置先于工具链，工具链先于分析）。即使工具链缺失也会打印告警：分析不需要 SDK，因此在 SDK 解析之前运行。

## 输出

- 人类可读模式：工具链报告在 stdout，诊断在 stderr，带 `error[CODE]` 前缀（包括告警——按代码和退出码判断通过/失败，不要按此前缀；见[诊断](diagnostics.md)）。
- `--json`：一个 `check` 对象。存在分析错误时 `"ok"` 为 false；带 `--warnings-as-errors` 且存在任何告警时也为 false；分析适用时 `"diagnostics"` 包含分析诊断（`code`、`phase`、`message`、`file`、`line`）。没有 flow 草图也没有 Kotlin 源码的项目根本没有 `"diagnostics"` 键：分析不适用，不是失败。

## 平台回退

`check` 先为 `compile_sdk` 解析 `android.jar`。该平台未安装时，改用已安装的、比它新的最新平台（compile_sdk 35 的项目用 android-36），并报告出来：

- 人类可读模式：一行 `platform: android-36`，外加一条注明缺失的 compile_sdk 的说明。
- `--json`：`"platform":"android-36"`。

更旧的平台永远不能满足更新的 compile_sdk。没有达到或超过 compile_sdk 的平台时，以 `CCB-E2003` 失败（退出码 3）。

## 告警

每个告警都是共享 `ccb_diag_list` 中的一条诊断——与 LSP 在编辑器中发布的同一个列表。新增一个告警意味着新增一个检查函数、一个代码、一个测试。

| 代码 | 告警 | 来源 |
| ---- | ---- | ---- |
| CCB-P1003 | 方框重叠 | 真实布局几何 |
| CCB-P1004 | 方框超出内部边界 | 真实布局几何 |
| CCB-P1009 | 文本被裁剪到方框内 | 真实布局几何 |
| CCB-P1006 | 不可达屏幕，没有任何导航指向它 | 导航图 |
| CCB-P1016 | 未解析的 `@string/` / `@layout/` / `@drawable/` 引用 | 资源表 |
| CCB-P1013 | 未使用的字符串资源 | 资源表 |
| CCB-P1013 | 未使用的布局资源 | 资源表 |
| CCB-P1013 | 未使用的 drawable 资源 | 资源表 |
| CCB-P1005 | 导航到未知屏幕（错误） | 导航图 |
| CCB-P1008 | 重复的屏幕名（错误） | 导航图 |

代码的完整含义：[诊断](diagnostics.md)。其他分析代码（flow 解析、处理函数、trace）在触发时也会打印在这里；上表是本命令针对的告警集合。

## 布局几何：静态近似

P1003/P1004/P1009 只在真实布局的方框上运行。仅有 flow 的屏幕没有几何，因此永远不会误报。几何根据布局 XML、对照手机视口（默认 390×844）以 dp 为单位计算。规则：

- `layout_width` / `layout_height`：字面量 `Ndp` 就是 N，`match_parent` 填满父容器，`wrap_content` 按绘制文本定宽（与裁剪检查用同一度量）。其他值——`0dp`、`@dimen/...`、未知单位——不带几何，该方框会被跳过，永远不告警。
- `layout_margin`（以及各边的 margin）会偏移方框；margin 可以把方框推出屏幕（P1004）。
- `LinearLayout` 垂直或水平堆叠子元素。其他容器把子元素都放在原点（FrameLayout 语义），因此真正重叠的兄弟元素会触发 P1003。
- 不建模的内容：ConstraintLayout 约束、RelativeLayout 规则、权重、gravity、RTL。依赖这些的布局得到的是近似几何；把那里的告警当作提示去看，而不是定论。

## 未使用的资源（CCB-P1013）

已定义但没有任何引用时告警，每种资源每个项目最多 10 条诊断：

- 字符串：在 `strings.xml` 中定义。计入的引用：组件标签（`android:text` 与 flow 标签）、Kotlin 中的 `R.string.<name>`，以及 manifest 或任何 res XML 文件中的 `@string/<name>`（hint、content description、导航图标签）。
- 布局：`res/layout` 或任何 `res/layout-*` 目录下的文件定义（每个名字只记一次，因此 `layout` 与 `layout-land` 变体算一个）。计入的引用：Kotlin 中的 `R.layout.<name>`（包括 `setContentView`），以及 manifest 或任何 res XML 文件中的 `@layout/<name>`（例如 `<include>`）。
- Drawable：`res/drawable` 或任何 `res/drawable-*` 目录下的文件定义（任意扩展名；名字是文件名去掉扩展名，`.9.png` 整体去掉）。计入的引用：Kotlin 中的 `R.drawable.<name>`，以及 manifest 或任何 res XML 文件中的 `@drawable/<name>`（`android:src`、`android:background`、应用图标）。

## 未解析的 `@layout/` 与 `@drawable/` 引用（CCB-P1016）

已使用但没有定义的布局或 drawable 名字告警，每种资源每个项目最多 10 条诊断——与未解析的 `@string/` 引用和格式错误的资源条目共用同一代码。这些引用来自纯文本扫描（Kotlin 中的 `R.layout` / `R.drawable`，manifest 与每个 res XML 文件中的 `@layout/` / `@drawable/`），因此注释中的引用也可能告警；这是扫描方式的代价，不是代码的定论。

## 代码映射说明

post-preview 计划把四个新检查编号为 P1010–P1013。但 P1010–P1012 已被占用（flow 解析错误、未找到屏幕、未知的 Kotlin 结构），因此计划中的检查改用已有的代码——没有任何代码被重编号：

| 计划 | 实际 |
| ---- | ---- |
| P1010 死屏幕 | CCB-P1006 不可达屏幕 |
| P1011 未解析的资源 | CCB-P1016 未解析的 `@string/` / `@layout/` / `@drawable/` |
| P1012 未知的导航目标 | CCB-P1005 未知屏幕（错误） |
| P1013 未使用的资源 | CCB-P1013 未使用的字符串、布局与 drawable 资源 |

`@drawable/` 与 `@layout/` 引用的解析方式与 `@string/` 相同：P1016 覆盖这三者。

## 演示 fixture

`tests/fixtures/preview/check-demo/` 是一个纯真实代码项目，每种告警各有一条：P1003、P1004、P1009、P1006、P1016，以及 P1013 三条（未使用的字符串、布局、drawable）。在那里运行 `ccb check` 的退出码为 0（告警只是建议）；`ccb check --warnings-as-errors` 的退出码为 1。`examples/hello` 有 Kotlin 源码，分析适用且干净，`ccb check` 不多报告任何内容。

## 已知限制

- LSP 从磁盘加载真实 Kotlin 与布局 XML，因此它发布的诊断与 CLI 相同——但对真实代码、布局 XML 或导航图 XML 的未保存编辑器修改要保存后才生效，不是在按键时（flow 文件用打开的文档；其余一律读磁盘）。
- 注释中的 `@layout/` 或 `@drawable/` 引用可能触发 P1016：这些引用来自纯文本扫描（见上）。
