<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/setup-tools.md. -->

# 安装工具

[文档索引](index.md) · [设置](setup.md)

*ccb-setup-tools*

## 快速路径

- 运行 `ccb setup`。
- 回答提示。
- 正常运行以 `toolchain check: ok` 结尾，然后是 `SDK ready`。
- 不需要再手动安装任何东西。

## 适用于所有工具的规则

*ccb-setup-rules*

- 优先级，从高到低：`[sdk]` 键、环境变量、SDK 默认值、PATH 上可运行的副本。
- 空的环境变量值视同未设置。
- 损坏的候选：告警（`CCB-W2009`，指明来源和路径）并回退到下一个候选。永不静默。
- 同样的规则适用于 `JAVA_HOME` 的 java（低于 17 或无法运行）和 `KOTLIN_HOME` / `[sdk] kotlin_home` 的 kotlinc（不是 2.x 或无法运行）：接下来尝试 PATH 上的副本。
- 提示：`--yes` 不经询问直接安装。在 TTY 上，setup 询问一次。没有 TTY 且没有 `--yes`：setup 跳过安装并说明。例外：JDK 会中止 setup，而不是跳过。
- `--upgrade` 只重新安装 setup 管理的工具。永不触碰用户管理的工具。永不提升配置固定的版本。隐含 `--yes`。

## 安装缺失的 JDK

*ccb-setup-jdk*

**何时运行：**没有 JDK 17+ 可以解析。

**做什么：**

- 用平台的包管理器安装 OpenJDK 17：

| 平台 | 安装器 |
| -------- | --------- |
| Termux（通过 `$PREFIX/bin/pkg` 检测） | `pkg install -y openjdk-17` |
| 常规 Linux | `apt-get`（Debian/Ubuntu，`openjdk-17-jdk`）、`dnf`/`yum`（`java-17-openjdk-devel`）、`pacman`（`jdk17-openjdk`）、`zypper`（`java-17-openjdk-devel`）或 `apk`（`openjdk17`）——以 PATH 上有的为准 |
| 其他任何平台，或找不到安装器时 | 普通的手动安装消息（安装 JDK 17+，设置 `JAVA_HOME` 或把 `java` 放到 PATH 上），退出码 3 |

- 非 root 运行时，如果可用，命令会在 `sudo` 下运行。
- 既无 root 也无 sudo 时则没有可用的安装器，setup 会报告这一点。
- 安装后，setup 会重新解析 `java`，如果仍然找不到则失败。
- 当 `JAVA_HOME` 未设置时，setup 还会把它指向解析出的 JDK，供其自身的 sdkmanager 调用使用（存在时使用 Termux 的 `$PREFIX/lib/jvm/java-17-openjdk`，否则使用 `java` 路径的 `bin/` 的父目录）。

**问你什么：**在 TTY 上：`Install OpenJDK 17 via \<installer\>? [y/N]`。仅在回答 `y`/`yes` 时安装。

**失败时：**

- 任何其他回答都会中止 setup。
- 没有 TTY 且没有 `--yes`：setup 中止安装，并告诉你在终端中运行或传入 `--yes`。
- 报告成功却未提供可用 JDK 的包管理器不会被误认为成功。

## 安装缺失的 kotlinc

*ccb-setup-kotlinc*

**何时运行：**没有可用的 kotlinc 2.x 可以解析（缺失，或版本过旧）。

**做什么：**

- 把官方 Kotlin 编译器 2.4.21 安装到 `<sdk-home>/kotlinc`。
- 解析器会在最后手段时找到它：在 `[sdk] kotlin_home`、`KOTLIN_HOME`、PATH 之后。
- 存档 `kotlin-compiler-2.4.21.zip`，来自 JetBrains 的官方 GitHub 发布。
- 解压前用固定的 SHA-256 校验。
- 需要 PATH 上有 `unzip`。
- 找到非 2.x 的 kotlinc 时（例如 PATH 上有一个旧版本）：setup 仍会安装 2.4.21，但会警告——在旧版本被移除、或 `[sdk] kotlin_home` / `KOTLIN_HOME` 指向 SDK-home 安装之前，构建仍会继续选用旧版本。
- 覆盖：`CCB_KOTLIN_URL` 替换下载源，`CCB_KOTLIN_SHA256` 替换期望的哈希。
- 自定义 URL 但没有自定义哈希时，会跳过校验和验证，并给出提示。固定的哈希仅适用于官方发布。
- `ccb setup --upgrade` 会在 setup 管理的（SDK-home）kotlinc 不是固定版本时重新安装它。用户管理的 kotlinc（配置、`KOTLIN_HOME`、PATH）永远不会被 `--upgrade` 触碰，SDK 组件版本也仍由配置固定——`--upgrade` 不是“全部最新”开关。

**问你什么：**什么也不问。目标是 CCB 自己的目录，而非系统包，因此没有提示，`--yes` 对这一步也不需要。

**失败时：**安装后，setup 会运行新的 `kotlinc -version`，如果它没有报告 2.x 则失败。

## 安装 NDK

*ccb-setup-ndk*

**何时运行：**项目声明 `[ndk]` 并带有 `[sdk] ndk_version`，且 `<sdk-home>/ndk/<version>` 缺失。

- 没有 `[ndk]`：跳过。
- 有 `[ndk]` 但没有 `ndk_version`：同样跳过。它无法安装；构建会报告缺失的版本。

**做什么：**

- 通过 sdkmanager（`ndk;<version>`）安装该修订版。
- 验证目录已落地。

**问你什么：**什么也不问。

**失败时：**无。

## r8

*ccb-setup-r8*

**何时运行：**minify 项目运行 `ccb setup`，且没有 r8 jar。

**做什么：**

- 把官方 jar 9.5.28 安装到 `<sdk-home>/r8/r8.jar`。
- 用固定的 SHA-256 校验。
- r8 不随 build-tools 提供。它通过 Google 的 Maven 仓库分发（`com.android.tools:r8`）。
- 也可以把 `[sdk] r8_jar` 设置为下载的 r8 jar（例如来自 `https://dl.google.com/dl/android/maven2/com/android/tools/r8/` 的 `r8-9.5.28.jar`）。
- 当 `[sdk] r8_jar` 未设置时，构建会选用 setup 管理的副本。显式指定的 jar 始终优先。
- Setup 会验证它能运行：`java -cp <jar> com.android.tools.r8.R8 --version`。该 jar 的 manifest Main-Class 已损坏，因此像构建时一样显式调用该类。
- 覆盖：`CCB_R8_URL` 和 `CCB_R8_SHA256`，语义与 kotlinc 的相同。
- 使用 `--upgrade` 时，哈希与固定值不同的 setup 管理 jar 会被重新安装。自定义 URL/哈希不受升级管理。

**问你什么：**什么也不问。

**失败时：**

- `minify = true` 但没有 `r8_jar`（显式或 setup 管理的都没有）的 release 构建会失败，错误为 `CCB-E3014`。
- minify 和 `proguard_rules`：见 [build.md](build.md#dex第-8-阶段)。

## 主机工具（Termux 和 Linux）

*ccb-setup-host-tools*

**何时运行：**SDK 步骤之后。SDK 的原生工具可能存在却无法运行：在 Termux（aarch64）上，build-tools 的 `aapt2` 和 `zipalign` 以及 platform-tools 的 `adb` 都是仅 x86-64 的。

**做什么：**

- 检查每个主机工具：可运行的 SDK 副本优先，其次是 PATH 上可运行的副本，否则——当没有覆盖固定选择时——setup 会安装平台软件包。
- Termux（`$PREFIX/bin/pkg`）：从官方仓库安装 `aapt2` 和 `android-tools`（用于 adb）。`zipalign` 从 rendiix 仓库安装（见下文），仅在官方仓库没有候选时使用。
- 常规 Linux：从发行版包管理器安装 `adb`（apt 上为 `adb`，其他地方为 `android-tools`，安装器检测和 sudo 规则与 JDK 安装相同）。
- Linux 上的 `aapt2`/`zipalign` 在 x86-64 上是 SDK 原生的，没有软件包修复办法。在 aarch64 Linux 上，最终验证会改为发出警告。
- 覆盖（`[sdk]` 键或 `CCB_*` 环境变量）会固定选择：对于被覆盖的工具，setup 永远不会安装。
- 每次安装后，setup 会验证 PATH 上有可运行的副本。

**问你什么：**在 TTY 上，setup 会询问一次，指明工具（以及 zipalign 需要时涉及的 rendiix 仓库）。拒绝也只是跳过安装。

**失败时：**

- 没有 TTY 且没有 `--yes` 时，setup 会打印一条说明并继续。主机工具是尽力而为，与 JDK 不同，没有 JDK setup 无法继续。
- 安装失败会报错：setup 已经承诺安装。

### 第三方 Termux 仓库（rendiix）

*ccb-setup-rendiix*

**何时运行：**setup 在 Termux 上需要 `zipalign`。官方 Termux 仓库没有 `zipalign`。

**做什么：**

- 先检查 `apt-cache policy zipalign`。有候选意味着官方（或已添加的）仓库提供了它，setup 会直接安装。
- 只有在没有候选时，setup 才会添加 rendiix 仓库，再从中安装 `zipalign`：
  - 列表文件 `$PREFIX/etc/apt/sources.list.d/rendiix.list`：`deb https://rendiix.github.io android-tools termux`。
  - 密钥 `https://rendiix.github.io/rendiix.gpg` 放入 `$PREFIX/etc/apt/trusted.gpg.d/`。
  - 然后运行 `apt update`。
- 添加仓库是幂等的：已有的列表文件会跳过整个添加过程。
- 添加失败时会再次删除列表文件，以便重试时重新添加。

**问你什么：**在添加任何内容之前，提示中会指明 rendiix。信任提示：rendiix 是第三方仓库，使用自断言的密钥，不是官方 Termux 源。

**失败时：**无。

## 自定义工具路径

*ccb-setup-custom-paths*

`aapt2`、`zipalign` 和 `adb` 不必来自 SDK。

**何时运行：**每次构建、安装和运行。解析在每次使用时发生，而不是只在 setup 时发生一次。

**做什么：**

- 在 `ccb.toml` 中设置路径：

```toml
[sdk]
aapt2 = "/path/to/aapt2"
zipalign = "/path/to/zipalign"
adb = "/path/to/adb"
```

- 或设置环境变量 `CCB_AAPT2`、`CCB_ZIPALIGN`、`CCB_ADB`。
- 优先级，从高到低：
  1. `[sdk]` 键。
  2. 环境变量。
  3. SDK 默认值：aapt2/zipalign 为 `<sdk-home>/build-tools/<version>/<tool>`，adb 为 `<sdk-home>/platform-tools/adb`。
  4. PATH 上可运行的副本。
- 相对值会按原样使用：相对于工具运行时的当前工作目录，而非项目根目录或 SDK home。

**问你什么：**什么也不问。自定义路径从不提示。

**失败时：**

- 损坏的候选会告警（`CCB-W2009`，指明来源和路径）并回退到下一个候选。
- 损坏指缺失、不可执行，或存在但无法运行（架构错误）。
- 只有当所有候选都不可用时，解析才会以 `CCB-E2009` 失败。
- 告警在文本和 `--json` 模式下都打印到 stderr（`--json` 时为 `{"event":"warning",...}`）。它们不计入 `check --warnings-as-errors`。
- `ccb doctor` 和 `ccb check` 会以文本和 `--json` 输出打印 aapt2 和 zipalign 的有效路径及其来源（`config`、`env`、`default` 或 `path`）。

例如：在 Termux（aarch64）上，SDK build-tools 的 `aapt2` 是仅 x86-64 的二进制，无法原生运行，而 Termux 软件包的 `aapt2` 可以原生运行。

```toml
[sdk]
aapt2 = "/data/data/com.termux/files/usr/bin/aapt2"
```

或在 shell 中设置 `CCB_AAPT2=$PREFIX/bin/aapt2`——或者直接安装 Termux 软件包，让 PATH 回退找到它。TOML 值不会经过 shell 展开。

注：“可运行”通过实际启动工具来证明（`aapt2 version`、`adb version`、`zipalign` 不带参数——除 127（执行失败退出码）之外的任何退出码都算数）。

## 下载缓存

*ccb-setup-download-cache*

**何时运行：**每次固定下载：cmdline-tools、kotlinc、r8。

**做什么：**

- 缓存在 `$XDG_CACHE_HOME/ccb/downloads` 下（否则为 `~/.cache/ccb/downloads`）。
- 按 URL basename 作为键。当缓存副本的哈希匹配时复用。
- 约 250MB 的 setup 下载每个版本只需获取一次，即使跨 SDK home 也是如此。
- 部分下载会在下次运行时续传（curl `-C -`）。拒绝范围请求的服务器会回退到全新下载。
- 未固定的下载和 `file://` URL 永远不会缓存。
- 当没有可用的缓存目录时，setup 会直接下载并仍然校验哈希。

**问你什么：**什么也不问。

**失败时：**无。
