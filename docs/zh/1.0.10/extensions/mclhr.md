---
title: MCLHR 集成
description: MCLHR 只做内容寻址与原地硬链接；NSUM 已导出 mods/，绝不能再跑 MCLHR link 投影。
lang: zh
status: complete
updated: 2026-11-30
---

# MCLHR 集成

MCLHR（`mclhr.jar`）负责「库坐标 → 多 store → 启动计划」，并提供 `mc mods sync --mode link` 把外部 mod 目录投影进 `mods/`。

## 核心约束

**MCLHR 的 mod link 与 NSUM 的 `mods/` 导出只能选一个。**

NeoForge 会**无条件加载 `mods/` 下每个 `.jar`**。NSUM 的 Runtime 已经导出了一份完整的 `mods/`；如果再执行 MCLHR link，同一内容会出现 `_<sha16>`、`_<sha16>_<sha16>` 等副本，NeoForge 会把它们当成多个模组，报模块/包冲突并拒绝启动。

因此 NSUM 的选择是：

- **导出 `mods/` 是唯一来源**；
- **不调用 MCLHR 的 mod link**；
- `.mclhr/mods.json` 只作为目录记录（store 路径、优先级），不驱动第二次投影；
- MCLHR 的库解析/启动计划能力仍可独立使用。

## 流程

```mermaid
sequenceDiagram
    participant R as Runtime
    participant S as stores/mods
    participant I as 实例 mods/
    R->>R: 构建产物 mods/**/*.jar
    R->>S: 收入 stores/mods/<stem>_<sha16>.jar
    R->>I: CreateHardLinkW 回指原路径（不新增文件名）
    R->>R: 写 .mclhr/mods.json（仅目录记录）
    Note over R,I: 不执行 mclhr mc mods sync --mode link
```

## 启动前清理

bridge 在每次同步后、启动前扫描实例 `mods/`：

| 情况 | 处理 |
|---|---|
| 非 ZIP、截断、误命名为 `.jar` | 移到 `mods-invalid/` |
| 同内容多个文件名（历史 link 残留） | 移到 `mods-duplicates/`，保留无哈希后缀的原始名 |

这两类问题分别对应 NeoForge 的 `zip END header not found` 和 `ResolutionException: contains package`。

## 目录

| 路径 | 内容 |
|---|---|
| `<runtime>/tools/mclhr/mclhr.jar` | MCLHR 可执行 jar（库解析/启动计划） |
| `<runtime>/stores/mods/` | 内容寻址的 mod 内容仓 |
| `<实例>/.mclhr/mods.json` | 目录记录（不是第二次投影指令） |
| `<实例>/mods/` | 唯一 mod 加载目录 |
| `<实例>/mods-invalid/` | 无效 jar 隔离区 |
| `<实例>/mods-duplicates/` | 重复内容隔离区 |

## 注意

- 硬链接不可跨卷（跨卷自动复制）；
- 不要手工在 `mods/` 里再放一份同名/同内容 jar；
- 如果需要 MCLHR 的 `--mod-dir` 多目录聚合，必须关闭 NSUM 的 `mods/` 导出；当前 bridge 不提供该组合；
- 删除 store 文件会让链接失效；重新同步会重建。

## 相关

- [同步与启动](../user/sync-and-launch.md)
- [服务端插件](server-plugin/index.md)
