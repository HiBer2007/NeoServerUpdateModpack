---
title: ADR 0003 · MCLHR mod store 与单一 mods 导出
description: MCLHR 只做内容寻址与原地硬链接；NSUM 已经导出 mods/，因此绝不能再跑 MCLHR link 投影，否则 NeoForge 会重复加载。
lang: zh
status: complete
updated: 2026-11-30
---

# ADR 0003 · MCLHR mod store 与单一 mods 导出

## 状态

已接受（2026-11-17，2026-11-30 修订）

## 背景

NSUM 的构建产物是一棵完整工作目录，模组以 jar 落在 `mods/`。MCLHR 的定位是「库坐标 → 多 store → 启动计划」，它同时提供 `mc mods sync --mode link` 把外部目录投影进 `mods/`。

NeoForge **无条件加载 `mods/` 下每个 `.jar`**。如果 NSUM 已经导出 `mods/`，再让 MCLHR link 一次，同一内容会出现多个文件名（例如 `<name>_<sha16>.jar`、`<name>_<sha16>_<sha16>.jar`），NeoForge 会把它们当成多个模组，模块系统直接报：

```text
ResolutionException: Module ... contains package ...,
module ... exports package ... to ...
```

## 决策

**二者只能用一个。NSUM 选择「导出 mods 文件夹」，因此不使用 MCLHR 的 mod link 投影。**

1. **Runtime 的 `applyMclhrStore()` 只做内容寻址**：把 `mods/**/*.jar` 收进 `<runtime>/stores/mods/<stem>_<sha16>.jar`，再用 `CreateHardLinkW` **链接回原路径**；不生成第二个文件名、不新增第二个 `mods` 视图。跨卷时回退复制。
2. **Bridge 不再调用 MCLHR CLI**：`NSumMclhr` 已删除；启动同步后不会再执行 `mc mods sync --instance ... --mode link --prune`。
3. **`.mclhr/mods.json` 只作为目录记录**：声明 store 来源与优先级，不驱动第二次投影；MCLHR 的库解析/启动计划仍可独立使用。
4. **外部 MCLHR mod 目录聚合与 NSUM 导出互斥**：如果用户需要 MCLHR 的 `--mod-dir` 聚合，就必须关闭 NSUM 的 `mods/` 导出；当前 bridge 不提供这种组合，默认只保留 NSUM 导出。
5. **启动前清理**：
   - 非 ZIP / 截断 / 误命名为 `.jar` 的文件 → `<实例>/mods-invalid/`；
   - 同内容多文件名（历史 MCLHR link 残留）→ `<实例>/mods-duplicates/`，优先保留无哈希后缀的原始名。

## 备选方案

| 方案 | 优点 | 缺点 |
|---|---|---|
| NSUM 导出 + MCLHR link 同时开启 | 看似兼容两套功能 | NeoForge 重复加载，模块冲突，已实测启动失败 |
| 只保留 MCLHR link，不导出 mods | 多目录聚合灵活 | NSUM 构建产物无法直接启动，需要额外投影步骤 |
| 只保留 NSUM 导出（本决策） | 单一来源、可预测、NeoForge 不会重复加载 | 放弃 MCLHR 的 mod 多目录投影；外部目录需自行合并 |

## 后果

- 正面：`mods/` 只有一个来源；store 仍能跨实例复用磁盘内容；不会出现 `_sha16_sha16` 重复文件。
- 负面：MCLHR 的 `mc mods sync --mode link` 在 NSUM 实例中不可用；历史残留需要一次性清理（bridge 已自动隔离）。
- 影响范围：`NeoCLI` 的 `applyMclhrStore`（原地硬链接）、bridge 的 `NSumSyncTask`（启动前校验/去重）、`stores/mods` 内容仓、发布打包（仍必须排除 `stores/`）。

## 相关

- [MCLHR 扩展说明](../../extensions/mclhr.md)
- [NeoCLI 模块](../Modules/NeoCLI/README.md)
- [发布流程](../release.md)
- [ADR 0006 · 清单型 .nsumpack](./0006-nsumpack-v2.md)
