---
title: 同步与启动
description: 从 HMCL 启动 NSUM 实例到进入游戏的完整链路：启动注入、分支选择、Runtime 同步与失败策略。
lang: zh
status: complete
updated: 2026-11-27
---

# 同步与启动

NSUM 实例的启动不是直接拉起游戏，而是先在 HMCL 的任务链里插入一次 **Runtime 同步**，成功后才继续原启动流程。

## 启动时序

```mermaid
sequenceDiagram
    participant U as 玩家
    participant H as HMCL
    participant B as nsum-bridge
    participant R as NSUM Runtime
    U->>H: 点击启动实例
    H->>B: checkGameState 注入
    B->>B: 读取 .NSUM/instance.json
    B->>U: 分支选择对话框（Git 分支/整合包分支）
    B->>R: exec build --format hmcl --export <实例目录>
    R->>R: clone/fetch → checkout → 合并 → 指针下载 → 同步
    R-->>B: 进度/结果
    alt 同步成功
        B-->>H: 继续原启动任务
        H->>U: 启动游戏
    else 同步失败
        B-->>U: 显示错误（默认中止启动）
    end
```

## 启动注入点

bridge 在 HMCL 的启动检查阶段注入同步任务：

- 通过 Mixin 包装 `LauncherHelper.checkGameState`；
- 任务链：`NSumSyncTask`（NSUM 更新检查）→ 原启动流程；
- 同步任务在 HMCL 任务对话框中显示进度，可取消。

## 分支选择

首次启动/首次同步时出现三步选择（内嵌在任务对话框，不是独立窗口）：

1. Git 分支（`git_branch`）；
2. 整合包分支（`branch`）；
3. 确认。

选择结果写入 `<实例>/.NSUM/instance.json`，后续启动沿用；只读/单候选自动跳过。

## Runtime 同步做了什么

1. 克隆或 fetch 仓库（`.hmcl/nsum/repos/`）；
2. checkout Git 分支并同步到上游；
3. 按整合包分支合并父分支文件；
4. 解析指针文件，缺失文件按 SHA-256 下载并校验；
5. 应用同步策略（`sync_policies`）与文件标记（delete/override）；
6. 写入实例目录（HMCL 格式）。

## 失败策略

| 情况 | 默认行为 |
|---|---|
| 网络失败/下载失败 | 同步失败，启动中止，显示错误 |
| 配置了 `launchOnSyncFailure=true` | 允许带旧内容启动（不推荐） |
| 用户取消任务 | 中止同步与启动 |

失败后可从 `.hmcl/nsum/logs/` 查看最后一份日志。

## MCLHR 集成

**MCLHR 的 mod link 与 NSUM 的 `mods/` 导出只能选一个。**

NSUM 的 Runtime 已经把 `mods/` 导出到实例，bridge 不再调用 `mclhr mc mods sync --mode link`；Runtime 只把内容收进 `<runtime>/stores/mods` 并**原地硬链接回原路径**。否则 NeoForge 会重复加载 `_<sha16>` 副本并报模块冲突。

启动前 bridge 会隔离：

- 无效/非 ZIP 的 `.jar` → `mods-invalid/`；
- 同内容多文件名 → `mods-duplicates/`。

## 为什么某些目录没有出现

实例里是否出现 `config/`、`global_packs/`、`resource_packs/` 等目录，取决于两件事：

1. 仓库分支里是否真的提交了这些文件；
2. 该分支的 `sync_policies.folders` 是否允许复制。

以 HBNS-V3 为例，当前工作区策略是：

```json
{
  "config": "skip",
  "defaultconfigs": "skip",
  "global_packs": "mirror",
  "mods": "mirror"
}
```

因此 `config`、`defaultconfigs` 不会被释放；`global_packs` 会完整镜像；`resource_packs` 若存在且未被 skip，则按默认策略复制。

要释放 `config`，需要把工作区策略改成 `incremental_add` / `mirror`，并把配置文件提交到仓库分支。NSUM 不会凭空生成仓库里没有的目录。

## FLFHMCL 说明

启动器注入层（FLFHMCL）的行为见其文档。

> **FLFHMCL 文档**：Agent 启动流程、Early Display 与实例选择见 [FLFHMCL 首次启动](https://github.com/HiBer2007/FLFHMCL/blob/docs/bilingual/docs/zh/users/flfhmcl/first-launch.mdx)。

## 相关

- [快速开始](./quick-start.md)
- [故障排查](./troubleshooting.md)
