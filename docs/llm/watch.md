<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/watch.md. -->

# `ccb watch`

[文档索引](index.md)

*ccb-watch*

`ccb watch` 按保存重建：监听构建输入，任一输入变化就重建受影响的任务。v1 没有 TUI：纯行输出。面板（Phase C）以后可以显示 watch 状态；watch 不依赖面板。

## 用法

```
ccb watch [--aab] [--json] [--verbose] [--config PATH] [--variant debug|release]
```

- 没有位置参数。`ccb watch <path>` 是用法错误（退出码 2）。
- 没有初始构建：第一次构建是你自己的 `ccb build`。watch 只对启动之后的保存作出反应。
- Ctrl-C / SIGTERM 停止（退出码 0）。
- `--aab` 监听 AAB 计划（package-aab，没有 align）。
- `--verbose` 在启动时列出监听的根目录。

## 退出码

| 情况 | 退出码 |
| ---- | ---- |
| 用法错误、配置无效、图无效、监听错误 | 2 |
| Ctrl-C / SIGTERM 停止 | 0 |

重建失败不会停止 watch：打印诊断后继续监听，下一次保存重试。

## 输出

每次重建一行：跑了什么、跳过了什么、通过还是失败。

人类可读模式，每次变化：

```
watching /path/to/project (Ctrl-C to stop)
changed: /path/to/project/src/main/res/layout/activity_main.xml
affected: compile-res, link, compile-code, dex, dexcheck, native, package, align, sign, verify
rebuild ok: ran config, deps, libraries, merge-manifest, compile-res, link, dexcheck, native; skipped 6
```

- `changed`：保存的文件路径，按根目录顺序。
- `affected`：该变化导致失效的任务，按计划顺序。
- `rebuild ok` / `rebuild failed`：重建结果。失败时命名失败的任务（`rebuild failed: sign; ran ...`）。
- `ran` 列出构建摘要中标记为 done 且没有 skipped 标志的任务。其中包括 `config` 任务（在 stage 0 期间已完成，早于执行）和 `dexcheck`（每次都跑）。该列表采用摘要的定义，不是第二种判断：见[图](graph.md#build-summary-and-task-events)。
- `skipped` 统计指纹匹配而跳过的任务数。
- 不影响任何任务的变化打印 `affected: none`，跳过重建。

`--json`：启动时一个 `watching` 对象，每次重建一个
`watch_rebuild` 对象，无影响时一个 `watch_noop` 对象。

```json
{"event":"watching","root":"/path/to/project","roots":["/path/to/project/ccb.toml","/path/to/project/src/main/AndroidManifest.xml","/path/to/project/src/main/res","/path/to/project/src/main/kotlin"]}
{"event":"watch_rebuild","ok":true,"changed":["/path/to/project/src/main/res/layout/activity_main.xml"],"affected":["compile-res","link","compile-code","dex","dexcheck","native","package","align","sign","verify"],"ran":["config","deps","libraries","merge-manifest","compile-res","link","dexcheck","native"],"skipped":6}
```

重建失败时 `"ok"` 为 false，`"failed"` 命名失败的任务（构建未到达图时为 null）。诊断打印到 stderr，采用常规格式（[json-protocol](json-protocol.md)）。

## 监听什么，什么变化导致什么失效

- 监听的根目录就是图的各个 SOURCE 输入（去重后）：每个任务声明的文件或目录。除此之外什么都不监听，因此构建输出永远不会再次触发重建。
- 变化的文件与输入匹配的条件是：等于该输入，或位于该输入之下（目录输入覆盖整棵子树）。裸前缀不算匹配：`src/main/res2` 不在 `src/main/res` 之下。
- 匹配到的输入交给 `ccb_graph_affected`，再加上所有传递依赖的任务。受影响任务的规则见[图](graph.md#inspecting-the-plan)。
- 改 Kotlin 文件只影响 compile-code 及其下游；改布局只影响 compile-res 及其下游；改 `ccb.toml` 或 manifest 影响全部（每个任务都消费 config 任务的输出）。

## 运行方式

- 循环：等变化，把变化映射到受影响的任务，用流水线重建，打印结果。
- 重建就是 `ccb build` 调用的同一个 `ccb_pipeline_build`：指纹跳过输入未变的每个任务，因此只有受影响的任务真正跑。
- 防抖：每个安静窗口只重建一次，使用变化检测循环共享的 200 ms 窗口（`ccb_watch_debounce`）。快速连续保存合并为一次重建。
- 变化检测使用 `ccb_watch` 循环：inotify 只是唤醒，快照 diff 才是真相。用相同大小和恢复后的 mtime 重写的文件，快照 diff 看不见（循环已有文档说明；对唤醒机制来说内容哈希不在范围内）。
- 配置重载：每次重建后，watch 重新加载配置、重建图、重新推导根目录。重建期间的保存作为下一轮的待处理输入，永远不会被吞掉。`ccb.toml` 写坏时保留旧图并继续监听，下一次变化重试重载。

## 已知限制

- v1 没有 TUI。没有 `--once` 模式：单次构建用 `ccb build`。
- 200 ms 安静窗口是共享循环的值，不是计划里的 ~300 ms：循环原样复用，不另起一套。
- 重建是带指纹跳过的完整流水线运行，不是子图执行：受影响任务列表是保守的超集，实际跑的列表由指纹决定。

## 测试

- `test_watch`（fast）：在流水线构建的图上测根目录、映射与受影响集合，包括目录前缀规则。
- `test_watch_build`（slow）：启动真实命令，依次触碰布局文件与 Kotlin 文件，断言每次重建行只跑了各自的任务。没有工具链时跳过。
