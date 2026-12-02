<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/reproducibility.md. -->

# 可复现性契约

[文档索引](index.md) · [构建](build.md) · [缓存指纹](cache-fingerprints.md)

*ccb-reproducibility*

“同一构建”是什么意思：哪些输入必须一致，输出才会一致；保证了什么，明确不保证什么。这些保证由 `tests/test_repro.c` 固定（fast，无真实构建），并由 `benchmarks/check-repro.sh` 端到端验证（两次干净构建，逐字节比较）。

## 保证

同一项目的两次干净构建，在同一台机器上，声明输入相同、工具链身份（见下文）相同，会产生逐字节相同的输出：

- 签名后的 APK（`build/outputs/debug/app.apk`），用 `--aab` 时还有 AAB；
- 缓存清单（`build/ccb-cache.json`）；
- 锁文件（`ccb.lock`），项目有 Maven 依赖时。

“干净”指先执行 `ccb clean`（构建目录会被删除）；全局缓存（Maven 缓存、stdlib dex 缓存、kotlinc daemon）可以是热的。保证覆盖输出，不覆盖中间产物：no-op 重建会重用缓存的中间产物，因此中间产物的文件字节不在契约内。

## 必须一致的声明输入

| 输入 | 记录位置 | 说明 |
| --- | --- | --- |
| 项目源码、资源、manifest | 任务指纹（内容哈希） | 见[缓存指纹](cache-fingerprints.md) |
| `ccb.toml`（项目、路径、模块、构建选项） | 任务指纹 | 配置改动会重新运行受影响的步骤 |
| `ccb.lock`（解析出的 Maven 树） | 构建时强制执行（不匹配时报 `CCB-E3023`） | 按 `group:artifact` 排序；见下文 |
| 工具链身份 | `ccb-cache.json` 中的 `tools` | `bt=<build-tools>\|aapt2=<path>\|zipalign=<path>\|kt=<kotlinc>\|java=<major>\|compile=<sdk>`（唯一定义：`ccb_sdk_toolchain_identity`） |
| NDK 版本 | 原生步骤自行键控 | 工具链身份刻意不记录它 |

环境变量本身不记录。步骤键控的是*解析出*的工具链身份（工具路径与版本），因此在同一大版本的两个 JDK 之间切换 `JAVA_HOME` 不会使任何东西失效。工具链一变，整个缓存失效：每个步骤都会重新运行。

## 为什么输出是字节稳定的

- **ZIP 条目。** CCB 自己的 ZIP 写器（`src/ccb_zip.c`）以不压缩（method 0）存储条目，使用固定的 DOS 时间戳（1980-01-01 00:00:00），没有额外字段，因此墙钟永远不会进入 CCB 写出的归档。条目顺序是插入顺序。对于 assets、原生库和 dex 文件，插入顺序是 `ccb_collect_files` 的排序后顺序，永远不是文件系统顺序。从链接输出（`linked.ap_`）复制的条目保留 aapt2 的顺序；见下文“未保证的部分”。
- **锁文件。** `ccb_maven_write_lockfile` 在写入前按 `group:artifact` 排序，因此文件只取决于解析出的集合，永远不取决于声明顺序。它是原子写入的（临时文件 + 重命名）。
- **缓存清单。** `ccb_cache_save` 按 key 排序写入步骤和文件哈希，因此等价缓存的文件字节相同，无论条目以什么顺序记录。那个顺序一般并不稳定：模块步骤的指纹按任务完成顺序合并进缓存，等价的并行构建之间会变化（`ccb_build_module_at`）。加载是 map 查找，因此顺序永远不影响行为。
- **指纹。** 指纹是 `key=value` 行按插入顺序的 SHA-256，因此按构造就是顺序敏感的。构建器按固定的代码顺序添加 key，这就是等量输入哈希相等的原因；重排构建器会得到不同的哈希。`tests/test_repro.c` 把两半都固定了：相同顺序哈希相等，重排后哈希不同。
- **签名/对齐。** `zipalign` 和 `apksigner` 是外部工具，对于固定输入和固定工具版本，它们的输出被视为确定性的；下文的端到端检查就是当前工具链的证据。

## 未保证的部分

- **跨机器逐字节相同的输出。** 工具链身份记录的是绝对工具路径，因此换机器会按设计使缓存失效，中间产物也可能内嵌绝对路径。相同工具版本的机器之间，输出*预期*一致，但这一点没有固定也没有测试；只有同一台机器的情况得到保证。
- **aapt2 链接输出的条目顺序。** 从 `linked.ap_` 复制出来的条目保留 aapt2 的顺序，CCB 无法控制。如果未来的 aapt2 改变了那个顺序，APK 字节也会随之改变。端到端检查会发现它；CCB 不会通过重排链接输出来修复（那会改变 APK 的资源表布局假设）。
- **外部工具一般意义上的确定性。** kotlinc、d8、R8、aapt2、zipalign、apksigner、cmake 和 clang 对这份契约来说是不透明的输入：契约成立的前提是它们对固定输入是确定性的。工具链升级是声明输入的改动，会使缓存失效。
- **没有 `SOURCE_DATE_EPOCH`。** 没有东西需要它覆盖：CCB 写出的时间戳已经固定为 1980，CCB 也不读取这个变量。外部工具可能读取它；那不在这份契约内。
- **工具输出内部的时间戳。** 如果某个外部工具内嵌了墙钟（例如 dex 文件或生成的类里），CCB 无法剥离它。当前工具链中没有已知的这种情况；端到端检查就是触发器。

## 如何验证

- 单元级别（fast，数秒）：`ctest --test-dir build -L fast` 运行 `tests/test_repro.c`：两次 ZIP 写入逐字节相同、固定 DOS 时间戳字节被固定、条目顺序是插入顺序、指纹顺序行为、重排记录下的清单保存是规范的、锁文件排序输出与声明顺序无关。
- 端到端（slow，两次干净构建）：`benchmarks/check-repro.sh [project-dir]` 比较两次干净构建的 APK 字节、缓存清单字节和 APK 条目顺序。任何不匹配都会以非零退出，并保留其工作目录供检查。在任何工具链升级之后，以及在修改打包、签名或缓存代码之后运行它。
- 重新运行套件的基准：见 [benchmarks/README.md](../benchmarks/README.md)。

## 已知缺口

- **获胜分支的元数据永远不会预取（未复现）。** 八种夹具形状（直接/传递获胜范围、LATEST、快照、父范围、管理范围、profile 范围、被排除的近分支）都会预取获胜分支的元数据：给定相同输入，setup 的遍历与仅用缓存的遍历完全相同，因此缓存固定了构建需要的一切。由 tests/test_maven.c 中的 `test_winning_range_prefetch` 固定（预取、删除仓库、仅用缓存解析仍然成功）。没有改动 Maven 代码；如果将来出现失败的夹具，先去那里找。
- **截断但非空的 `classes.jar` / `.flat` zip 会通过输出存在性检查**，在下游大声失败，而不是触发重新解压（见[缓存指纹](cache-fingerprints.md)）。这是错误输出风险，不是可复现性风险：构建会失败，永远不会悄悄交付截断的文件。
