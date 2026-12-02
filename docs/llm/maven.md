<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/maven.md. -->

# 远程 Maven 依赖

[文档索引](index.md)

*ccb-maven*

CCB 解析 `ccb.toml` 中声明的远程 Maven 构件，并把它们像本地 AAR/JAR 一样喂给 deps 步骤。没有 Gradle：没有 daemon、没有构建脚本、没有插件解析——只有 POM 解析、下载和本地缓存。

子页面：[解析](maven-resolve.md) · [缓存、封闭性、锁文件](maven-cache.md) · [故障排查](maven-troubleshooting.md)

## 声明依赖

*ccb-maven-declare*

```toml
[deps]
maven = [
  "androidx.core:core-ktx:1.13.1",
  "com.google.code.gson:gson:2.11.0",
]
maven_central = true
```

- `maven`：`group:artifact:version` 坐标数组。版本规格：
  - 确切版本：`1.13.1`
  - 范围：`[1.0,2.0)`、`[1.0]`、`(,1.5]`——从该构件的 `maven-metadata.xml` 解析；范围内已发布的最高版本获胜
  - `LATEST` / `RELEASE`：来自元数据的 `<latest>` / `<release>` 标签
  - `-SNAPSHOT`：`1.0-SNAPSHOT` 会解析为快照元数据中最新的带时间戳构建（`1.0-20261126.123456-3`）；锁文件记录具体的带时间戳版本
  版本比较遵循 Maven 的 ComparableVersion 规则（数字标记按数值比较；限定符顺序为 alpha < beta < milestone < rc < snapshot < release < sp；`1.0` == `1.0.0`）。没有已发布版本满足的范围，或没有快照元数据的快照，会以 `CCB-E3019` 失败。落在 `-SNAPSHOT` 版本上的范围、`LATEST` 或 `RELEASE` 会像直接的 `-SNAPSHOT` 规格一样解析为快照元数据中最新的带时间戳构建——永远不会取一个字面的 `…-2.0-SNAPSHOT.jar`。元数据在 setup 时会重新下载最新版本，因此范围和快照会浮动；仅用缓存的构建使用缓存的副本，因此构建永远不会下载。本地 `jars`/`aars` 可与 `maven` 并用。
- `maven_central`：为 `true` 时，在 Google Maven 之后搜索 Maven Central。默认 `false`：仅 Google Maven。
- `maven_profiles`：要激活的 profile id 数组（见[解析](maven-resolve.md#profiles)）。默认空：只有 `<activeByDefault>` 的 profile 会生效。
- `maven_pgp_keys`：指向 armored OpenPGP 公钥文件的路径，是 PGP 验证的信任锚（见下面的 PGP 验证）。默认空：只有校验和，不做 PGP。
- `maven_repos`：额外仓库数组（见下面的仓库）。
- `maven_exclude`：排除项数组，每个为 `group:artifact`（所有版本）或 `group:artifact:version`（仅该版本）。被排除的构件永远不会解析，即使是传递依赖。排除一个直接依赖是加载时的配置错误，错误为 `CCB-E1005`，注明排除项和该依赖；排除某个直接依赖的其他版本是允许的。POM 中按依赖的 `<exclusions>` 同样生效（见[解析](maven-resolve.md)）；子 POM 重新声明父 POM 的依赖或 dependencyManagement 条目时，父 POM 的排除项会保留（合并），不会丢弃；profile 依赖与 POM 自身的依赖重复时同样如此。

## PGP 验证

*ccb-maven-pgp*

设置 `[deps] maven_pgp_keys = "keys.asc"` 后，每个下载的 AAR 和 JAR 都会对照其 detached `.asc` 签名验证，只信任该文件中的密钥（armored，一个或多个 `PUBLIC KEY BLOCK`）。POM 不做签名检查：其完整性由已发布校验和加锁文件哈希保证。

- 支持：RSA 公钥（算法 1）、v4 签名、类型 `0x00`（二进制文档）、哈希 SHA-1、SHA-256 或 SHA-512。其他任何情况都会使解析以 `CCB-E3026` 失败并注明原因：没有发布 `.asc`、签名错误、没有可信密钥匹配签发者、密钥文件不可读，或不支持的算法或版本——不支持的哈希请用 SHA-256 重新签名。
- `.asc` 在 setup 时会重新下载最新版本（先从提供该构件的仓库，再试其他仓库）；没有任何仓库提供时，会重用缓存的 `.asc`。仅用缓存的构建使用缓存的 `.asc`，没有时会以 `CCB-E3026` 失败——运行 `ccb setup` 预取它。
- 刚下载下来但验证失败的构件永远不会留在缓存中；缓存命中验证失败时会一直失败，直到下一次 setup 重新下载它。
- 没有设置 `maven_pgp_keys` 时行为不变：只有校验和，已发布的 `.asc` 会被忽略。
- 编译器插件 jar 同样验证。

## 编译器插件

*ccb-maven-plugins*

`[build] kotlin_plugins` 以 Maven 坐标声明 kotlinc 编译器插件：

```toml
[build]
kotlin_plugins = ["org.jetbrains.kotlin:kotlin-compose-compiler-plugin:2.4.21"]
kotlin_plugin_options = ["androidx.compose.compiler.plugins.kotlin:generateFunctionKeyMetaClasses=true"]
```

- 插件坐标必须是确切版本（范围、`LATEST`、`RELEASE`、`-SNAPSHOT` 会在配置加载时以 `CCB-E1005` 被拒绝）：插件必须与 kotlinc 版本匹配。
- 插件 jar 像任何构件一样通过 Maven 解析（相同的仓库、缓存和校验和），但不做传递遍历：插件 jar 必须是自包含的。`pom` 或 `aar` 打包类型会以 `CCB-E3019` 失败。插件 jar 不在 `ccb.lock` 中：`ccb.toml` 中的确切坐标就是它们的固定版本。
- `ccb setup` 会随 Maven 构件一起预取插件 jar；`ccb check` 会报告 `kotlin plugins: N jars`；缓存缺失时构建会在第 0 阶段以 `CCB-E3021` 失败。
- kotlinc 会为每个插件 jar 得到 `-Xplugin=<jar>`，并为每个 `kotlin_plugin_options` 条目得到 `-P plugin:<id>:<key>=<value>`（每个选项的格式为 `plugin-id:key=value`）。编译指纹包含插件 jar 和选项，因此改动其中任何一个都会重新编译。
- Compose：Compose 编译器插件的路径是 `org.jetbrains.kotlin:kotlin-compose-compiler-plugin:<kotlin-version>`，配合 `maven_central = true`，以及来自 Google Maven 的 Compose 库（runtime、ui、foundation-layout、material3、activity-compose）。使用普通的构件，不要使用 `kotlin-compose-compiler-plugin-embeddable`：`-embeddable` 变体是为 Gradle 的内嵌编译器构建的（带阴影的 `org.jetbrains.kotlin.com.intellij.*` 类），而 CCB 运行的是独立的 `kotlinc`，其 `kotlin-compiler.jar` 携带的是未带阴影的 `com.intellij.*` 类——`-embeddable` 插件会使 kotlinc 以 `ClassNotFoundException` 崩溃。直接固定 `androidx.core:core-ktx`（activity 1.13.0 对应 1.18.0）：否则最近者获胜会保留某些 Compose 库声明的较旧 core（1.16.0），而它缺少 `ComponentActivity` 1.13.0 需要的 `PictureInPictureProvider` 超类型——Gradle 的最新者获胜掩盖了这一点，Maven 的最近者获胜不会。同样适用于 `androidx.activity:activity-ktx`（1.13.0）、`androidx.lifecycle:lifecycle-runtime-ktx`（2.10.0）、`androidx.lifecycle:lifecycle-viewmodel-ktx`（2.10.0），以及 savedstate 三件套（`androidx.savedstate:savedstate` 1.5.0、`androidx.savedstate:savedstate-compose-android` 1.5.0、`androidx.savedstate:savedstate-ktx` 1.5.0——第一个带来 `kotlinx-serialization-core` 1.7.3，而 `runtime-saveable` 需要它）：较旧版本打包的类在较新版本中已经移动，因此过期的版本会在 dex 时造成类重复。还要排除 `androidx.compose.animation:animation-core`：动画库以两个二进制不兼容的名称发布——新的 KMP `animation-core`（1.2.1，重写过的 `Transition` API）和旧的 `animation-core-android`（1.12.0）。Material3 1.5.0 和旧的动画系列调用的都是旧 core 独有的方法，而图中没有任何东西调用新 core 的独有方法，因此应该保留旧 core。一个最小的 Compose 示例可以用 `ccb build` 端到端构建。

## 仓库

*ccb-maven-repos*

- Google Maven（`https://dl.google.com/dl/android/maven2/`）永远排第一。
- Maven Central（`https://repo.maven.apache.org/maven2/`）排第二，仅当 `maven_central = true` 时。
- 额外仓库按声明顺序排在 Google Maven 和 Central 之后：`[deps] maven_repos = ["https://repo.example.com/maven2", "https://priv.example.com/m2 alice env:PRIV_PASS"]`。每个条目是一个基础 URL，或 `url username password-source`，其中密码来源是 `env:VAR`（在解析时从环境中读取）或字面密码。凭据只通过 curl 的 `-u` 参数传递，绝不会出现在 URL、日志或诊断中：URL 中的 userinfo（`user:pass@host`）会在配置加载时以 `CCB-E1005` 被拒绝，缺失的凭据变量会以 `CCB-E3019` 失败，注明仓库和该变量。
- 没有按依赖选择仓库：每个坐标都会按顺序在每个已配置仓库中尝试，第一个提供 POM 的仓库获胜。

测试覆盖：`CCB_MAVEN_REPOS`（逗号分隔的基础 URL 列表）会整体替换已配置的仓库。它的存在是为了让测试可以指向本地 `file://` 夹具仓库；它不是添加私有仓库的支持方式。

## 打包类型：AAR 或 JAR

*ccb-maven-packaging*

构件类型来自该构件 POM 的 `<packaging>`：

| 打包类型 | 结果 |
| --------- | ------ |
| `aar` | 作为 AAR 下载，与本地 AAR 完全一样处理（解压、`classes.jar` 进 classpath、`res/` 合并、manifest 合并）。 |
| `jar`（或缺失 `<packaging>`，Maven 默认即为 jar） | 作为 JAR 下载，放到编译 classpath 和 dex 输入上。 |
| `pom` | 不下载构件；该 POM 自身的依赖仍会解析（BOM 风格 POM 就是这样处理的）。 |
| 其他任何值 | `CCB-E3019`，注明该坐标。 |

## 限制

*ccb-maven-limits*

- Profile 激活会求值 `<jdk>`、`<os>`、`<property>` 和 `<file>`（见[解析](maven-resolve.md#profiles)）。POM 自身的 `<properties>` 永远不会激活 profile；只有环境属性会。不支持的激活形式仍会以 `CCB-E3019` 大声失败并注明该 profile；`maven_profiles` 中匹配不到任何已解析 POM 的 id 会以 `--verbose` 注明（通常是拼写错误）。
- `<scope>import</scope>` 的 dependencyManagement 条目（BOM 导入）不会被应用：被导入的 BOM 永远不会被取回，其受管版本永远不会生效；版本只存在于被导入 BOM 中的无版本依赖会以 `CCB-E3019` 失败并注明原因。
- 依赖上的 `<classifier>` 会被忽略：取回基础构件（以 `--verbose` 注明）；`jar` / `aar` / `pom` 之外的 `<type>` 同样会被忽略，打包类型来自构件 POM（以 `--verbose` 注明）。
