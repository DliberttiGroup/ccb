<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/json-protocol.md. -->

# JSON 协议（`--json`）

*ccb-json*

使用 `--json` 时，stdout 上绝不会出现人类可读的散文。进度以 JSONL 事件的形式输出到 stdout；诊断以 `diagnostic` 事件输出到 stdout；最终结果是一个 JSON 对象。

## 构建事件

*ccb-json-build-events*

```json
{"event":"phase","phase":"kotlinc","status":"started"}
{"event":"cache","stage":"compile-code","hit":true,"reason":"source inputs unchanged"}
{"event":"task","task":"compile-code","status":"started"}
{"event":"task","task":"compile-code","status":"finished","duration_ms":5211,"result":"done"}
{"event":"task","task":"compile-res","status":"finished","duration_ms":12,"result":"skipped","reason":"resource inputs unchanged"}
{"event":"build_done","apk":"build/outputs/debug/app.apk","steps_run":2,"steps_skipped":8,"up_to_date":false,"tasks":[{"id":"config","state":"done","duration_ms":41,"skipped":false,"skip_reason":null}]}
```

任务事件带任务 ID 与每个任务的耗时；`result` 为 `done`、`skipped` 或 `failed`。跳过的任务带 `reason`（跳过未记录原因时缺失）。`build_done` 多一个 `tasks` 数组，每个任务一个 `{id, state, duration_ms, skipped, skip_reason}` 对象，按计划顺序排列（见[任务图引擎](graph.md)）；`skip_reason` 是跳过任务的原因字符串，否则为 `null`。`--profile` 时还多一个 `profile` 数组——与人类可读 profile 表相同的行，见 [profiler.md](profiler.md)。构建失败时，同一数组以独立的 `{"event":"build_summary","tasks":[...]}` 对象发出，位于诊断之前，因此失败与取消的任务同样机器可读。explain 模式下计划是一个 `build_plan` 对象，列出每个任务及其依赖、输入与输出；每个输入是一个对象，含 `name`、`kind`（`source`、`generated` 或 `env`）与 `required`。`ccb graph --affected INPUT` 以一个 `affected` 对象回答，按执行顺序列出失效的任务：

```json
{"event":"affected","input":"dex","tasks":["dexcheck","native","package","align","sign","verify"]}
```

失败任务的诊断带其 ID，记为 `"task"`。

详细模式把工具输出作为事件流式输出：

```json
{"event":"tool_output","phase":"kotlinc","stdout":"...","stderr":"..."}
```

## 诊断

*ccb-json-diagnostics*

```json
{"event":"diagnostic","code":"CCB-E1001","phase":"config","message":"unknown key 'surprise' in table [project]","file":"ccb.toml","line":9,"command":"...","suggestion":"..."}
```

`file`、`line`、`command` 和 `suggestion` 仅在设置时出现。

## 其他命令

*ccb-json-commands*

- `ccb --json version` → `{"event":"version","version":"0.1.0","config_format":1,"default_compile_sdk":35,"kotlinc":"2.4.21"}`
- `ccb --json check` → `{"event":"check","ok":true,"project":"hello","package":"com.example.hello","variant":"debug","sdk":"…","build_tools":"35.0.0","platform":"android-35","kotlin":"2.4.21","java":17}`
- `ccb --json init` → `{"event":"init","dir":"myapp","created":8,"skipped":0}`
- `ccb --json clean` → `{"event":"clean","removed":true}`
- `ccb --json doctor`（在项目内）→ `{"event":"doctor","project":"hello","package":"com.example.hello","sdk":"…","build_tools":"35.0.0","kotlin":"2.4.21","java":17,"ndk":null}`
- `ccb --json doctor`（没有有效项目）→ `{"event":"doctor","config":null,"java":"…","kotlinc":"…","sdk":"…"}`（当存在 `ccb.toml` 但校验失败时，`"config":"invalid"`）
- `ccb --json explain <task>` → `{"event":"explain","task":"compile-code","state":"done","duration_ms":5211,"skipped":false,"skip_reason":null,"changed_inputs":[…],"step":"compile-code","step_fingerprint":"aaaa…"}`
- `ccb --json explain --why <file>` → `{"event":"explain_why","file":"…","tasks":["compile-code","dex"]}`
- `ccb --json cache explain <task>` → `{"event":"cache_explain","task":"compile-code","cached":false,"tool":"match","reasons":[…],"changed_inputs":[…],"missing_inputs":[],"new_inputs":[],"steps":{…}}`

## `--explain` 与 `--dry-run`

*ccb-json-explain*

`--explain` 在 stdout 上为每一步打印一行 `step: run|skip (reason)`（即使使用 `--json` 也不输出 JSON——它是一份人类可读的计划）。`--dry-run` 打印将要运行的、经过 shell 引用的确切命令，每行一条，不执行任何命令。

`--explain` 是构建标志，不是 `ccb explain` 命令：标志预测下次构建，命令报告上次构建。见 [profiler.md](profiler.md)。

Explain 在 `link` 的下游是保守的：当 link 将要运行时，后续步骤会报告 "will change"，即使它们的输入最终证明是相同的（例如字符串值变化会重新生成 `linked.ap_`，但 `R.java` 不变，因此实际构建会跳过 kotlinc，而 explain 预测的是一次运行）。Explain 从不把一次跳过承诺得过满；它可能多预测运行。
