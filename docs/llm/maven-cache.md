<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/maven-cache.md. -->

# Maven 缓存、封闭性与锁文件

[文档索引](index.md) · [Maven](maven.md)

*ccb-maven-cache*

解析出的构件存放在专用的 Maven 缓存中，而不是扁平的下载缓存：

- 位置：`$XDG_CACHE_HOME/ccb/maven2`，否则为 `~/.cache/ccb/maven2`（`CCB_MAVEN_CACHE` 可覆盖）。布局与仓库一致：`<缓存>/<group 路径>/<artifact>/<version>/<artifact>-<version>.<扩展名>`，`.pom` 放在旁边。
- 校验和：下载时先校验已发布的 `.sha256`，否则校验已发布的 `.sha1`。不匹配会以 `CCB-E3020` 失败，注明该构件。
- 没有已发布校验和：下载会做结构校验（curl `--fail`、完整传输），并把它的 SHA-256 记录在 `<文件>.ccb-sha256` 边车文件中。之后的缓存命中会对照边车文件校验，因此损坏的缓存文件会以 `CCB-E3020` 失败，而不是悄悄毒化一次构建。
- 没有边车的缓存文件（手工放进去的，或旧版 CCB 留下的）会在首次使用时被信任并收编：它的 SHA-256 会被记录下来，供之后的命中使用。Explain 和 dry-run 模式永远不会写边车文件。

## 封闭性：setup 预取，构建永不下载

*ccb-maven-hermetic*

`ccb setup` 是唯一允许访问网络的命令（spec §6.1）：

- 在带有 `[deps] maven` 的项目中，`ccb setup` 会把每个直接 + 传递构件预取到缓存中（在 SDK 步骤之后、最终验证之前），并报告 `maven: prefetched N artifacts (A aar, J jar)`。预取失败会带着诊断停止 setup——半预取的项目永远不会被报告为就绪。预取会为每个解析出的 POM 取回完整的父 POM 链，并重新下载版本元数据的最新版本，因此范围和快照会浮动到最新的匹配项。当所有仓库都无法提供最新的元数据（无网络、仓库宕机）时，预取会在缓存副本存在且其记录的校验和仍能验证时重用它，因此 setup 对已解析过的范围和快照仍可离线工作；缓存副本校验和失败时以 `CCB-E3020` 失败。在带有 `[build] kotlin_plugins` 的项目中，setup 还会预取插件 jar，并报告 `maven: prefetched N compiler plugin jars`。
- `ccb build` 和 `ccb check` 只解析缓存。某个从未预取过的坐标会以 `CCB-E3021` 失败，注明该坐标并告诉你运行 `ccb setup`。失败发生在第 0 阶段，在任何构建阶段运行之前。
- 工作流：添加一个坐标，运行 `ccb setup`，然后离线构建。删除缓存（或在新机器上检出）只是意味着再运行一次 `ccb setup`。

`ccb check` 会在成功时报告解析出的集合：`maven: N artifacts (A aar, J jar)`。配置了排除项时，check 还会报告它们：`maven: excluded <g:a>, ...`（`--json` 输出中还有一个 `maven_excluded` 数组）。配置了编译器插件时，check 还会报告 `kotlin plugins: N jars`。

## 锁文件（`ccb.lock`）

*ccb-maven-lockfile*

`ccb setup` 会在成功预取后把完整解析出的树写入项目根目录的 `ccb.lock`，`ccb check` / `ccb build` 在锁文件存在时强制执行它：

- 格式：每行一个坐标，按 `group:artifact` 排序，附带打包类型和该构件的 SHA-256：`com.example:lib:1.0 aar <sha256>`。注释行（`#`）会被忽略。对于 `pom` 打包类型（没有构件文件），记录的哈希是 POM 的哈希，因此改动过的 BOM 仍会使强制执行失败。
- 强制执行是精确的：解析出的版本、打包类型或哈希与锁文件不符会以 `CCB-E3023` 失败，注明该坐标；解析出的坐标在锁文件中缺失，或锁定的坐标不再能解析时也是如此。过期的锁文件永远不会悄悄解析出别的东西：运行 `ccb setup` 重新生成它（setup 会根据声明重新解析并覆盖该文件，即使存在过期的锁文件）。
- 没有锁文件意味着没有强制执行：锁文件之前的项目行为与之前完全相同。没有 `[deps] maven` 的项目永远不会写入或查阅锁文件，因此删除所有 Maven 坐标后，过期的 `ccb.lock` 会无害地留在原地。
- 锁文件是项目文件：提交它。它让一次检出可复现，而无需信任缓存：缓存按坐标键控，但锁文件固定了确切的树（包括传递版本）和每个构件的哈希。
