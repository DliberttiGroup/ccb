<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/maven-resolve.md. -->

# Maven 解析：传递依赖与 Profiles

[文档索引](index.md) · [Maven](maven.md)

*ccb-maven-transitive*

直接与传递依赖从 POM 的 `<dependencies>` 解析：

- 作用域：`compile`（包括未写作用域，Maven 视为 compile）与 `runtime` 会解析。`test`、`provided`、`system`、`import` 跳过，标记为 `<optional>true</optional>` 的依赖也跳过。依赖未声明作用域或未声明 `<optional>` 时，改用其 `<dependencyManagement>` 条目的值。
- 版本冲突按最近者获胜解决：从直接声明出发广度优先遍历，某个 `group:artifact` 首次见到的版本获胜。之后更深（或同深度靠后声明）的版本会被跳过；用 `--verbose` 时，跳过打印为 `maven: <g:a>: requested <v>, using nearest <w>`。最近者获胜只按 `group:artifact` 判定，在失败分支的版本规格解析之前：失败的传递范围、`LATEST`、`RELEASE` 或 `-SNAPSHOT` 永远不会取回元数据，因此失败分支不会因为它不需要的元数据而导致构建失败。完全没有版本的依赖即使在失败分支上也会失败（见下）：缺失版本是格式错误的 POM，不是解析细节。
- 循环安全：已见过的 `group:artifact` 永远不会重新入队。
- 属性：`${...}` 从同一 POM 的 `<properties>` 以及 `project.groupId` / `project.artifactId` / `project.version` 解析，另外环境变量可写为 `${env:VAR}`。依赖版本也可以来自同一 POM 的 `<dependencyManagement>` 条目。父引用（`<parent><version>${v}</version></parent>`）按声明它的 POM 代入，而不是按合并后的子集：子 POM 的同名属性不能把祖父查找重定向。
- 父 POM：当 POM 带有 `<parent>` 块时，父 POM 会从同一仓库取回（与任何其他 POM 相同的缓存和校验和规则），并应用到子 POM 上，沿链递归向上。父 POM 的 `<properties>`、`<dependencyManagement>`、`<dependencies>` 和 `<profiles>` 会合并进子 POM：子 POM 的条目获胜，父 POM 之间最近的祖先获胜；`${...}` 展开使用合并后的集合。省略 `groupId` 或 `version` 的 POM 会从其 `<parent>` 块继承这些值。链最多 10 个祖先；更长的链，或循环（父坐标重复链中更早的坐标），会以 `CCB-E3024` 失败，注明该链。父版本本身也可以是一个范围或 `-SNAPSHOT` 规格。
- 排除项：依赖的 `<exclusions>` 会剪掉声明边之下的子树：被排除的 `group:artifact` 在声明依赖之下永远不会解析，排除项会沿路径向下继承（被排除构件的传递依赖即使在更深处到达也会被剪掉），但永远不会泄漏到兄弟分支——通过干净边到达的同一构件仍然会解析；被排除的构件永远不会进入已见集合，因此永远不会赢得最近者获胜。父 POM 声明的排除项（在其 `<dependencies>` 条目上）和 `<dependencyManagement>` 中的排除项，在边被继承时同样适用。子 POM 重新声明父 POM 的依赖或 dependencyManagement 条目，或 profile 依赖与 POM 自身的依赖重复时，排除项会合并：父 POM（或 POM）的排除项会与子 POM（或 profile）的排除项一起保留，永远不会被先胜或替换丢弃。项目级排除项（`[deps] maven_exclude`）同样在最近者获胜之前检查：被排除的构件永远不会进入已见集合，因此被排除的版本永远不会获胜，同一构件的另一个版本可以从之后的路径获胜。被排除构件自身的传递依赖会随之剪掉：永远不会入队。使用 `--verbose` 时，每次跳过的排除项会打印为 `maven: <g:a:v>: excluded, skipping`（项目级、带版本）或 `maven: <coord>: dependency <g:a> is excluded, skipping`（不带版本 / 按依赖）。
- KMP 变体：当某个 `-jvm` 构件的 `-android` 兄弟构件（同一 group、同一版本）也被解析出来时，该 `-jvm` 构件会被丢弃——Kotlin 多平台库会同时发布两者，而 dex 会拒绝两者都定义的类。没有 `-android` 兄弟构件的 `-jvm` 构件会被保留（纯 JVM 库没有兄弟构件）。兄弟构件必须是同一版本；版本不匹配时两者都保留。
- Profiles：见下文。
- 经过 dependencyManagement 回退后仍没有版本的依赖，会以 `CCB-E3019` 失败，注明该依赖。当 POM 以 `<scope>import</scope>` 导入 BOM（不支持，见下文）时，诊断会说明这一点：该版本可能只存在于被导入的 BOM 中。
- `<dependencyManagement>` 中的 `<scope>import</scope>` 条目（BOM 导入）不会被应用：被导入的 BOM 永远不会被取回，其受管版本永远不会生效；使用 `--verbose` 时，每次导入会注明为 `maven: <coord>: dependencyManagement imports BOM <g:a:v> with <scope>import</scope>, which CCB does not support`。
- 依赖的 `<classifier>` 会被忽略（取回基础构件），`jar` / `aar` / `pom` 之外的 `<type>` 也会被忽略（打包类型来自构件 POM）；两者都会以 `--verbose` 注明为 `maven: <coord>: dependency <g:a> requests classifier '<c>', which CCB ignores` / `requests type '<t>', which CCB ignores`。

## Profiles

*ccb-maven-profiles*

- 当某个 profile 的 id 列在 `[deps] maven_profiles` 中、它的 `<activation>` 条件成立，或——当列表为空且它没有其他条件时——它的 `<activation><activeByDefault>` 为 true 时，它是激活的。显式列出的 id 永远获胜；即使列表非空，条件成立也会激活。使用 `--verbose` 时，每个未激活的 profile 会注明为 `maven: <coord>: profile '<id>' stays inactive: <why>`。
- 激活条件，全部都必须成立：
  - `<jdk>`：版本规格——确切值（`17`）、前缀（`17.0`）或范围（`[17,21)`）。JDK 版本在设置时取自 `CCB_JDK_VERSION`，否则取自 `java -version`（`$JAVA_HOME/bin/java`，再是 `PATH`）。格式错误的范围会使解析以 `CCB-E3019` 失败。前缀匹配会在两边各去掉一个前导 `1.`（`1.8` 匹配 `1.8.0_292`）。
  - `<os>`：`<name>`（不区分大小写的子串）、`<family>`（`windows` / `mac` / `unix`）、`<arch>`（规范化：`amd64` 即 `x86_64`，`arm64` 即 `aarch64`）、`<version>`（release 的前缀）。从 `uname()` 读取。
  - `<property>`：`<name>`（有时还有 `<value>`），只对照环境属性——POM 自身的 `<properties>` 永远不会激活 profile。
  - `<file>`：`<exists>` 和/或 `<missing>`，路径相对于项目根目录（允许 `${basedir}` 前缀），绝对路径按原样使用。两者都给出时两者都必须成立；没有项目根目录时该 profile 保持未激活。
- 激活的 profile 的属性和 dependencyManagement 会就地覆盖 POM 自身的；它的依赖会追加到 POM 自身的依赖之后。继承自父 POM 的 profile 同样如此。
- `maven_profiles` 中未知的 profile id 不会激活任何东西，也不会使任何东西失败。使用 `--verbose` 时，它会在遍历结束后注明为 `maven: profile '<id>' in [deps] maven_profiles matched no resolved POM`（通常是拼写错误）。
