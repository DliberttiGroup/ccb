<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/apk.md. -->

# `ccb apk`

[文档索引](index.md)

*ccb-apk*

`ccb apk <file>` 检查一个 APK，报告大小分布、manifest 信息、
签名状态、native 库的 16KB 对齐、dex 健康、重复条目和超大
资源。不需要项目，不需要 SDK：只读文件。

## 退出码

| 情况 | 退出码 |
| ---- | ---- |
| 缺少文件参数，或文件不是 ZIP | 2 |
| 发现缺陷（见下） | 1 |
| 报告干净 | 0 |

缺陷：manifest 缺失或不可读、dex 条目不可读或损坏、dex 缺类、
native 库未对齐、条目名重复。未签名只报告，不算缺陷：签名
是发布步骤的事，未签名的 APK 仍可检查。

## 输出

- 人类可读模式：一行 `apk:` 头，再每节一行。无内容的小节打印
  `none`。
- `--json`：一个 `apk` 对象。`"breakdown"` 各桶为
  `{"bytes": N, "share": X.Y}`；`"manifest"` 含 `present`、
  `package`、`min_sdk`、`target_sdk`、`permissions`；`"signature"`
  含 `signed`、`v1`、`v2`、`v3`、`signer`；`"alignment"` 含
  `page_size` 与 `misaligned`；`"dex"` 含 `files`、`missing`、
  `error`；`"duplicates"` 为字符串数组；`"oversized_assets"` 为
  `[{"name", "bytes"}]`。未知数字为 `-1`（`min_sdk` /
  `target_sdk`）；未知字符串为 `null`（`package`、`signer`、
  dex `error`）。

## 大小分布

各桶按压缩后（磁盘上）的字节数；各桶加 zip 开销正好等于文件
大小。zip 开销是其余部分：本地头、中央目录、EOCD，以及存在
时的 APK Signing Block。

| 桶 | 条目 |
| ---- | ---- |
| dex | `classes*.dex` |
| resources | `res/`、`resources.arsc`、`AndroidManifest.xml` |
| native libs | `lib/` |
| assets | `assets/` |
| other | 其余（`META-INF/` 等） |

## Manifest

Manifest 是二进制 XML（`aapt2` 的产物）；文本 XML 的 manifest
不可读，算作缺失。报告：`package`、`minSdkVersion`、
`targetSdkVersion`，以及 `uses-permission` 的名字（去重，按文件
顺序）。

## 签名

- v1：`META-INF/MANIFEST.MF` 加 `.SF` 加签名文件
  （`.RSA`/`.DSA`/`.EC`）。`signer` 是第一个签名文件证书的
  subject CN；读不到证书时为 `null`。
- v2/v3：中央目录前的 APK Signing Block 中的 id（v2
  `0x7109871a`、v3 `0xf05368c0`、v3.1 `0x1b93ad61`）。

## 对齐

Native 库的数据必须从 16KB 边界开始，才能直接加载（Android
15+ 的 16KB 设备）。压缩过的库无法页对齐，本地头不可读则无
法验证，两者都算未对齐。

## Dex

对所有 `classes*.dex` 条目做 `dexcheck` 缺类检查（诊断
`CCB-E3025`），多 dex 合并：任一 dex 定义的类可满足另一 dex
的引用。损坏的 dex 不报类，只设 dex `error`。

## 重复与超大资源

- 重复：中央目录中出现多次的条目名，记为 `"name (N)"`。
  不同名字下的相同内容不算重复。
- 超大：`assets/` 下超过 1 MiB 的条目，逐个列出，字节数为解压
  后大小。

## 已知限制

- `resources.arsc` 只计大小，不解析：没有逐资源分布，也没有
  未使用资源检测（那是 `ccb check --unused`，Phase G）。
- 签名者只来自 v1 证书。仅有 v2/v3 签名的 APK 报告签名方案，
  不报告签名者。
- 不验证签名：只报告签名文件与签名块是否存在，不校验有效性
  （校验用 `apksigner verify`）。
