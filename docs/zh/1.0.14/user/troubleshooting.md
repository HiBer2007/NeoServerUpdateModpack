---
title: 故障排查
description: 按症状定位 NSUM 安装、同步、启动问题：日志关键字、原因与修复步骤。
lang: zh
status: complete
updated: 2026-11-28
---

# 故障排查

先确定问题发生在哪一层：**HMCL/bridge** → **Runtime 同步** → **游戏启动**。每层都有独立日志。

## 日志位置

| 日志 | 位置 |
|---|---|
| Runtime 构建日志 | Runtime 运行目录 `builder.log` |
| bridge 同步日志 | `<HMCL>/.hmcl/nsum/logs/` |
| HMCL 日志 | HMCL 自身日志目录 |
| 游戏崩溃 | 实例 `crash-reports/` |

## 分诊树

```mermaid
flowchart TD
    A[问题现象] --> B{NSUM 页面/导入正常?}
    B -- 否 --> C[bridge 未加载/版本不兼容]
    B -- 是 --> D{同步成功?}
    D -- 否 --> E[看 .hmcl/nsum/logs 最后日志]
    D -- 是 --> F{游戏启动?}
    F -- 否 --> G[看 HMCL/游戏日志与 crash-reports]
    E --> E1[网络/下载/指针/Git/路径]
```

## 症状一：安装 Runtime 卡在 0 B/s 或下载失败

**日志关键字**：`download`、`timeout`、`HTTP 502`、`curl`。

原因：代理/网络对大文件并发不友好；GitHub 限速。

处理：

1. 重试（并行下载失败会自动回退单流）；
2. 手动下载 Runtime zip，放入 `.hmcl/nsum/downloads/`，在 NSUM 页面点「从 downloads 安装」；
3. 检查代理/防火墙；确认 metadata 站点可访问。

## 症状二：同步失败（下载/指针）

**日志关键字**：`PointerDownloader`、`resolve_url`、`SHA-256`、`No resolver`。

| 关键字 | 原因 | 处理 |
|---|---|---|
| `No resolver found` | 指针解析器未加载/类型未知 | 检查 `pointers/` 插件是否存在；确认 resolver 名称 |
| `SHA-256 hash mismatch` | 下载内容损坏/被篡改 | 删除缓存文件重试 |
| `Download failed` | 网络/URL 失效 | 检查 URL 与网络 |


### Linux：TLS 初始化失败（1.0.9 已修复）

若日志出现：

```text
qt.network.ssl: The backend "cert-only" does not support QSslSocket
TLS initialization failed
```

说明 Runtime 包缺少 OpenSSL 运行库或 Qt TLS 插件。1.0.9 起 Linux 包已包含 `plugins/tls/libqopensslbackend.so`、`libssl.so.3`、`libcrypto.so.3` 与 `lib/ossl-modules/`；请确认通过包内 `./nsum` 启动（它会设置 `QT_PLUGIN_PATH` / `LD_LIBRARY_PATH` / `OPENSSL_MODULES`），不要把二进制单独复制到其他目录。

## 症状三：分支切换失败

**日志关键字**：`pathspec ... did not match`、`checkout failed`。

原因：Git 分支名与整合包分支名混淆；远程分支不存在。

处理：在分支选择对话框重新选择 Git 分支；确认仓库有该分支。

## 症状四：游戏启动崩溃

1. 确认同步任务成功（否则先修同步）；
2. 检查 Java 版本（HMCL 实例设置）；
3. 检查游戏版本/加载器（NeoForge/Fabric）是否与服务器一致；
4. 查看 `crash-reports` 与 HMCL 日志；
5. 删除冲突模组（服务器要求之外的客户端模组）。

## 症状：仓库地址慢、卡住或超时

**日志关键字**：`Repository probe`、`Address failed`、`Process timed out`、`trying the next address`。

原因：SSH 未配置密钥、HTTPS 被代理/防火墙阻断、DNS 或 GitHub 线路慢。

处理：

1. 默认 `auto` 会列出每个地址的探测延迟；先看 `builder.log` 中哪条地址最慢/不可达；
2. 主程序仓库页把「地址优先级」改为「优先 SSH/HTTPS/HTTP」；CLI 用 `--repo-preference ssh|https|http`；
3. 需要固定某个地址时用 `--repo-preference manual` 并直接传该 URL；
4. 缩短等待：`--repo-timeout 30`（运行时）或 `repo.properties` 的 `probeTimeoutSeconds` / `cloneTimeoutSeconds` / `syncTimeoutSeconds`（bridge）；
5. SSH 地址失败时先在主程序点「SSH 密钥...」或执行 `exec git-ssh-key --test` 验证密钥；
6. 已有仓库不会重复克隆：bridge 用 `git remote set-url` 复用原目录，Runtime 使用缓存目录。

## 症状五：中文/Unicode 路径异常

**日志关键字**：`No mapping for the Unicode character`、`TLS initialization failed`（Linux 旧版）、退出码 `-1073740791`（0xC0000409）、`0 files synced` 但 `Build completed successfully`。

### 1.0.10 之前

`SyncPolicyExecutor`、`BuildEngine`、`InstallConfig`、`PluginLoader` 等仍把 UTF-8 路径按 ANSI 构造，且 `stepSyncTarget` 失败只记 warning，导致：

```text
Target sync complete: copied=0 merged=0 skipped=0
[*] 0 files synced, 0 failed.
[+] Build completed successfully.
[!] Sync to target failed: No mapping for the Unicode character exists in the target multi-byte code page.
```

### 1.0.10 起

- Runtime 安装目录、工作区、目标实例、插件/配置/指针/导出路径全部 UTF-8；
- `stepSyncTarget` 失败直接返回非 0：
  ```text
  Build failed: 同步目标目录失败
  ```
- 中文路径**无需移动**到纯英文目录。

处理：

1. 确认版本：
   ```powershell
   .\NeoServerUpdateModpack.exe info version
   ```
   完整版本应 ≥ `1.0.10.0.1.16`；
2. 删除旧 runtime，整目录替换为 1.0.10（不要只替换 exe）；
3. 重新执行同步，确认日志出现 `Target sync complete` 且 `N files synced, 0 failed`；
4. 若仍报错，收集 `builder.log`、`info version`、目标路径与完整错误文本反馈。

## 症状六：已从仓库删除的 mod 又回来了 / 旧文件被重新构建

**现象**：某个 jar 已在所有分支删除并推送，重新同步后仍出现在实例 `mods/`，或被 MCLHR/其他工具再次链接；日志可能是：

```text
Target sync complete: ... restored=N
[mclhr] jars linked=...
```

**原因**（1.0.11 前）：

1. 缓存仓库工作树里的**未跟踪/已忽略文件**没有被清理，`git reset --hard` 只重置已跟踪文件；
2. `runtime/stores/mods/` 是内容仓缓存，旧 jar 不会被删除；`.mclhr/mods.json` 又指向整个 store；
3. 目标 mods 中的旧 store 硬链接没有对应 hash 记录时，会被当成“自定义 mod”harvest 到 `.NSUM/custom/mod` 再 restore，形成循环。

**1.0.11 起**：

- 缓存仓库 reset 后执行 `git clean -fdx`；fetch/reset/checkout/clean 失败直接中止，不再用旧缓存构建；
- `applyMclhrStore` 按当前实例 mods 剪除 store 中多余 jar，日志：
  ```text
  [mclhr] jars linked=277 ... pruned-stale=12
  ```
- 目标 mods 中与 store 仍是同一硬链接的遗留文件按旧缓存删除：
  ```text
  removed stale store mod <name> (no longer in repo)
  ```
- 同步结束清理既不在源、也不在目标的旧 `.NSUM/hashes.json` 条目。

处理：

1. 升级 Runtime 到 ≥ `1.0.14.0.1.20`；
2. 正常执行一次同步即可自动清理；若该文件不是硬链接（被旧工具复制过），首次可手动删除目标 `mods/<name>.jar` 与 store 中同名内容；
3. 不要再通过清空 `.NSUM/hashes.json` 来“修复”，那会让旧文件被误判为自定义 mod。

## 症状七：磁盘占用持续增长 / 旧 jar 留在缓存

**目录**：

```text
%LOCALAPPDATA%\NeoServerUpdateModpack\staging\<branch>\
%LOCALAPPDATA%\NeoServerUpdateModpack\cache\repos\<slug>\.minecraft\versions\
```

**原因**（1.0.13 前）：

- staging 只在下次构建前清理，构建结束后不删除；多个 branch 各留一份；
- 缓存仓库只 `git reset --hard`，未跟踪的 `.minecraft/` 不会被清掉；
- 清理失败只记 warning，旧内容仍可能被构建。

**1.0.13 起**：

- 构建前强制清空 staging，失败即中止；
- HMCL 同步构建结束删除 staging；CLI 构建/导出用作用域守卫清理；
- 缓存仓库构建前后各执行 `git clean -fdx`；
- 日志：
  ```text
  BuildEngine: cleaned output dir ...\staging\<branch>
  BuildEngine: removed staging dir ...\staging\<branch>
  ```
- 正常构建不应再留下 `staging/<branch>`。

**一次性清理旧残留**：

```powershell
Remove-Item "$env:LOCALAPPDATA\NeoServerUpdateModpack\staging" -Recurse -Force
Remove-Item "$env:LOCALAPPDATA\NeoServerUpdateModpack\cache\repos\*\.minecraft" -Recurse -Force
```

`cache/repos` 本身请保留；只有其下的 `.minecraft` 构建残留需要清理。

## 症状八：HMCL 中没有 NSUM 页面

- 确认 `mods/nsum-bridge-*.jar` 存在且未被禁用；
- 确认 HMCL 版本满足 bridge 要求；
- 查看 HMCL 日志中 bridge 加载错误（缺少 FLF API 依赖）。

## 症状九：内置 Git 不可用

```powershell
.\NeoServerUpdateModpack.exe info git
.\NeoServerUpdateModpack.exe exec git-update
```

若仍失败，检查 `install.conf` 的 `git_path`，或安装系统 Git 作为兜底。

## 症状十：MCLHR 投影失败

**日志关键字**：`mclhr`、`mc mods sync`。

- 确认 `<runtime>/tools/mclhr/mclhr.jar` 存在；
- 查看 bridge 日志中的命令与退出码；
- 不影响游戏启动时可能只是跳过（视配置）。

## FLFHMCL 兼容

> **FLFHMCL 文档**：版本兼容、启动失败与日志排查见 [FLFHMCL FAQ](https://github.com/HiBer2007/FLFHMCL/blob/docs/bilingual/docs/zh/users/flfhmcl/faq.mdx) 与 [诊断指南](https://github.com/HiBer2007/FLFHMCL/blob/docs/bilingual/docs/zh/users/flfhmcl/diagnostics.mdx)。

## 反馈模板

```text
Runtime: <info version 输出>
HMCL: <版本>
bridge: <jar 版本>
系统: <Windows 版本 / Java 版本>
现象:
复现步骤:
日志: <.hmcl/nsum/logs 最后一份 / builder.log>
```
