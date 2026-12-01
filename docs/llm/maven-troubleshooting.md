<!-- CCB tool docs for LLMs / AI agents. Human docs live in docs/ (English). This file is the Chinese version of docs/maven-troubleshooting.md. -->

# Maven 故障排查

[文档索引](index.md) · [Maven](maven.md)

*ccb-maven-troubleshooting*

代码含义：[诊断](diagnostics.md)。

| 代码 | 修复方法 |
| ---- | --- |
| `CCB-E3021` | 构件尚未进入本地缓存。运行 `ccb setup`，然后重新构建。父 POM 从缓存中被逐出时也一样：setup 会重新预取整条链。 |
| `CCB-E3024` | 父链循环，或祖先超过 10 个。在 POM 中修复该链。 |
| `CCB-E3020` | 下载的文件与仓库已发布的校验和不符。删除缓存条目（或整个 `<缓存>/<group 路径>/<artifact>/<version>/` 目录），重新运行 `ccb setup`；如果问题仍然存在，该仓库或镜像在提供错误的字节。 |
| `CCB-E3019` | 坐标在 Google Maven（或已启用时的 Central）中不存在。检查拼写和版本，以及该构件是否确实在 Central 上（是的话设置 `maven_central`）。另外：没有已发布版本满足的范围、没有快照元数据的快照，或私有仓库缺失的凭据变量（诊断会注明该变量）。另外：版本只存在于以 `<scope>import</scope>` 导入的 BOM 中的无版本依赖——CCB 不应用 BOM 导入；给该依赖一个显式版本或 dependencyManagement 条目。 |
| `CCB-E1005`（坐标） | 声明的坐标格式错误或未固定版本。修复 `ccb.toml` 中的字符串。插件坐标必须是精确版本。 |
| `CCB-E1005`（仓库条目） | `[deps] maven_repos` 条目格式错误：用 `url` 或 `url username env:VAR`（或字面量密码）。URL 中不允许带 userinfo。 |
| `CCB-E1005`（排除项） | 排除项移除了项目直接声明的东西。移除该排除项或该直接坐标。 |
| `CCB-E3023` | 解析出的树与 `ccb.lock` 不符（版本、打包类型、哈希、缺失或过期条目），或锁文件格式错误。运行 `ccb setup` 按当前声明重新生成它。 |
| `CCB-E3026` | Maven PGP 验证失败：没有发布 `.asc`、签名错误、没有可信密钥匹配签发者、密钥文件不可读，或不支持的算法或版本；没有设置 `[deps] maven_pgp_keys` 时不做 PGP 检查。没有缓存的 `.asc` 时运行 `ccb setup` 预取它。 |
