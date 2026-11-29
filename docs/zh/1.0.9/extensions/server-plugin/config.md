---
title: 服务端配置
description: MCDR config.yml 的 handler 改写与服务器启动参数。
lang: zh
status: complete
updated: 2026-11-27
---

# 服务端配置

## handler 映射

MCDR 的 `config.yml` 需要按服务器核心设置 `handler`：

| 核心类型 | handler |
|---|---|
| paper / spigot / purpur / folia | `bukkit` |
| fabric / quilt | `fabric` |
| forge / neoforge | `forge` |
| velocity | `velocity` |
| bungeecord / waterfall | `bungeecord` |

插件在安装/切换核心时自动改写该字段。
## start_command 自动写入（0.5.1+）

bridge 在同步成功后检查 `start_command`：若仍是 MCDR 模板 `echo Hello world from MCDReforged`（或空），按实际核心写入：

| 核心 | start_command |
|---|---|
| vanilla / paper / spigot / purpur / folia / mohist / arclight | `java -jar server.jar nogui` |
| fabric | `java -jar fabric-server-launch.jar nogui` |
| quilt | `java -jar quilt-server-launch.jar nogui` |
| neoforge / forge（存在 `run.sh`） | `bash run.sh nogui` |
| velocity / bungeecord / waterfall | `java -jar server.jar` |

自定义过的 `start_command` 不会被覆盖；如需桥接重新生成，先清空该字段。`java` 使用插件配置的 `java` 路径（含空格会加引号）。

## 其他配置

| 键 | 说明 |
|---|---|
| `working_directory` | 服务器目录 |
| `start_command` | 启动命令（`java -jar server.jar` 等） |
| `installer_run_timeout_seconds` | NeoForge 安装器单次运行超时（默认 600 秒） |
| `maven_mirrors` | libraries 镜像基址列表（默认 BMCLAPI、ForgeCDN） |
| `handler` | 见上表 |
| `installer_timeout_seconds` | 安装器单地址下载超时（默认 120 秒） |
| `installer_mirrors` | 额外安装器镜像 URL 模板列表（官方失败后尝试） |
| `rcon` | 如需 RCON，开启并设置密码 |

## 启动参数建议

```text
-Xms4G -Xmx4G -XX:+UseG1GC -jar server.jar nogui
```

- 内存按玩家数与模组量调整；
- Windows 路径含空格时用引号；
- 服务端 Java 版本需匹配 Minecraft/核心要求。

## 排错

| 现象 | 检查 |
|---|---|
| MCDR 启动后立刻退出 | `start_command` 与 `working_directory` |
| 插件未加载 | `plugins/` 路径与 plugin.yml |
| 核心类型识别错误 | `handler` 是否匹配 |

## 相关

- [服务端插件总览](./index.md)
- [安装](./install.md)
