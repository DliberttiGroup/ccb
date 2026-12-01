<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/cache-fingerprints.md. -->

# 缓存指纹：已审计的表

[文档索引](index.md) · [构建](build.md)

*ccb-cache-fingerprints*

一张已审计的任务 → 指纹输入表：每个流水线步骤的指纹覆盖什么、刻意不覆盖什么。写于整改指令的第 3 步，依据是 `test` 头 `de37a20` 的指纹代码——不是步骤被假定覆盖的内容。本审计发现的两个缺陷已在同一步修复（sign 别名与 cmake 配置输入）；两者见下文。

`tests/test_cache_meta.c` 对本文档做机械检查：下面每个 `fp` 块必须恰好列出代码为该任务添加的字面键，`ccb_config.h` / `ccb_module` 中的每个配置字段必须在配置覆盖表中有行，每个代码使用的缓存步骤必须在此有节。如果你添加指纹键、改动某步骤的输入、或添加配置键，请在同一提交中更新此表，否则测试失败。`tests/test_cache_regression.c` 对重要行做行为证明（恰好改动一个输入，断言恰好预期的任务重跑）。

`fp` 块读法：裸词是用 `ccb_fp_add` / `ccb_fp_addl` 添加的字面键（键的值在正文中说明）。`file:` 是用 `ccb_fp_add_file` 按内容哈希的输入（键是文件路径，值是它的 SHA-256）。`adhoc:` 是用字符串拼接而非构建器构建的指纹的组成部分（`align`、`sign`、`verify`）。

仅指纹匹配永远不会跳过某步骤：跳过还要求该步骤的输出仍存在且完整。各输出的验证级别见 [build.md](build.md)（“输出验证”）；本表在指纹之外列出每次跳过所做的验证，因为对两个输入而言，抓住变化的是输出检查——不是指纹（原生库的项目 `name`、AAR 文件名的库 `version`）。

## 工具指纹（全局）

*ccb-cache-fingerprints-tool*

一个字符串，由 `src/ccb_sdk.c` 中的 `ccb_sdk_toolchain_identity()` 构建——工具链身份的唯一定义——以 `tools` 存于 `build/ccb-cache.json`：

```
bt=<build-tools version>|aapt2=<aapt2 path>|zipalign=<zipalign path>
  |kt=<kotlinc version>|java=<java major>|compile=<compile_sdk>
```

不匹配会清空整个缓存：每个步骤重跑。这是工具链变化让不以工具本身为键的步骤失效的唯一方式。它刻意不记录的内容（第 2 步决定，指令 §1）：环境变量本身。步骤以之为键的是*已解析*的工具链身份——工具路径（aapt2、zipalign）与版本（kotlinc、java 主版本、compile SDK）。在两个同主版本的 JDK 之间切换 `JAVA_HOME` 因此不会让任何东西失效，因为同主版本 JDK 产出相同输出。它也不记录 NDK 版本或 cmake/make 路径：原生步骤自己以 NDK 版本为键，clang 步骤记录的是 NDK 版本而不是 clang 路径。

## 任务

### deps

缓存键 `deps`。提取已声明的 AAR。

```fp
file: each declared AAR ([deps] aars), by content hash
```

跳过还要求提取输出仍在：每个 AAR 的提取目录、每个提取出的 `classes.jar` 非空、每个 res/assets/jni 目录（`ccb_deps_outputs_valid`）。被截断但非空的 `classes.jar` 会通过该检查，在下游 javac/d8 处大声失败（`CCB-E3005`）——构建永远不会悄悄交付它；见 `test_cache_regression.c`。对损坏但非空 jar 的重新提取是后续工作，不是悄悄交付的风险。

### merge-manifest

缓存键 `merge-manifest`。把 AAR 的 manifest 合并进 app manifest。Manifest 直接从 AAR zip 读取，不是提取出的副本，因此合并 不依赖 deps 缓存。

```fp
app-manifest
file: each AAR manifest, by text (keyed by AAR path)
```

`app-manifest` 是 app manifest 文本；每个 AAR 以其 AAR 路径为键贡献其 manifest 文本，因此即使 AAR 路径不变，manifest 内容变化也会失效。跳过还要求合并后的 manifest 文件存在。

### compile-res

缓存键 `compile-res`。`aapt2 compile` 把每个资源目录编译进 `.flat` zip。

```fp
build_tools
aapt2
file: every file under each resource dir (app res + each AAR res dir), by content hash
```

跳过还要求每个编译出的 zip 存在。被截断的 zip 会通过存在性检查，在下游 link 处大声失败（`CCB-E3003`，aapt2 报告 "Invalid file"）——永远不会悄悄交付。

### link

缓存键 `link` 与 `link-aab`（分开，因此 APK 与 AAB 构建永远不会污染彼此缓存的 link 输出）。`aapt2 link` 生成 `linked.ap_`，生成 `R.java`。

```fp
build_tools
aapt2
package
overlay
version
version_code
min_sdk
target_sdk
compile_sdk
merge-manifest
compile-res
extra-package
file: compiled AAR resource zips
file: app manifest
file: android.jar
```

`overlay` 恒为 `1`；`merge-manifest` 与 `compile-res` 是上游步骤的指纹，因此上游步骤输入变化时 link 失效——即使上游输出字节碰巧相同（例如编译出相同 `.flat` 字节的资源编辑）。这是保守的，保守在这里是正确的：过期的 link 比多余的 link 更糟。`extra-package` 是每个 AAR 包一个键。跳过还要求 link 输出存在，且生成的 `R.java` 目录至少含一个非空生成文件。

### compile-code

缓存键 `compile-code`。`kotlinc`（Kotlin + `R.java` + Java），然后 `javac` 编译 Java 源码与生成的 `R.java`。

```fp
kotlinc
jvm_target
classpath
kotlin_plugin_option
file: Kotlin sources (.kt)
file: Java sources (java_dir + java_extra)
file: generated R.java
file: [deps] jars (when present)
file: AAR classes.jars (when present)
file: Kotlin plugin jars (when present)
```

`kotlinc` 是 kotlinc 版本；`classpath` 是 classpath *字符串*（android.jar + jar + AAR classes.jar 路径）——内容变化由 jar 文件哈希抓住，android.jar 内容由 `link` 哈希（这里的路径加工具指纹中的 `compile_sdk` 覆盖了代码步骤）。`kotlin_plugin_option` 是每个 `[build] kotlin_plugin_options` 条目一个键。跳过还要求 classes 目录至少含一个完整的 `.class` 文件（`CAFEBABE`），且每个生成的 `R.java` 都有 `R.class`：该步骤在编译前清空 classes 目录，因此失败的 `javac` 会让它没有 `R.class`，没有该检查，每次之后的构建都会交付一个没有它的 APK（第 3 步修复，由 `test_cache_regression.c` 证明）。

### dex

缓存键 `dex`。`d8`，release + 精简时为 `r8`。

```fp
build_tools
min_sdk
classes
tool
r8-keep
file: r8 jar (release + minify only)
file: proguard rules (release + minify only)
file: [deps] jars
file: AAR classes.jars
file: stdlib jar
```

`classes` 是依赖输出，不是源文件：已编译 `.class` 文件的哈希。只改注释的 Kotlin 改动会重跑 kotlinc，但 classes（以及每个下游指纹）保持相同，因此 dex 与下游跳过。`tool` 在 release + 精简时为 `r8`，否则缺失；`r8-keep` 是生成的 keep 规则文本（来自 manifest 与布局）。运行时每个 AAR classes.jar 以其缓存的每 AAR dex 到达 d8（有效时；见 dex-aar）；指纹仍哈希这些 jar。跳过还要求 dex 目录至少含一个完整的 `.dex` 文件（dex 魔数 + 与文件匹配的头大小）。

### dexcheck

没有指纹：它每次都运行，不计入 `steps_run`。它解析 dex 文件，在引用了未定义类时让构建失败（`CCB-E3025`）。

```fp
none: always runs, no fingerprint
```

### native (clang)

缓存键 `native-<abi>`，每个 ABI 一个。NDK clang 逐源码编译，链接进 `lib<处理过的项目名>.so`。

```fp
ndk
abi
min_sdk
page-size
cflag
dep-missing
file: [ndk] sources, by content hash
file: headers from the previous build's depfiles, by content hash
```

`page-size`（`16384`）只在 `arm64-v8a` 时存在。`dep-missing` 是 depfile 列出已不存在头文件时的标记（强制重建；重建时的编译随后报告真实错误，或在 include 消失时成功）。项目 `name` 刻意*不是*指纹键：跳过检查的是名字派生路径下的 `.so`（`lib<name>.so`，ELF 魔数），因此重命名后在新路径找不到 `.so`，触发重建。clang 路径记录的是 NDK 版本，不是 clang 路径。

### native (cmake)

缓存键 `native-<abi>`，每个 ABI 一个。CMake 驱动项目自己的 `CMakeLists.txt`，而不是逐源码 clang 步骤。

```fp
ndk
min_sdk
variant
cmake_arg
file: CMakeLists.txt, by content hash
```

第 3 步修复：此前指纹只有 lists 文件，因此改动 `[cmake] args`、`min_sdk`（`ANDROID_PLATFORM`）、`variant`（`CMAKE_BUILD_TYPE`）或 NDK 版本会悄悄复用旧 `.so`——跳过只检查 ABI 目录中*存在某个*完整的 `.so`。四者现在都是指纹键（`test_cache_regression.c` 证明了 `cmake_arg` 的情况）。cmake/make 二进制路径不做指纹，沿用 clang 的先例（NDK 版本覆盖 NDK 升级）。

### dex-stdlib

不是流水线任务：全局 stdlib dex 缓存（`$XDG_CACHE_HOME/ccb/dex-stdlib`，一个 `<key>.dex` 文件，以原子重命名发布）。它的键是 stdlib jar 哈希、min-api 与 build-tools 版本的指纹，因此 kotlinc 升级、min-api 变化或 build-tools 升级都会未命中并重新 dex。缺失或损坏的条目回退到 jar——构建永远不会因此缓存而失败，只是重新变慢。

```fp
stdlib
min_sdk
build_tools
```

### dex-aar

不是流水线任务：全局每 AAR dex 缓存（`$XDG_CACHE_HOME/ccb/dex-aar`，一个 `<key>.dex` 文件，以原子重命名发布）。它的键是 AAR 文件字节、min-api 与 build-tools 版本的指纹，因此 AAR 变化、min-api 变化或 build-tools 升级都会未命中并重新 dex。命中仍要求缓存的 dex 完整（dex 魔数 + 与磁盘文件匹配的头 file_size）：被截断或外来的条目会重新 dex，永不喂给 d8。缺失或损坏的条目回退到 jar——构建永远不会因此缓存而失败，只是重新变慢。R8 除外：它把 AAR 当作程序输入 JAR，而不是 dex。dex 步骤指纹不变（仍哈希提取出的 classes.jar），因此变化的 AAR 仍会重跑 dex 步骤；跳过的只是其中的每 AAR dex。

```fp
aar
min_sdk
build_tools
```

### module

缓存键 `module-<name>` 与 `library-<name>`，每个模块或路径库一个。模块构建（资源编译 + kotlinc/javac + classes jar + AAR 组装），带自己的指纹。

```fp
build_tools
aapt2
kotlinc
jvm_target
kotlin_plugin_option
file: android.jar
file: module manifest
file: module res files
file: module assets
file: module Kotlin sources (.kt)
file: module Java sources (.java)
file: [deps] jars
file: scoped classes jars (declared AAR, path-library, upstream)
file: Kotlin plugin jars (when present)
file: transitive upstream module AARs + their generated R.java
```

模块 `name` 在缓存键中，不在指纹中。跳过还要求模块 AAR 存在，模块有源码时 classes jar 存在。

### package

缓存键 `package` 与 `package-aab`。CCB 自己的 ZIP 写入器：链接条目、dex、assets、原生库（AAB 另加 `BundleConfig.pb`）。没有字面键——一切都是文件内容。

```fp
file: link output
file: dex files (archive name is a key)
file: assets, app + AAR (archive names are keys)
file: native .so files (archive names are keys)
```

`BundleConfig.pb` 是常量（`1.0.0`），不需要输入。跳过还要求未签名包存在。

### align

缓存键 `align`。`zipalign -f 4`。指纹是 ad-hoc 字符串，不是构建器指纹。

```fp
adhoc: zipalign path
adhoc: unsigned APK hash
```

跳过还要求对齐后的 APK 存在。被截断的对齐 APK 会改变其哈希，因此 sign 重跑，apksigner 大声失败（`CCB-E3009`），而不是交付它。

### sign

缓存键 `sign` 与 `sign-aab`。`apksigner`。指纹是 ad-hoc 字符串，不是构建器指纹。

```fp
adhoc: variant
adhoc: keystore path
adhoc: input APK hash
adhoc: keystore hash (when the keystore exists)
adhoc: keystore alias
```

第 3 步修复：此前别名缺失，因此切换 `[signing.debug] alias` / `[signing.release] alias` 会悄悄复用以前密钥签名的 APK——keystore 路径与哈希看不到这次切换。别名现在是指纹组成部分（`test_cache_regression.c` 用双别名 debug keystore 证明）。密码环境变量名与值永不做指纹、永不存储：密码解锁 keystore，不改变签名字节。跳过还要求签名后的 APK/AAB 是完整的 ZIP（`PK\x03\x04` 魔数）：签名器在失败时截断其输出文件，因此仅存在的 0 字节文件不得通过检查——在第二次第 3 步修复之前，sign 会跳过它，此后每次构建都在 verify 处失败（`CCB-E3010`），除了删除 APK 别无恢复办法。被截断的签名 APK 现在会让 sign 重跑并恢复字节相同的产物。

### verify

缓存键 `verify` 与 `verify-aab`。APK 用 `apksigner verify`（加 `aapt2 dump badging`）；AAB 用 `jarsigner -verify` 加结构检查。“指纹”就是签名产物自己的哈希：只有哈希与记录的匹配时步骤才跳过。

```fp
adhoc: signed artifact hash
```

跳过还要求产物存在（缺失是 `CCB-E3010`）。哈希不同时验证本身总会运行，因此损坏的签名产物会被验证——并被拒绝——而不是交付。

## 配置覆盖

*ccb-cache-fingerprints-config*

`ccb_config` 与 `ccb_module` 的每个字段（`src/ccb_config.h`），以及覆盖它的内容。`tool` 指全局工具指纹；`indirect` 指该值选择已解析产物，其*内容*会被哈希；`none` 指刻意不做指纹，并说明原因；`output-check` 指跳过的输出存在性检查会抓住变化，不是某指纹键。（`*_count` 长度字段不是配置键，不列出。）

| 字段 | TOML 键 | 覆盖 |
| --- | --- | --- |
| config_path | —（元数据） | none：调用参数，不是构建输入 |
| project_root | —（元数据） | none：调用参数，不是构建输入 |
| ccb_version | ccb_version | none：配置格式版本，加载时校验 |
| name | [project] name | output-check：clang 原生 .so 路径嵌了处理过的名字，因此重命名会让跳过的输出检查失败并重建；独立库 AAR 文件名同样如此 |
| package | [project] package | link |
| version | [project] version | link；output-check：独立库 AAR 文件名嵌了它，因此版本变化会让跳过的输出存在性检查失败并重建 |
| version_code | [project] version_code | link |
| min_sdk | [project] min_sdk | link、dex、native |
| target_sdk | [project] target_sdk | link |
| compile_sdk | [project] compile_sdk | tool、link |
| manifest | [paths] manifest | link、merge-manifest、module |
| res | [paths] res | compile-res |
| assets | [paths] assets | package |
| kotlin_dir | [paths] kotlin | compile-code |
| java_dir | [paths] java | compile-code |
| java_extra_dirs | [paths] java_extra | compile-code |
| sdk_home | [sdk] home | indirect：已解析的工具路径与版本构成单一工具链身份（ccb_sdk_toolchain_identity）与每步键；相同 SDK 换到新路径会改变记录的工具路径，因此缓存失效 |
| build_tools | [sdk] build_tools | tool、compile-res、link、dex、module |
| ndk_version | [sdk] ndk_version | native |
| kotlin_home | [sdk] kotlin_home | indirect：已解析的 kotlinc 版本在工具指纹与 compile-code 的 kotlinc 键中；路径本身不记录 |
| r8_jar | [sdk] r8_jar | dex |
| aapt2_override | [sdk] aapt2 | tool、compile-res、link、module |
| zipalign_override | [sdk] zipalign | tool、align |
| adb_override | [sdk] adb | none：只用于设备操作，永远不是构建输入 |
| debug_store | [signing.debug] store | sign |
| debug_alias | [signing.debug] alias | sign |
| has_release_signing | [signing.release]（存在性） | none：门控；release 签名配置在编译前校验，它选择 sign 输入而不是作为输入 |
| release_store | [signing.release] store | sign |
| release_alias | [signing.release] alias | sign |
| release_store_pw_env | [signing.release] store_password_env | none：密码值永不做指纹、永不存储；密码解锁 keystore，不改变签名字节 |
| release_key_pw_env | [signing.release] key_password_env | none：密码值永不做指纹、永不存储；密码解锁 keystore，不改变签名字节 |
| variant | [build] variant | sign、dex、native |
| minify | [build] minify | dex |
| shrink_resources | [build] shrink_resources | none：已解析；true 是加载错误（不支持，第 7 步结论），false 接受并忽略 |
| jvm_target | [build] jvm_target | compile-code、module |
| proguard_rules | [build] proguard_rules | dex |
| build_dir | [build] build_dir | none：输出位置，不是输入 |
| kotlinc_daemon | [build] kotlinc_daemon | none：执行模式（daemon 与直接 kotlinc）；按设计同版本、同参数、同输出，带直接回退 |
| kotlinc_daemon_idle_seconds | [build] kotlinc_daemon_idle_seconds | none：daemon 生命周期，不是构建输入 |
| kotlin_plugins | [build] kotlin_plugins | indirect：在 ccb_resolved 中解析为插件 jar，由 compile-code 与 module 哈希 |
| kotlin_plugin_options | [build] kotlin_plugin_options | compile-code、module |
| jars | [deps] jars | compile-code、dex、module：已解析的 Maven jar 在 ccb_resolved 中加入已声明列表 |
| aars | [deps] aars | deps：已解析的 Maven 与路径库 AAR 在 ccb_resolved 中加入已声明列表 |
| maven | [deps] maven | indirect：已解析产物由 compile-code、dex、deps 以 jar/AAR 哈希 |
| maven_central | [deps] maven_central | indirect：解析输入；已解析产物内容会被哈希 |
| maven_repos | [deps] maven_repos | indirect：解析输入；已解析产物内容会被哈希（凭据永不做指纹） |
| maven_profiles | [deps] maven_profiles | indirect：解析输入；已解析产物内容会被哈希 |
| maven_exclude | [deps] maven_exclude | indirect：解析输入；已解析产物内容会被哈希 |
| maven_pgp_keys | [deps] maven_pgp_keys | indirect：解析输入；已解析产物内容会被哈希 |
| has_ndk | [ndk]（存在性） | none：门控；选择原生任务，不是步骤输入 |
| ndk_abis | [ndk] abis | native |
| ndk_sources | [ndk] sources | native |
| ndk_cflags | [ndk] cflags | native |
| has_cmake | [cmake]（存在性） | none：门控；选择 cmake 而不是 clang 做原生任务 |
| cmake_lists | [cmake] lists | native |
| cmake_args | [cmake] args | native |
| modules | [modules.<name>] | indirect：每个模块的输入在 module-<name> 下做指纹；该列表选择运行哪些模块任务 |
| is_library | [library]（存在性） | none：门控；库项目只运行阶段 0–2 |
| libraries | [deps.library.<name>] | indirect：每个库的输入在 library-<name> 下做指纹；该列表选择运行哪些库任务 |
| name | [modules.<name>] / [deps.library.<name>] | module |
| dir | （模块根目录） | indirect：所有模块输入按 dir 下路径的内容哈希 |
| depends | [modules.<name>] depends | module |
| manifest | <module>/src/main/AndroidManifest.xml | module |
| res | <module>/src/main/res | module |
| assets | <module>/src/main/assets | module |
| kotlin_dir | <module>/src/main/kotlin | module |
| java_dir | <module>/src/main/java | module |
| package | （来自模块 manifest） | indirect：manifest 文件内容由 module 哈希 |
| is_file | （路径库是已构建的 .aar） | indirect：它选择的 AAR 文件由 deps/module 哈希；该标志选择 AAR 的获取方式 |
| version | （库版本） | output-check：独立库 AAR 文件名嵌了它，因此版本变化会让跳过的输出存在性检查失败并重建 |

最后十一行是 `ccb_module` 字段；其余是 `ccb_config` 字段。`ccb_config` 字段与 `ccb_module` 字段同名时（`name`、`manifest`、`res`、`assets`、`kotlin_dir`、`java_dir`、`package`、`version`），两行都在，且两者都必须成立。

## 本表不覆盖的内容

- **并发访问。**第 8 步落地了单写者缓存发布：完成的任务把它的步骤指纹记录在任务自有的 `ccb_cache_delta` 中，驱动在任务成功后把它合并进共享缓存（失败任务的 delta 被丢弃，永不发布），缓存文件每构建最多发布一次，原子发布，只由驱动线程发布。阶段 6 把 delta 扩展为任务指纹记录的文件哈希（`ccb_cache_delta.files`）：模块任务在自己的运行内做指纹，因此它的文件哈希映射写进自己的 delta，而不是共享缓存——驱动在汇合处合并它们。其余步骤仍把它们的步骤指纹直接写进共享缓存（模块路径是首个 delta 采用者）；它们按重叠不变量单独运行，因此永不与模块任务竞态。
- **`tool-probes.json`。**`build/intermediates/tool-probes.json`（工具版本探测，按路径 + mtime + 大小键入）仍非原子写——第 2 步的后续工作（D-5 收敛）。它只喂工具指纹，损坏的探测文件会重新探测而不是被信任；本步骤中没有测试显示它损坏过构建。
- **原则上的指纹冲突。**指纹是按构建器顺序对 `key=value\n` 行做的 SHA-256；键顺序是指纹的一部分（构建器总以固定顺序添加键，因此这是稳定的，不是抖动源）。实践中值是十六进制哈希、配置值或版本字符串。
- **配置表归属。**`tests/test_cache_meta.c` 校验配置覆盖表的完整性（每个结构字段都有行）与词汇（每个覆盖词都是已知任务或关键字），并双向校验每个任务的指纹内容与代码是否一致。它不校验某行的任务列表对该字段是否*正确*——归属是人类审计的断言，行中错误的任务名能通过。指纹内容本身（起作用的部分）是机器校验的；行归属不是。
- **工具指纹之外的环境。**`PATH`、`JAVA_HOME`、`KOTLIN_HOME`、`ANDROID_HOME`、`ANDROID_SDK_ROOT` 选择工具链；只记录已解析的版本/路径。同版本工具链互换是刻意的无操作（第 2 步决定，记录在 [build.md](build.md) 中）。
