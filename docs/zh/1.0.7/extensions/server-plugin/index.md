---
title: 服务端插件
description: NSUM 的 MCDR 插件：服务端核心安装、配置改写、仓库同步与启动。
lang: zh
status: complete
updated: 2026-11-29
---

# 服务端插件

NSUM 服务端由 MCDR 插件驱动（独立仓库），负责在服务器上安装核心、同步仓库内容并启动服务器。

- 仓库：[HiBer2007/nsum-bridge-mcdr](https://github.com/HiBer2007/nsum-bridge-mcdr)
- 当前版本：**0.5.1**
- 需要 NSUM Runtime **>= 1.0.7**（旧 Runtime 仍可同步，但没有自动选优/超时回退）

## 能力

| 能力 | 说明 |
|---|---|
| `.nsumpack` 导入 | 支持 pack_format 2/3、`repository.urls[]`、`embedded[]` 与旧 `overrides/`（0.5.0） |
| 核心安装 | vanilla / plugin / modded / hybrid / proxy / geyser 分类 |
| 配置改写 | 按核心修改 MCDR `config.yml` 的 handler 与 `start_command` |
| 仓库同步 | 调用 Runtime 同步 `server` 分支 |
| 多地址选择 | `repo_preference` 透传 Runtime，自动最快 / 超时回退 / 手动指定 |
| 服务端命令 | `!!nsum status`、`!!nsum sync`、`!!nsum install <包>` |
| 插件合并 | `plugin/<name>/` 合并进 `plugins/<name>/` |
| 内置 Git | 通过 `gitpath` 解析内置 Git 并前置 PATH |

## 插件配置

```json
{
  "repo": "git@github.com:you/your-server-repo.git",
  "repo_preference": "auto",
  "repo_timeout_seconds": 0
}
```

- `repo_preference`：`auto`（默认，最快）/ `ssh` / `https` / `http` / `manual`（只用 `repo`）；
- `repo_timeout_seconds`：每个地址的探测/克隆超时秒数，`0` 使用 Runtime 默认（探测 8s、克隆 120s）。

配置文件位于 MCDR 插件配置目录（`config/nsum_bridge/config.json`）；命令行同步也可用 `--repo-preference` / `--repo-timeout`。

### `.nsumpack` 导入

```json
{
  "nsumpack": "/opt/nsum/server.nsumpack",
  "nsumpack_install": "if_missing"
}
```

`if_missing` 仅在缺少 `.NSUM/instance.json` 时导入；`always` 每次启动重新导入；`never` 忽略。也可以执行 `!!nsum install <包>` 或 CLI `--nsumpack <包>`。导入会写入 `instance.json`（含 `repoUrls`、`branchType`、`core`、`gameVersion`、加载器版本），按 `embedded[]` 安装文件并写入 `.nsum/cache/files/<sha256>`，旧包回退解压全部 `overrides/`。

## 核心分类

| 分类 | 示例 |
|---|---|
| vanilla | vanilla |
| plugin | paper / purpur / folia |
| modded | forge / neoforge / fabric / quilt |
| hybrid | mohist / arclight / cardbord |
| proxy | velocity / bungeecord / waterfall |
| geyser | geyser |

> 仅 `branchType=server` 的分支允许安装插件服核心。\n\n> **0.5.1 兼容修正**：旧包若 `core` 为 `vanilla` 但 `modloader` 是 `neoforge`/`forge`/`fabric`/`quilt`，bridge 会按加载器修正核心并写回 `instance.json`；MCDR `start_command` 仍是模板 `echo Hello world from MCDReforged` 时自动改写为实际启动命令（Forge/NeoForge 优先 `bash run.sh nogui`）。

## 流程

```mermaid
flowchart LR
    A[读取实例/分支配置] --> B[解析核心]
    B --> C[安装/更新核心]
    C --> D[同步 server 分支]
    D --> E[改写 config.yml]
    E --> F[启动服务器]
```

## 页面

- [安装](./install.md)：核心选择与安装；
- [同步](./sync.md)：服务端同步流程；
- [配置](./config.md)：config.yml 改写与插件目录。

## 相关

- [bridge](../client-bridge/index.md)
- [同步与启动](../../user/sync-and-launch.md)
