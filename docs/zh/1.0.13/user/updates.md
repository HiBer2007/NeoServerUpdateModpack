---
title: 更新
description: NSUM Runtime、bridge 与 HMCL 侧组件的版本检查、更新与回滚。
lang: zh
status: complete
updated: 2026-11-27
---

# 更新

NSUM 的版本由 metadata 站点（`https://metadata.hibernet.top`）发布，bridge 与 Runtime 各自检查。

## 组件版本

| 组件 | 版本来源 | 更新方式 |
|---|---|---|
| NSUM Runtime | metadata `NSUM.json` 的 `Latest` | HMCL NSUM 页面「安装 / 更新 Runtime」 |
| nsum-bridge | metadata `nsum-bridge.json` 的 `Latest` | 替换 `mods/` 下的 jar |
| 内置 Git | GitHub MinGit 最新版 | `exec git-update` 或 Runtime 启动时后台更新 |

## Runtime 更新

1. 打开 HMCL → NSUM 页面；
2. 若有新版本，页面提示「Runtime 有新版本」；
3. 确认后 bridge 下载 zip（支持 Range 分片多线程，失败自动回退单流）、校验 SHA-256、解压到 `.hmcl/nsum/runtime/`；
4. 更新完成后页面显示新版本。

### 手动更新

```powershell
# 查看当前版本
.\NeoServerUpdateModpack.exe info version

# 更新内置 Git
.\NeoServerUpdateModpack.exe exec git-update
```

若自动更新失败，可手动下载 `NSUM_Runtime_CLI_<版本>.zip`，解压内容放到 `.hmcl/nsum/downloads/`，再在 NSUM 页面点「从 downloads 安装」。

## 1.0.10 升级注意

- 1.0.10 修复了 Runtime 中文安装目录/工作区/目标实例的 UTF-8 路径；从旧版升级时请**整目录替换** `.hmcl/nsum/runtime/`，不要只替换 exe（旧目录可能是 Debug Qt DLL）；
- 不需要把 `H:\\客户端\\...` 移到英文目录；替换后执行一次同步，确认 `Target sync complete` 与 `N files synced, 0 failed`；
- 若同步目标不可创建，1.0.10 会返回 exit 1 并报 `同步目标目录失败`。

## 1.0.13 升级注意

- 旧版会在 `%LOCALAPPDATA%\NeoServerUpdateModpack\staging\<branch>` 与 `cache/repos/<slug>/.minecraft/versions` 留下构建残留；1.0.13 起构建前后自动清理。
- 首次升级可手动删除一次 `staging/` 和 `cache/repos/*/.minecraft/`，不要删 `cache/repos` 本身。
- 缓存仓库 fetch/checkout 失败会自动重建；只有所有仓库地址都不可达时才退出。
- 完整版本应为 `1.0.13.0.1.19`。

## bridge 更新

1. 从 metadata 站点或 GitHub Release 下载 `nsum-bridge-<版本>.jar`；
2. 关闭 HMCL；
3. 删除 `mods/` 下旧版 `nsum-bridge-*.jar`，放入新 jar；
4. 启动 HMCL，NSUM 页面显示 bridge 版本。

> bridge 版本与 FLF API/HMCL 版本有兼容要求，详见 bridge Release 说明。

## 回滚

| 场景 | 做法 |
|---|---|
| Runtime 新版本有问题 | 保留旧版 zip，删除 `.hmcl/nsum/runtime/` 后重装旧版 |
| bridge 新版本不兼容 | 换回旧 jar |
| 仓库内容被误同步 | 在实例目录使用 Git/备份恢复，或重新同步指定分支 |

## FLFHMCL 更新

> **FLFHMCL 文档**：Agent/HMCL/FLF API 的版本对应与更新步骤见 [FLFHMCL 设置与更新](https://github.com/HiBer2007/FLFHMCL/blob/docs/bilingual/docs/zh/users/flfhmcl/settings-updates.mdx)。

## 版本号说明

NSUM 使用双版本号：

- 外部版本 `x.y.z`：发布版本（如 `1.0.5`）；
- 内部版本 `a.b.c`：迭代版本（如 `0.1.11`）；
- 完整版本：`1.0.5.0.1.11`。

查看：

```powershell
.\NeoServerUpdateModpack.exe info version
```
