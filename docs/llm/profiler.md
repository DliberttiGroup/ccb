<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/profiler.md. -->

# 构建性能分析与解释器

[文档索引](index.md) · [构建](build.md) · [任务图](graph.md)

*ccb-profiler*

解释某个任务为何运行或跳过，以及构建时间花在了哪里。四个命令，一个记录文件。

| 命令 | 回答的问题 |
| ---- | -------- |
| `ccb build --profile` | 上次构建的时间花在了哪里？ |
| `ccb explain <task>` | 该任务在上次构建中为何运行或跳过？ |
| `ccb explain --why <file>` | 哪些任务依赖这个文件？ |
| `ccb cache explain <task>` | 下次构建时该任务会被缓存吗？ |
| `ccb bench [target]` | 参考构建耗时多少？ |

`--explain`（构建标志）是另一回事：它在构建前打印运行/跳过计划。`ccb explain` 报告已经发生的构建。见 [json-protocol.md](json-protocol.md)。

## Profile

*ccb-profiler-profile*

`ccb build --profile` 在构建后打印一张表（仅人类可读模式）。行是计划顺序的任务，按墙钟时间从大到小排。列：任务、墙钟时间、占总时间的份额、classpath 大小（仅编译任务）。

```
profile (total 5269 ms, 16 tasks):
  task          time   share  classpath
  compile-code  5211 ms  98.9%  42 entries, 18.0 MiB
  config          41 ms   0.8%  -
  dex             12 ms   0.2%  -
```

时间来自图执行器；不运行额外的测量代码。classpath 大小统计条目数与字节数（jar + class 目录），用流水线所用的同一个构建器；`-` 表示该任务没有 classpath。跳过的任务保留其耗时（未知时时间为 `-`）与份额。相同的行以 `profile` 数组形式出现在 `build_done` / `build_summary` JSON 中：`{"id","duration_ms","skipped","share_pct","classpath_entries","classpath_bytes"}`（未知时 `share_pct` 与 classpath 字段为 `null`）。

Profile 只针对真实构建。`--explain` 与 `--dry-run` 不打印 profile。构建失败时同样打印该表。

## 解释一个任务

*ccb-profiler-explain*

`ccb explain <task>` 读取上次构建记录（见下）与任务图。输出是一行结论加证据：

```
compile-code: ran on the last build (5211 ms)
  changed inputs (fingerprint mismatch):
    src/main/kotlin/com/example/hello/MainActivity.kt
  cache: step 'compile-code' fingerprint aaaa…...
```

- 跳过的任务：`skipped on the last build (reason)`，附记录的 `skip_reason`。
- 运行过的任务：列出该次构建中记录的变化输入（若有）。一个任务也可能在自身输入未变的情况下运行——上游输出变了、输出缺失、或工具链变了。输出会明说这一点，不猜测。
- 失败 / 取消的任务：状态加耗时（若已知）。
- 每个任务还会得到一行步骤指纹（前 12 个十六进制字符），或它没有单一指纹的原因（常驻任务、扇出任务、未记录的步骤）。

退出码：0 找到任务，1 尚无构建记录，2 未知任务或用法错误。`--json` 时事件为 `explain`，含 `changed_inputs`、`step`、`step_fingerprint`。

`explain` 在以下情况把一个变化的文件归属到任务：该文件是已声明的输入，或位于已声明的目录输入之下（编译任务声明的是源码目录，不是单个文件）。路径按项目根目录归一化，相对与绝对形式都能匹配。

## 解释一个文件

*ccb-profiler-why*

`ccb explain --why <file>` 按执行顺序列出依赖该文件的任务。复用图的受影响任务计算，目录输入展开规则与 `explain` 相同：

```
tasks fed by src/main/kotlin/com/example/hello/MainActivity.kt:
  compile-code
  dex
```

没有任何任务声明该文件时，打印 `no tasks feed on <file>`，退出 0。`--json` 时事件为 `explain_why`，含 `file` 与 `tasks`。

## 缓存解释

*ccb-profiler-cache*

`ccb cache explain <task>` 根据缓存清单（`build/ccb-cache.json`）预测下次构建，不实际构建。它把任务的已声明输入与清单实时比对：变化、新增、缺失的输入按相对路径列出。输出：

```
compile-code: would rebuild
  step 'compile-code': fingerprint aaaa…...
  toolchain: unchanged
  inputs: 1 changed, 0 new, 0 missing
    changed: src/main/kotlin/com/example/hello/MainActivity.kt
```

结论为 `cached` 的条件：每个指纹都已记录，没有输入变化 / 新增 / 缺失，且工具链匹配（或无法解析——此时报告 `not compared`）。常驻任务（`config`、`dexcheck`）与无缓存可言的任务只打印两行结论。`--json` 时事件为 `cache_explain`，含 `cached`（布尔）、`steps`（键 → 短指纹或 `null`）、`tool`（`match` / `changed` / `unknown`）、`reasons` 与三份输入列表。

与 `ccb graph` 相同的限制：Maven 解析的 jar 与插件 jar 不是已声明的输入，因此由它们引起的重建不会为该任务报告变化的输入。见 [graph.md](graph.md)。

## Bench

*ccb-profiler-bench*

`ccb bench [all|hello|showcase|modules N] [results-file]` 以当前二进制运行 `benchmarks/bench-builds.sh`，并透传其输出。`modules` 需要大于 0 的数量。CLI 不支持 `modules` 加自定义结果文件——直接调用脚本。`ccb bench` 只在 CCB 源码树内工作；在树外报告这一点并退出 2。未知目标退出 2，什么都不运行。方法论见 `benchmarks/README.md`。

## 上次构建记录

*ccb-profiler-record*

每次真实构建都会写 `build/ccb-last-build.json`（成功或失败；保存失败不会让构建失败）。`ccb clean` 会随 `build/` 一起删除它，此后 `explain` 报告 "no build recorded yet"。格式：

```json
{"event":"build_summary","tasks":[…],"changed_files":[…],
 "steps_run":2,"steps_skipped":8,"up_to_date":false,"aab":false}
```

- `tasks`：图摘要，原样（与 `build_done` 形状相同）。
- `changed_files`：本次构建中记录的指纹哈希发生变化的输入，按首次出现顺序排列。首次构建与工具升级后为空——清单中没有旧哈希可比，因此不归咎于任何文件。
- `aab`：本次构建是否产出 bundle（APK 与 AAB 构建的任务 ID 不同；`explain` 靠它找到正确的任务）。

变化输入在构建时由流水线记录，因为构建后清单里存的是*新*哈希——事后重算无法归咎导致重建的文件。该记录不影响任何跳过决策；只是证据。

## 限制

*ccb-profiler-limits*

- Maven 解析的 jar 与插件 jar 不会被 `explain` 或 `cache explain` 归属（不是已声明的输入）。
- 自身输入未变却运行的任务没有单一可定位的原因；`explain` 列出可能性，不选其一。
- CLI 不支持 `ccb bench modules N` 加自定义结果文件；用脚本。
- `ccb bench` 需要 CCB 源码树。
- Profile 份额是图总时间的墙钟份额，不是 CPU 时间；并行任务会重叠。

## 测试

*ccb-profiler-tests*

`test_profiler`（fast）：渲染、classpath 大小、记录往返、变化输入归属、步骤键、bench 查找，以及手写记录上的 CLI fixture（无需工具链）。`test_profiler_build`（slow）：在 `examples/hello` 上真实构建——`--profile` 显示 compile-code 占主导，触摸 `MainActivity.kt` 后 `explain compile-code` 会归咎于它。在 CI 中运行；VM 上跳过（无工具链）。数量见 [build-tests.md](build-tests.md)。
