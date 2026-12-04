---
title: 版本说明
description: NSUM 各版本的主要变化与发布链接。
lang: zh
status: complete
updated: 2026-11-29
---

# 版本说明

完整发布记录见 [GitHub Releases](https://github.com/HiBer2007/NeoServerUpdateModpack/releases)。

## 1.0.14（2026-12-04）

- **修复 1.0.13 导出 regression**：NSUM/MCBBS/Modrinth 的 `target.output_path` 改为 staging，不再写进缓存仓库 `cache/repos/<repo>/.minecraft/versions`；`BuildEngine` 析构的 `git clean -xfd` 不会再删掉 build_dir；
- **导出仍正常清理**：`StagingCleanup` 在导出/构建结束后删除 staging；缓存仓库 `.minecraft` 残留仍会被清理；
- **实测**：NSUM 导出 `1,082 B`、MCBBS/Modrinth 导出均 exit 0，`staging/base=False`、`cache/.minecraft=False`；
- 保留 1.0.13 staging 收敛、1.0.12 缓存自愈、1.0.11 store 收敛、1.0.10 Unicode 路径；
- 完整版本 `1.0.14.0.1.20`。

## 1.0.13（2026-12-03）

- **构建暂存不再累积**：`stepMergeBranches` 每次构建前强制删除 `staging/<branch>`；删除/创建失败使构建失败，不再带着旧 staging 继续；
- **构建后自动清理**：HMCL 同步构建由 `BuildEngine` 析构删除 staging；CLI 构建/导出用作用域守卫删除 staging，成功、失败、取消都不会留下 `<branch>/mods` 旧内容；
- **缓存仓库前后清理**：缓存仓库在构建前 `git clean -fdx`，构建后再执行一次，清掉被误写到 `cache/repos/<repo>/.minecraft/versions` 的构建产物；
- **实测**：在 `staging/base/mods/STAGING_STALE.jar` 放入旧 jar 后构建，日志 `cleaned output dir` / `removed staging dir`，输出无该文件且 staging 不存在；`exec build` 仍 `7 files synced, 0 failed`；
- 完整版本 `1.0.14.0.1.20`。

## 1.0.12（2026-12-03）

- **缓存失效自动重建**：缓存是可丢弃的；`ensureRepoCloned` 在 `git fetch` 失败或 `git checkout` 失败时删除缓存目录，并按仓库地址重新 `git clone`，不再直接拒绝构建；
- **重新克隆仍失败才退出**：只有所有仓库地址都失败（网络、认证、磁盘权限）才返回错误；下次运行会再次尝试，不会永久进入“缓存失效拒绝”状态；
- **保留构建期清理**：缓存重建后仍执行 `git clean -fdx`；MCLHR store 收敛与旧硬链接删除保持 1.0.11 行为；
- **实测**：把本地缓存仓库的 `origin` 改成无效地址后执行构建，日志出现 `Cache fetch failed` → `Cache is stale or broken; rebuilding it from scratch` → `Repository cloned` → `Build completed successfully`，退出码 0；远程地址不可达（530/SSH 超时）时才退出 1，并逐地址打印失败原因；
- 完整版本 `1.0.14.0.1.20`。

## 1.0.11（2026-12-03）

- **修复过时缓存被再次构建**：缓存仓库在 fetch + reset 后执行 `git clean -fdx`，清除旧的未跟踪/忽略文件（实测缓存中残留的 `branches/.../mods/*.jar` 与 `.minecraft/` 会被删除）；fetch、reset、checkout 或 clean 失败时缓存仓库直接失败，不再回退到旧工作树；
- **修复旧 MCLHR store 把已删除 mod 带回**：`applyMclhrStore` 只保留当前实例 mods 对应的 store jar，并在输出中打印 `pruned-stale=N`；同步时若目标 mods 中遗留文件与 store 仍是同一硬链接（`fs::equivalent`），按“旧 store 文件”删除，不再 harvest 成 custom 后 restore；
- **hash 清单收敛**：同步结束时删除既不在当前源、也不在目标的陈旧 `.NSUM/hashes.json` 条目；
- **实测**：缓存仓库中手工放入 `STALE_CACHE_TEST.jar` 后构建，日志出现 `clean ... Removing branches/.../STALE_CACHE_TEST.jar`，输出无该文件；将旧 store jar 与目标 mods 建硬链接后同步，日志 `removed stale store mod StaleTest.jar`，目标与 store 均消失；正常 `client-Voxy` 同步 `292 files synced, 0 failed`，`jars linked=277 pruned-stale=12`；
- 完整版本 `1.0.14.0.1.20`。

## 1.0.10（2026-12-02）

- **Unicode 路径全面修复**：Runtime 安装目录、工作区/仓库、目标实例目录、插件目录、配置/指针/导出路径均改为 UTF-8 → `std::filesystem::path`（`fsu8::path`）或 `QString::fromUtf8`；中文路径下不再出现 `No mapping for the Unicode character exists in the target multi-byte code page`；
- **同步目标失败不再静默**：`stepSyncTarget` 失败现在使 `exec build` 返回 1，并输出 `Build failed: 同步目标目录失败`；不会再出现 `0 files synced` + `Build completed successfully`；
- **安装器/插件路径**：`InstallConfig` 的 `install.conf`、`PluginLoader`、`ModpackExporter`、`PointerDownloader` 全部走 UTF-8；`SHGetFolderPathW` 替代 A 版本；
- **实测**：Runtime 放在 `K:\中文路径测试\运行时`、工作区和输出均为中文路径，`client-Voxy` 同步 `286 files synced, 0 failed`，`config/fml.toml` 正确写入 `earlyWindowProvider = "hbns-early-loading-screen"`；目标路径为文件时正确返回 exit 1。

## 1.0.9（2026-11-29）

- **Linux HTTPS 修复**：Linux Runtime 现在打包 `libqopensslbackend.so` 所需的 `libssl.so.3` 与 OpenSSL `ossl-modules`，并设置 `OPENSSL_MODULES`；不再退化为 `cert-only`，指针 mod 可正常通过 HTTPS 下载；
- **同步失败不再静默**：任一指针对文件下载/落盘失败时 `exec build` 返回非 0，`N/S files synced, N failed` 不再报 0；bridge 会中止同步并阻止服务端带着缺失 mod 启动；
- **配套 nsum-bridge-mcdr 0.5.3**：NeoForge libraries 优先 BMCLAPI（并保留 ForgeCDN/官方回退），安装器内嵌 URL 自动改写，`_run` 增加超时；MCDR 配置改用 `modify_mcdr_config` 直接写入；

## 1.0.8（2026-11-29）

- **修复服务端核心被导出为 vanilla**：`workspace.json` 分支 `core: vanilla` 但加载器为 `neoforge`/`forge`/`fabric`/`quilt` 时，加载/导出按加载器归一化；Editor CLI 新建/修改服务端分支未给 `--core` 时从 parent/workspace 推断；`.nsumpack` 的 `core` 现在正确写为 `neoforge` 等；
- **配套 nsum-bridge-mcdr 0.5.2**：旧包 `core: vanilla` + NeoForge 加载器会自动修正核心并写回 `.NSUM/instance.json`，不再安装原版 `server.jar`；同步后若 MCDR `start_command` 仍是模板，会写入实际启动命令（Forge/NeoForge 优先 `bash run.sh nogui`），自定义命令不覆盖；安装器优先使用 `.nsum/cache`，官方下载失败回退镜像/缓存；同步后刷新 `sourceCommit`；
- **Linux 纯 CLI 正式发布**：`NSUM_Runtime_1.0.8_linux-x86_64.tar.gz`，无 GUI/Editor/HCI，内置 Qt 运行库；仅需系统 `git`；
- Windows Runtime/CLI/Installer 与 Linux tar 同步重建，包含上述修复；
- 格式不变：`pack_format 3` / `workspace.json 1.1`；完整版本 `1.0.8.0.1.14`。
## 1.0.7（2026-11-28）

- **仓库地址自动选优**：多地址时逐地址 `git ls-remote` 探测（bridge 并行），优先使用延迟最低的地址（bridge 与运行时 CLI）；
- **超时自动切换**：每个地址独立超时（默认 8s 探测 / 120s 克隆 / 300s 同步），超时或失败自动尝试下一个；
- **手动指定**：`--repo-preference auto|ssh|https|http|manual`（运行时），bridge 支持 `.hmcl/nsum/repo.properties` 的 `preference=auto|ssh|https|http|manual|<URL>`；编辑器主地址下拉与直接输入 URL 仍可手动指定；
- 主程序仓库页新增「地址优先级」下拉（自动最快 / 优先 SSH / 优先 HTTPS / 优先 HTTP），克隆 60s 超时后自动切换；
- 配套 **MCDR 服务端插件 0.5.0**：支持 `.nsumpack` 导入（pack_format 2/3、`repository.urls`、`embedded` 缓存）、`!!nsum` 命令，以及 NeoForge/Velocity 服务端更新；`repo_preference` / `repo_timeout_seconds` 透传 Runtime。

## 1.0.6（2026-11-28）

- **多仓库地址**：`workspace.json` 升级为 `version: 1.1`，新增 `git.remotes[]`（SSH/HTTPS/HTTP，主地址排第一）；`.nsumpack` 升级为 `pack_format` / `schema` **3**，新增 `repository.urls[]`，旧 `url` 继续写入；
- **SSH 密钥管理**：主程序仓库输入框右侧「SSH 密钥...」、编辑器 Git 菜单、两端 `exec git-ssh-key`（list/generate/public-key/test/configure）；自动注入 `GIT_SSH_COMMAND`，修复内置 MinGit 无 SSH 配置导致的 300 秒克隆超时；
- **仓库地址管理**：`exec repo-remotes` 维护三种地址；编辑器「仓库设置」支持 SSH/HTTPS/HTTP 三个输入框与主地址选择；
- **系统 Git 优先**：`install.conf` 的 `use_system_git=true` 现在真正跳过内置 Git；
- 配套 bridge `0.4.5.17`：按 `repository.urls` 顺序探测/回退，已有检出用 `git remote set-url` 复用目录。

## 1.0.5（2026-11-27）

- 编辑器 CLI：`info` / `exec` / `help`，含内置 Git 命令，供 AI/脚本操作仓库；
- `.nsumpack` 改为清单型 `pack_format 2`：默认只含 `nsum.index.json`，附带文件需 `--embed-patterns` 显式声明并登记来源提交；
- 配套 bridge `0.4.4.17`：按 `embedded[]` 安装并以 SHA-256 缓存；
- 文档体系重构（四板块、中英双语、Nextra-ready）。

## 1.0.4（2026-11-26）

- 运行时与 HIC 的依赖下载支持多线程 Range（失败回退单流）；
- bridge 并行下载器。

## 1.0.3

- 修复中文路径导致的崩溃（UTF-8 argv/路径全链路）；
- 内置 Git 定位与自动更新完善。

## 更早版本

见 GitHub Releases 页面与对应 tag。

## 相关

- [更新](../user/updates.md)
- [发布流程](../developer/release.md)
