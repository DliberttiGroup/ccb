<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/graph.md. -->

# 任务图引擎

[文档索引](index.md) · [构建](build.md) · [诊断](diagnostics.md) · [JSON 协议](json-protocol.md)

*ccb-graph*

CCB 把构建作为任务图（DAG）执行，而不是写死的阶段列表。每个流水线阶段都是一个任务，带显式 ID、类型、已声明的输入与输出、依赖、执行状态与缓存策略。图引擎（`src/ccb_graph.{h,c}`）校验图、计算执行顺序并运行它；流水线（`src/ccb_pipeline_graph.{h,c}`）按加载的配置为每个阶段构建一个任务。阶段本体不变——图只决定任务的运行顺序。

## 任务模型

*ccb-graph-task*

| 字段 | 含义 |
| ----- | ------- |
| ID | 在图内稳定、唯一；用于诊断与构建摘要。阶段任务用阶段名（`deps`、`compile-code`、`dexcheck` 等）。 |
| 类型 | 提供方/种类（`aapt2`、`kotlin`、`dex`、`manifest` 等）。 |
| 输入 | 逻辑名。`SOURCE` 输入是项目文件（配置路径）；`GENERATED` 输入由图中另一个任务产生；`ENV` 输入是按名读取的环境变量（值永远不会被记录，因此签名密码变量可以声明而不泄露 secret）。每个输入是必需或可选：缺失的必需 `SOURCE` 输入在 `ccb_graph_check_source_inputs` 下报 CCB-E1015；可选的可以缺失。每个流水线 `SOURCE` 输入都是必需的（见下）。 |
| 输出 | 其他任务消费的逻辑名（`linked-apk`、`r-java`、`classes`、`dex` 等）。两个任务不得声明同一输出。 |
| 依赖 | 必须先完成的任务 ID。流水线图把每个阶段链接在前一阶段之后，因此顺序与旧阶段顺序完全一致——模块除外（见下），模块作为兄弟扇出，在 `merge-manifest` 处汇合。 |
| 状态 | `WAITING → READY → RUNNING → DONE`，另有 `FAILED` 与 `CANCELLED`（见下）。 |
| 缓存策略 | `FINGERPRINT`（输入不变时可跳过）或 `ALWAYS_RUN`（每次构建都运行；`dexcheck`）。 |
| 跳过原因 | 任务跳过时，执行器记录原因（`skip_reason`）：步骤在自己运行期间记录的缓存事件的原因（例如 `source inputs unchanged`、`no sources to compile`）。未记录原因的跳过报告 `null`。原因出现在该任务的 `finished` 事件与 `build_done` 的 `tasks[]` 摘要中。缓存*未命中*的原因暂不记录：没有步骤记录指纹为何不同，因此无可携带。 |
| 运行函数 | 细包装后的既有阶段函数。`config` 没有运行函数：stage 0 是加载项目模型的启动步骤，因此驱动在执行前就把它标记为 `DONE`，耗时为 stage 0 的耗时。 |

任务间产物用共享逻辑名，不用文件路径：`project-model` 与 `toolchain`（config → 每个任务）、`aar-extracted`、`library-aars`、`merged-manifest`、`compiled-res`、`linked-apk`、`r-java`、`classes`、`dex`、`native-libs`、`unsigned-artifact`、`aligned-artifact`、`signed-artifact`。模块 AAR 每个模块一个名字，`module-aar-<name>`，而不是一个共享的 `module-aars`。没有输出的任务（`dexcheck`、`verify`）是检查，不是生产者。

## 每个任务构建器声明什么

*ccb-graph-builder-inputs*

构建器在读取输入的任务上声明输入，而不是在整个图上声明：

- `config` 按其真实发现路径读取配置文件与 manifest（stage 0 校验 manifest package 与 `project.package` 匹配），产出 `project-model` 与 `toolchain`。
- 其他每个任务都消费 `project-model` 与 `toolchain`（stage 0 解析 SDK，每个步骤至少调用一个已解析的工具），因此按受影响任务计算，配置或工具链变化会让整张图失效。
- `compile-code` 声明 classpath jar 与编译器插件 jar；`dex` 声明同样的 jar，外加 release 精简开启时的 ProGuard 规则文件。
- `native` 只在有 `[ndk]` 时声明 NDK 源码、只在有 `[cmake]` 时声明 `CMakeLists.txt`——没有这些小节时，步骤两者都不读。
- `sign` 声明 keystore 文件，release 构建时还把两个密码变量声明为 `ENV` 输入（只记名字）。一个刻意的缺口：默认 debug keystore（`~/.android/debug.keystore`）在缺失时由步骤生成，因此它不是已声明的输入——它既是步骤的输出，也是输入。
- 模块是每个模块一个任务，不是一个 `modules` 任务：任务 `module-<name>`、类型 `module`、输出 `module-aar-<name>`、源码输入为模块目录。每个模块依赖 `deps` + `libraries`（其 classpath 需要已声明与库 AAR 的类），以及自己的上游模块（每个 `depends` 条目一个 `module-<dep>`），因此独立模块扇出，只有自身输入或上游模块变化时模块才重建。`merge-manifest` 把每个 `module-aar-<name>` 声明为 GENERATED 输入并依赖每个模块任务（扇入汇合）；`compile-res`、`compile-code` 与 `dex` 同样声明每个模块的 AAR，并通过链传递到达。没有模块时根本没有模块任务，计划比旧阶段列表少一个任务（app 为 14 个，AAB 为 13 个）。
- 标量配置值（SDK 级别、变体、标志）不需要逐任务声明：它们都在 `project-model` 里面。

每个构建器 `SOURCE` 输入都是必需的。这不是疏忽：配置加载已拒绝缺失的已声明路径（见下文 CCB-E1015 分析），因此可选声明会是谎言。可选输入只存在于手工构建的图中。

## 验证

*ccb-graph-validation*

`ccb_graph_validate` 报告它发现的每个问题：

| 代码 | 含义 |
| ---- | ------- |
| CCB-E1012 | 重复的任务 ID。 |
| CCB-E1013 | 无效的任务图引用：未知的依赖；没有任何任务产生、由任务自身产生、或由消费者不依赖（直接或传递）的任务产生的 GENERATED 输入；两个任务声明同一输出；同一任务上重复声明的依赖、输入或输出；同一输入声明了冲突的类型；SOURCE 输入同时也是该任务自身的输出。 |
| CCB-E1014 | 任务依赖循环，注明循环路径（例如 `a -> c -> b -> a`），沿用 CCB-E1010 模块循环的模式。 |
| CCB-E1015 | 缺失的必需 SOURCE 输入文件（由 `ccb_graph_check_source_inputs` 报告，流水线不运行它——见下）。 |

生产者依赖与循环检查只在所有更早的检查都通过时才运行；带有未知依赖的图改为报告未知依赖。生产者规则堵住了配置加载是唯一图校验的缺口：依赖是图唯一的顺序，因此 GENERATED 输入的消费者必须依赖其生产者，直接或传递——否则计划可能在产物存在之前就运行消费者。流水线通过其线性链满足这一点：`package` 消费 `link` 的 `linked-apk`，没有直接边，但 `link` 是传递依赖，因此校验通过。没有共享输入的依赖是合法的（纯顺序，例如 `dexcheck` 之后的 `native`），没有任务消费的输出也是合法的（最终产物，例如 `signed-artifact` 由 `verify` 消费，但 `library-aar` 本身就是产品）。

流水线构建器把每个 SOURCE 输入只声明一次：配置列表可能重复同一路径（同一个 AAR 两次、`java_extra` 目录等于 java 目录），引擎会拒绝重复。引擎对手工构建的图保持严格。

确定性：规划是图的纯函数——Kahn 拓扑排序，插入顺序打破平局。同一张图规划两次，或以相同方式重建，得到相同的计划；测试已固定这一点，包括一个 51 任务的分层图。

刻意不接入：`ccb_graph_check_source_inputs`（E1015）仍不由流水线运行。该决定背后的逐输入必需/可选分析：

- 构建器声明的每个 `SOURCE` 输入在建图之前已做存在性检查：配置加载（`ccb_check_paths`）会以 CCB-E1005/CCB-E1006 拒绝缺失的 manifest、res、assets、kotlin/java/java_extra 目录、`CMakeLists.txt`、libs 目录、SDK 或 Kotlin home、R8 jar、ProGuard 规则、keystore、jar、AAR 或 NDK 源码，模块/库目录同样检查。流水线预检查对这些输入永远触发不了——构建已带着更具体的代码死掉。
- 步骤读取但构建器*不*声明的路径在 stage 0 解析，此时图尚不存在：Maven AAR / jar 与编译器插件 jar 来自 Maven 缓存，缓存缺失以其自己的代码让 stage 0 失败。
- 真正可选的输入有理由保持不声明：`assets` 只在配置时才声明（随即做加载检查），默认 debug keystore 在缺失时由 sign 步骤生成——为它的缺失让构建失败会破坏每次首个 debug 构建。
- 剩下的情况，加载时存在、步骤运行前消失的*必需*文件，是任何预检查都堵不住的竞态；步骤自己的诊断才是正确的。

因此把 E1015 接入 `ccb_pipeline_build` 只会掩盖步骤专属的代码或重复配置加载，永远不会增加诊断。该检查仍是面向手工构建图的引擎 API（由调用方决定哪些输入必需），输入模型中保留必需/可选标志，以便流水线输入日后真正可选时接入。同样没有添加 `ccb graph --check-inputs` 标志：它在流水线图上永远触发不了，因为配置加载先失败。

## 执行

*ccb-graph-execution*

执行器是顺序的：反复把依赖全部为 `DONE` 的 `WAITING` 任务标记为 `READY`，运行第一个就绪任务，再重复。首次失败时，失败任务标记为 `FAILED`，每个未运行的任务标记为 `CANCELLED`，返回失败状态。失败任务期间添加的诊断获得其任务 ID。缓存命中而跳过的任务设置其 `skipped` 标志；执行器按任务记录 `duration_ms`。

## 并行执行

*ccb-graph-parallel*

`src/ccb_sched.{h,c}` 是同一张图的并行执行器：pthread worker 池、集中式就绪队列（FIFO，同时就绪的任务按插入顺序）、每任务待定依赖计数、可配置的 worker 数（`ccb_graph_execute_parallel(g, ctx, log, diags, workers)`；1 个 worker 的行为与顺序执行器相同）。失败传播与取消与顺序语义一致：返回首次失败的状态，`WAITING`/`READY` 任务变为 `CANCELLED` 且永不启动，另一个任务失败时已在 `RUNNING` 的任务会运行到完成（不抢占）。调度器对象（`ccb_sched_create` / `ccb_sched_cancel` / `ccb_sched_run`）还允许另一个线程取消正在运行的构建。`workers == 0` 是 CCB-E1016。没有工作窃取、没有分布式调度、没有优先级、没有 `--jobs` 标志：开启方式是 `CCB_PARALLEL_MODULES=1` 环境变量，由驱动读取（`ccb_pipeline_build`）。设置时，驱动用 worker 数 = 模块数（最少 1）经并行执行器运行图；不设置，或 dry-run / explain 模式，或 kotlinc daemon 开启时，改为运行顺序执行器。

并行运行的运行函数必须拥有它修改的每一块状态；它不得写共享的 `ccb_cache` 或流水线 pipe。共享的 `ccb_log` 与 `ccb_diag_list` 有互斥锁保护，因此任务可以从 worker 线程记录日志与推送诊断——但不得依赖日志的 `last_cache_reason` 暂存，它是共享的：跳过的任务在 `t->skip_reason` 中报告自己的原因，任务推送的诊断在推送时从线程局部的当前任务盖上其 ID。模块任务完全拥有自己的输出（见下）；其他每个任务按重叠不变量单独运行，因此永不重叠。

- 每任务产物所有权：模块构建填充任务自有的 `ccb_mod_artifact`（AAR 路径、classes jar、manifest 来源、res/assets 目录、包名），永不接触 pipe 的共享 AAR 列表；驱动在汇合处（`merge-manifest`）按拓扑顺序、从单个驱动线程用 `ccb_mod_register_artifact` 合并它。
- 单写者缓存发布：完成的任务把它的步骤指纹与该指纹的文件哈希记录在任务自有的 `ccb_cache_delta` 中；驱动在任务成功后于汇合处把它合并进共享缓存，失败任务的 delta 随任务丢弃，因此失败步骤永远不会发布缓存条目。没有汇合运行时——构建失败，或库图——驱动改为在执行后合并待定的 delta，因此重试仍能恢复已完成的模块。缓存文件本身每构建最多发布一次，原子发布（临时文件 + 重命名），只由驱动线程发布，且只在有变化时发布（`cache_dirty`——无操作构建不碰该文件）。失败构建仍会保存已完成步骤的 delta，因此重试能恢复它们。
- 每任务结果：模块构建自己报告运行/跳过及其原因（`ccb_mod_result`）；驱动从报告汇总 `steps_run` / `steps_skipped`，每个结果保存在自己预留的待定槽中，因此并发任务永不共享一次写——而排空仍按拓扑顺序合并，无论哪个任务先完成。
- 一次性 zip CRC 初始化：驱动在任一执行器运行之前构建一次 CRC 表（`ccb_zip_crc32_init`），因此并发 AAR 写入永远不会在懒初始化上竞态。
- 每模块图任务（见上）：扇出单元已存在于图中，带每模块依赖边与每任务输出。

已证明的阶段（`tests/test_sched.c`，确定性——屏障与条件变量门控，无 sleep、无时序断言）：阶段 1（单 worker 执行与顺序执行器的顺序与状态一致；循环与零 worker 在任何线程派生前失败）、阶段 2（两个独立任务可证明并发）、阶段 3（1 与 4 个 worker 下的依赖门控与失败传播）、阶段 4（运行中与运行前取消、4 个 worker 下 64 任务压力）、阶段 5（缓存 delta：合并前不可见、后合并者获胜、失败 delta 丢弃；文件哈希走同一 delta）。阶段 6——真实构建任务的并行执行——已达成：(a)–(f) 全部落地，`tests/test_modules.c` 证明了顺序与并行字节相同的 APK 等价性。跳过任务的 `skip_reason` 是它自己的报告，失败任务的诊断带其任务 ID（`tests/test_sched.c`，阶段 6 (c)–(d)）。

### 阶段 6：审计，已关闭

模块任务路径（唯一可能重叠的路径——见下文不变量）在并行执行接入之前经过审计，审计到此为止：缺失的工作本身就是一个完整步骤，仓促的并行执行器会用未经证明的方案换掉一份有实测的扩展记录。下面每项都按审计时的树读过，随后由阶段 6 (c)–(f) 步骤关闭。

**结论：已达成。**阶段 6 按顺序落地了 (c)–(f)，叠加在 (a) 与 (b) 之上：每任务运行/跳过报告与驱动汇总的计数器、互斥锁保护的共享日志与诊断列表（推送时盖任务戳）、一次性 zip CRC 初始化，以及驱动开启方式（`CCB_PARALLEL_MODULES=1`）与针对独立模块夹具的顺序-并行字节相同 APK 等价测试（`tests/test_modules.c`：`extra` 先声明，`extra` 与 `base` 独立——扩展矩阵把模块链接起来，因此无法锻炼并发）。调度器（`src/ccb_sched.{h,c}`）现在在该开启方式后运行真实构建；顺序执行器仍是默认与正确性参照。没有 `--jobs` 标志。kotlinc daemon 在并行构建中保持关闭：它需要自己的并发审计。

**重叠不变量。**在 app 图中，每个非模块任务都（传递地）依赖计划顺序中的前一个非模块任务——每个任务经 `ccb_gb_add` 链接到其前驱，`merge-manifest` 还依赖每个模块任务——而模块任务只依赖 `deps`、`libraries` 与自己的上游模块。因此最多一个非模块任务处于 READY，且任何模块任务未完成时没有非模块任务处于 READY：只有兄弟模块任务可以并发运行。`tests/test_graph.c` 已固定这一点（非模块任务的链属性，以及两个独立模块任务之间没有依赖路径）。该不变量对今天构建的图成立；未来添加的任务若没有它的链边，会悄悄破坏它，这就是测试存在的原因。

**模块任务接触的共享状态**（全部在 `ccb_task_module` → `ccb_build_module_at` 内写，`src/ccb_pipeline_module.c`，位于执行器线程上）——以及每项如何关闭：

1. `ccb_log`：跳过路径上的 `ccb_log_cache`，经 `ccb_run_tool` / `ccb_run_kotlinc` 的 `ccb_log_phase_*` / `ccb_log_tool_output`、告警与信息——全部由一个进程级日志互斥锁保护（`src/ccb_log.c`），每个事件一把锁，因此每个事件完整落地。`last_cache_reason` 暂存在同一把锁下写，只给单独运行的任务读；模块任务改为报告自己的跳过原因。
2. `ccb_diag_list`：`ccb_pipe_diag` / `ccb_tool_diag` / `ccb_run_tool` 失败路径向共享列表推送，其 `ccb_diag_list_push` 在进程级互斥锁下重分配（`src/ccb_diag.c`），并在推送时从线程局部的当前任务盖上运行任务的 ID。
3. `ccb_cache`：指纹读它（`ccb_cache_step_fp`，线性扫描——只读，因此并发读安全），并把它的文件哈希记录在任务自有的 delta 中（`ccb_cache_delta.files`，经 `ccb_fp_add_file` 加 `b->file_delta`），驱动在汇合处合并。Delta 合并永不在任务内发生。
4. Pipe AAR 列表：由 (b) 关闭——`ccb_mod_register_artifact` 只在汇合处、只由驱动线程运行，模块 classpath 与指纹根本不再读这些列表（它们限定在模块的上游集合内，来自路径加已声明 AAR 前缀）。app 步骤仍读这些列表，但只在汇合排空之后。
5. Pipe 计数器：由 (c) 关闭——模块路径永不碰 `p->steps_run` / `p->steps_skipped`。任务报告运行/跳过及其原因（`ccb_mod_result`）；驱动在执行后汇总计数器。
6. 直接写 stdout：由 (f) 关闭——并行只跑真实构建。`ccb_build_module_at` 中的 explain 模式 `printf` 与 `ccb_run_tool` 中的 dry-run `printf` 保持顺序：开启方式在 explain/dry-run 模式下回退到顺序执行器。
7. `ccb_zip.c`：由 (e) 关闭——驱动构建一次 CRC 表（`ccb_zip_crc32_init`），在任一执行器运行之前，因此并发模块 AAR 写入永远不会在懒初始化上竞态。

阶段 6 (a) 与 (b) 已落地，因此描述预期设计的两处注释现在为真：`ccb_cache_delta` 注释（`src/ccb_cache.h`）说驱动合并每个任务的 delta，`ccb_mod_register_artifact` 说只有驱动线程调用它——而 delta 合并与注册现在都在驱动中、于汇合处（`merge-manifest`）发生，不在 `ccb_build_module_at` 内。审计关于互斥锁的发现仍是理由：给列表加锁能修内存竞态，却留下了确定性 bug，因此注册移到了按拓扑顺序的驱动汇合处，*并且*模块 classpath 与指纹限定在模块已声明的上游集合内，完全不依赖完成顺序。

**阶段 6 落地的内容**，按顺序：(a) 把模块 classpath 与指纹限定在模块的上游集合内——完成；(b) 从 `ccb_build_module_at` 返回任务自有的 delta 与产物，而不是内联合并/注册，由驱动在汇合处按拓扑顺序合并两者——完成（没有汇合运行时 delta 也在执行后合并，因此失败构建仍能恢复已完成的模块）；(c) 从任务报告运行/跳过及其原因（`ccb_mod_result`），而不是用共享计数器的差值，并在驱动中汇总 `steps_run` / `steps_skipped`——完成；(d) 给共享日志与诊断列表加互斥锁保护，在推送时从任务自身状态盖上诊断戳，并从任务报告跳过原因——完成，关闭了两个已知的并行模式限制（跳过任务的 `skip_reason` 不再是 `null`，失败任务的诊断带其任务 ID）；(e) 在任何 worker 启动前初始化一次 zip CRC 表——完成（`ccb_zip_crc32_init`，由驱动调用）；(f) 把驱动接线为经 `ccb_sched`、在 `CCB_PARALLEL_MODULES=1` 开启方式后运行图，并运行顺序-并行字节相同的 APK 等价测试——完成（`tests/test_modules.c`，独立模块夹具：扩展矩阵把模块链接起来，因此那里最多一个模块任务处于 READY，完全无法锻炼并发）。kotlinc daemon 默认关闭（每个任务派生自己的 kotlinc JVM，峰值各约 550 MiB）；daemon 开启模式在与并行模块任务一起使用之前需要自己的并发审计——开启方式在 daemon 开启时回退到顺序执行。

## 检查计划

*ccb-graph-plan*

`ccb build --explain` 先打印计划，再按以前的方式打印每步的运行/跳过行：

```c
build plan (14 tasks, in execution order):
  config
  deps (after: config)
  libraries (after: deps)
  ...
  verify (after: sign)
```

`ccb graph [--aab]` 打印同样的计划，不构建任何东西（默认人类可读表；`--json` 时一个 `build_plan` JSON 对象）。JSON 中每个输入是一个对象，含 `name`、`kind`（`source`、`generated` 或 `env`）与 `required` 标志——类型与可选性是计划的一部分，不只是名字。它只读加载配置，不解析工具链，因此没有安装 SDK 也能工作。`--aab` 显示 AAB 计划（`package-aab` 而不是 `package`，没有 `align`）。

受影响任务——某个变化的输入会让哪些任务失效——由 `ccb_graph_affected` 计算：任务的某个输入命名了变化的输入，或它传递依赖于受影响的任务时，该任务受影响。`ccb graph --affected INPUT` 暴露它：人类可读列表按执行顺序，或 `--json` 时一个 `affected` JSON 对象。输入按已声明的名字匹配——文件路径、逻辑名（如 `dex` 或 `toolchain`），或环境变量名。相对文件路径按项目根目录解析，因为已声明的路径是按项目根目录解析的绝对路径。这是增量缓存与多模块构建所基于的图原语。

## 构建摘要与任务事件

*ccb-graph-summary*

`--json` 模式下每个任务发出生命周期事件：

```json
{"event":"task","task":"compile-code","status":"started"}
{"event":"task","task":"compile-code","status":"finished","duration_ms":5211,"result":"done"}
{"event":"task","task":"compile-res","status":"finished","duration_ms":12,"result":"skipped","reason":"resource inputs unchanged"}
```

`result` 为 `done`、`skipped` 或 `failed`。跳过的任务带 `reason`（跳过未记录原因时缺失）。人类可读模式不变：阶段行已显示进度。

最终的 `build_done` 对象多一个 `tasks` 数组，每个任务一个对象，按计划顺序：

```json
{"event":"build_done","apk":"build/outputs/debug/app.apk","steps_run":2,"steps_skipped":8,"up_to_date":false,"tasks":[{"id":"config","state":"done","duration_ms":41,"skipped":false,"skip_reason":null}, …]}
```

每个对象是 `{id, state, duration_ms, skipped, skip_reason}`；`skip_reason` 是跳过任务的原因字符串，否则为 `null`。

从未运行的任务（失败后取消）报告 `duration_ms: -1`。构建失败时，同一数组以独立的 `{"event":"build_summary","tasks":[...]}` 对象发出，位于诊断之前。失败任务的诊断在 JSON 中带其 ID（`"task"`），在人类可读输出中带 `[task <id>]`。

## 等价性证明

*ccb-graph-equivalence*

图驱动构建与旧驱动等价，证明如下：

1. `tests/test_graph.c`：流水线图的拓扑顺序与旧阶段顺序完全相等（app、AAB 与库图）。
2. 一次真实的 `examples/hello` 构建，在改动前后：相同的 `--explain` 运行/跳过行与字节相同的 APK（可复现构建：固定时间戳、确定性顺序）。基线（改动前二进制，记录在虚拟机的 `/home/hatch/workspace/ccb`）：APK `9736bbae9c5bfdad383418d96ba8dddf6a10a96a68e7e3ffa809031e42ff5c3f`。该哈希依赖环境——工具链把绝对路径嵌进中间产物，因此别处检出会哈希出不同值（CI：两个 job，两个不同的顺序哈希）——跨机器字节相同输出明确不保证（docs/reproducibility.md，“不保证”）。它记录于此，不由测试固定；测试固定的是与环境无关的属性（第 3 项）。
3. 顺序-并行等价（阶段 6）：同一棵干净的多模块树用 `CCB_PARALLEL_MODULES=1` 构建，产出字节相同的 APK 与 AAR，单模块 hello 项目在两种执行器下构建字节相同（`tests/test_modules.c`）。

## 图刻意不做的事

*ccb-graph-not-done*

- 默认不并行构建，没有 `--jobs` 标志：并行执行器只在 `CCB_PARALLEL_MODULES=1` 之后运行真实构建。kotlinc daemon 在并行构建中保持关闭（它需要自己的并发审计）。
- 没有新缓存设计：跳过决策仍是各步骤自己的指纹比较。
- 没有提供方抽取：Android 阶段仍是包为任务的 `ccb_step_*` 函数。
- 没有 `ccb_pipe` 重设计：god-struct 仍是步骤读取的共享上下文；拆分它是之后的事。
- 诊断没有模块 ID：任务带 ID；模块 ID 随多模块模型到来。
