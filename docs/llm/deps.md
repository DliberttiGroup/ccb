<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/deps.md. -->

# `ccb deps`

[文档索引](index.md) · [Maven](maven.md)

*ccb-deps*

`ccb deps` 打印已解析的依赖树，标注每个节点的版本来源，并列出解析器解决的冲突。

## 用法

```
ccb deps [--why GROUP:ARTIFACT[:VERSION]]
```

未声明 Maven 依赖：打印 `no Maven dependencies declared`，退出码 0。除 `--why` 外没有其他标志；`--json` 被拒绝，退出码 2（JSON 输出随 MCP 服务器到来）。

## 输出

```
dependencies (96 artifacts, 12 direct):
androidx.compose.runtime:runtime:1.13.0 (declared)
  androidx.compose.runtime:runtime-android:1.13.0
    ...

conflicts (197):
  org.jetbrains.kotlin:kotlin-stdlib: 2.0.0 requested by org.jetbrains.kotlinx:kotlinx-coroutines-core-jvm:1.9.0, resolved 2.2.20 (nearest wins)
  ...

heaviest: androidx.compose.material3:material3:1.5.0 pulls in 92 transitive artifacts
```

三节，顺序为：树、冲突、最重。

### 树

深度优先，从直接依赖按声明顺序展开。每个节点带括号标注：

| 标注 | 含义 |
| ---- | ---- |
| `(declared)` | 直接依赖，精确版本 |
| `(declared, version spec <spec> resolved to <v>)` | 直接依赖，范围 / `LATEST` / `RELEASE` / `-SNAPSHOT` |
| `(nearest wins: <parent> wanted <v>)` | 传递节点，请求的版本输给了更近的版本 |
| `(cycle)` | 路径上重复的祖先；子树不再重复打印 |

已在首次出现处打印过的子树不再重复，后续出现处在标注后加 `(*)` 标记：

```
com.example:util:1.0 (*)
```

标题计数包含 pom 打包的条目（解析为 pom 而非 jar/aar 的多平台根）。树是*已解析*的树：解析器丢弃的产物（例如有 `-android` 兄弟的 `-jvm` 变体）不会出现。

### 冲突

每个失败版本一行，按产物、失败版本、请求方去重：

```
  <group>:<artifact>: <失败版本> requested by <父级 g:a:v>, resolved <获胜版本> (nearest wins)
```

版本规格（范围、`LATEST`、`RELEASE`、`-SNAPSHOT`）永不出现于此：仅凭缓存的 POM 无法确定规格的选取，因此规格解析到某版本不算失败。

### 最重

拖入最多传递产物的依赖（去重后的产物数，不含自身；并列时取声明顺序第一个）。全部为直接依赖时省略此节。

## `--why`

`ccb deps --why <坐标>` 打印引入某依赖的链路，按同一树遍历顺序取最短：

```
androidx.annotation:annotation:1.8.1 is brought in by:
androidx.compose.runtime:runtime:1.13.0 (declared)
  androidx.collection:collection:1.6.0
    androidx.annotation:annotation:1.8.1
```

- 直接依赖：`<坐标> is declared directly in ccb.toml.`
- 传入的版本未被选中：链路前加一行 `note:`（`<传入版本> was not selected; resolved version is <v>`）。
- 引入它的边本身是失败边时，链路最后一行带 `(nearest wins: ... wanted ...)` 标注。
- 未知坐标：`error: no such dependency: ...`，退出码 2。
- 坐标格式错误：`error: malformed coordinate '...' (want group:artifact[:version])`，退出码 2。

## 仅读缓存

`ccb deps` 从不下载，只读 Maven 缓存（见 [Maven 缓存](maven.md#缓存与校验和)）。项目从未预取时，解析器报告 `CCB-E3021`（先预取：`ccb build` 或 `ccb maven-prefetch`）。存在锁文件时，解析器按构建时同样的方式强制执行。

## 树的重建方式

解析器公开 API 只返回已解析条目的扁平列表，没有边。`ccb deps` 通过重读缓存中每个产物的 POM 来重建边：

- 声明的依赖、`dependencyManagement` 默认值、`<parent>` 合并（子优先、最近祖先优先、深度上限 10）、`<properties>` 替换（`${project.groupId}`、`${project.artifactId}`、`${project.version}`、`${env:VAR}`）、激活的 profile、逐依赖的排除。
- 仅 compile 与 runtime 作用域，仅非可选。边仅在其目标属于已解析集合时成立；排除沿遍历向下继承。
- 无法解析的 POM，或无法定位的父 POM（范围 / `-SNAPSHOT` 父），退化为叶节点或丢失的边——永不编造版本。未在树中出现的已解析产物在 stderr 报告（`warning: N resolved artifact(s) not shown in the tree`）。

## 已知限制

- `--json` 暂不支持（退出码 2）。
- 版本规格的失败不列入冲突（见上）。
- 范围 / `-SNAPSHOT` 父 POM 无法在缓存中定位：该父的贡献被跳过。
- POM 字段中的 XML 实体不解码。
- profile 属性优先级为近似：普通条目优先于 profile 条目。
- 某节格式错误的 POM，该节退化为叶节点。
