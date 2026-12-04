---
title: Server Config
description: MCDR config.yml handler rewrite and server launch parameters.
lang: en
status: complete
updated: 2026-11-27
translation_of: /zh/1.0.14/extensions/server-plugin/config.md
---

# Server Config

## Handler mapping

MCDR's `config.yml` must set `handler` per core:

| Core type | handler |
|---|---|
| paper / spigot / purpur / folia | `bukkit` |
| fabric / quilt | `fabric` |
| forge / neoforge | `forge` |
| velocity | `velocity` |
| bungeecord / waterfall | `bungeecord` |

The plugin rewrites this field when installing/switching cores.
## Automatic `start_command` (0.5.1+)

After a successful sync the bridge checks `start_command`; if it is still the MCDR template `echo Hello world from MCDReforged` (or empty), it writes the command matching the actual core:

| Core | start_command |
|---|---|
| vanilla / paper / spigot / purpur / folia / mohist / arclight | `java -jar server.jar nogui` |
| fabric | `java -jar fabric-server-launch.jar nogui` |
| quilt | `java -jar quilt-server-launch.jar nogui` |
| neoforge / forge (`run.sh` present) | `bash run.sh nogui` |
| velocity / bungeecord / waterfall | `java -jar server.jar` |

A customized `start_command` is never overwritten; clear it to let the bridge regenerate. The configured `java` path is used (quoted when it contains spaces).

## Other keys

| Key | Description |
|---|---|
| `working_directory` | Server directory |
| `start_command` | Launch command (`java -jar server.jar` etc.) |
| `installer_run_timeout_seconds` | Per-run NeoForge installer timeout (default 600s) |
| `maven_mirrors` | Library mirror bases (BMCLAPI and ForgeCDN by default) |
| `handler` | See above |
| `installer_timeout_seconds` | Per-address installer download timeout (default 120s) |
| `installer_mirrors` | Extra installer mirror URL templates (tried after official) |
| `rcon` | Enable and set a password if needed |

## Suggested launch flags

```text
-Xms4G -Xmx4G -XX:+UseG1GC -jar server.jar nogui
```

- Tune memory to player/mod count;
- Quote paths containing spaces;
- Match the Java version to Minecraft/core requirements.

## Troubleshooting

| Symptom | Check |
|---|---|
| MCDR exits immediately | `start_command` and `working_directory` |
| Plugins not loaded | `plugins/` path and plugin.yml |
| Wrong core detected | `handler` match |

## Related

- [Server plugin](./index.md)
- [Install](./install.md)
