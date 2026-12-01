<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/mcp.md. -->

# MCP 服务器（`ccb mcp`）

[文档索引](index.md)

*ccb-mcp*

`ccb mcp` 通过 stdio 把构建能力提供给 LLM agent。JSON-RPC 2.0，
与 [`ccb lsp`](json-protocol.md) 相同的 Content-Length 成帧（只有
成帧相同：方法是 MCP 的）。无守护进程，无网络，单线程：一个请求
跑完才读下一个。

## 启动

在项目目录中运行：

```sh
ccb mcp
```

`initialize` 用 `rootUri`（或第一个工作区文件夹，或 `rootPath`）
指定项目根目录，与 LSP 服务器相同。持有可加载 `ccb.toml` 的
rootUri 会让服务器换根；其他情况保持发现到的项目。服务器每次
工具调用都重新加载 `ccb.toml`，编辑在下一次调用生效。

## 方法

| 方法 | 结果 |
| ---- | ---- |
| `initialize` | `{"protocolVersion":"2024-11-05","capabilities":{"tools":{}},"serverInfo":{"name":"ccb mcp","version":"0.1.0"}}` |
| `tools/list` | 五个工具，各带 `name`、`description`、`inputSchema` |
| `tools/call` | `{"content":[{"type":"text","text":"..."}],"isError":false}` |
| `shutdown` | `null`（此后的请求返回 `-32600`） |
| `exit`（通知） | 结束服务器：shutdown 后退出 0，否则退出 1 |

错误码：`-32700` 无法解析的 JSON（id 为 null）、`-32601` 未知
方法、`-32602` 无效参数（包括未知的工具名或任务名）、`-32600`
shutdown 后的请求。工具执行失败返回 `"isError":true` 的结果，
不是 JSON-RPC 错误。

## 工具

每个已有能力对应一个工具。没有新逻辑，只有暴露。每个工具的
`text` 都是一个 JSON 对象（dry-run 时是装着命令的 JSON 对象）。

| 工具 | 参数 | 返回 |
| ---- | ---- | ---- |
| `build` | `aab?`、`dry_run?`、`explain?` | `build_done` 对象；构建失败时返回 `build_summary` 对象，`isError:true` |
| `check` | — | `{"ok":bool,"applicable":bool,"diagnostics":[...]}` |
| `explain` | `aab?`、`task?`、`file?` | 计划、单个任务，或受影响的任务 |
| `deps` | — | `{"entries":[{"coordinate","packaging","path","sha256"}],"aars":N,"jars":N}` |
| `profile` | `aab?` | `{"total_ms":N,"tasks":[{"id","state","duration_ms","skipped","skip_reason","share"}]}`，最慢在前 |

逐个说明：

- `build` 在项目目录中把本可执行文件作为子进程启动
  （`ccb --json build`）并捕获其输出，子进程永远不写 MCP 通道。
  `dry_run` 返回 `{"dry_run":true,"commands":[...]}`，不执行任何
  命令。`explain` 返回 `build_plan` 对象。`dry_run` 与 `explain`
  同用返回 `-32602`。
- `check` 运行分析核心（`ccb_analyze_project` +
  `an_project_diagnose`），返回其诊断——与 LSP 发布的同一个对象、
  同样的代码、同样的顺序。它不校验工具链：工具链校验用
  [`ccb check`](check.md)。既没有 `flow/` 目录又没有真实 Kotlin 源码的项目返回
  `"applicable":false`，诊断数组为空。
- `explain` 从任务图回答，不需要工具链。无参数返回 `build_plan`
  对象（与 `ccb graph --json` 相同）。`task` 返回单个任务，带
  `deps`、`inputs`、`outputs` 和 `dependents`。`file` 返回
  `affected` 对象：该输入失效的任务（与 `ccb graph --affected`
  相同）。`task` 与 `file` 同用返回 `-32602`。
- `deps` 仅从缓存解析 `[deps] maven`（不预取，只读），与
  `ccb check` 的调用相同。未预取的产物返回 `isError:true` 和
  `CCB-E3021` 诊断。没有 Maven 坐标的项目返回空 `entries`。
- `profile` 运行一次真实构建（与 `build` 相同的子进程），再整形
  其 `tasks` 数组：按 `duration_ms` 降序（从未运行的任务在最后，
  并列按 id 排序），每项带占 `total_ms` 的 `share`。总时间为 `0`
  时 `share` 为 `0`。

## 限制

- 单线程：一次 `build` 或 `profile` 调用会阻塞服务器，直到子进程
  构建结束。没有超时，没有取消。
- `build` 与 `profile` 需要可用的工具链；没有工具链时返回
  `isError:true` 和子进程的诊断。
- `profile` 每次调用都运行一次真实构建。不要用它查看过去的构建：
  没有存下来的摘要可读。
- 除成帧响应外，服务器从不向 stdout 打印。子进程构建的诊断在工具
  结果内部返回，永远不在通道上。

## 测试

`tests/test_mcp.c`（`fast;analyze`）：profile 整形与构建结果提取
是单元测试；socket 会话覆盖 initialize、tools/list、check（诊断
与 check-demo 夹具上的加载路径在数量与代码上完全一致）、explain、
deps（空与未预取）、错误码、shutdown/exit 与 EOF。build 工具的
dry-run/explain 调用只在有工具链时运行，否则跳过。socket 上的
profile 需要一次真实构建，因此只由单元测试覆盖。
