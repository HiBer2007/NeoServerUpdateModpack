---
title: Overview
description: NSUM components, process boundaries and data flow: Runtime, CLI/GUI, bridge, installer, editor, MCDR and plugins.
lang: en
status: complete
updated: 2026-11-27
translation_of: /zh/1.0.14/developer/architecture/overview.md
---

# Overview

NSUM is composed of several processes/components working around one Git repository.

## Components

| Component | Form | Responsibility |
|---|---|---|
| NSUM Runtime | `NeoServerUpdateModpack.exe` + `deploy/` | Build, sync, export, downloads, CLI |
| GUI | same EXE (no args) | Wizard/build pages |
| CLI | same EXE (`info/flow/exec`) | Headless operations and JSON |
| nsum-bridge | HMCL extension jar | NSUM page, launch injection, Runtime install |
| HIC installer | standalone EXE | Install Runtime/Editor, bundled Git |
| NeoWorkspaceEditor | standalone EXE | Repository content editor + CLI |
| MCDR plugin | Python plugin | Server core install/sync |
| Plugin DLLs | `parsers/pointers/exporters/editor/extension` | Parsing, downloads, export, editing |

## Processes and data flow

```mermaid
flowchart TB
    subgraph Client
        HMCL[HMCL + FLFHMCL] --> Bridge[nsum-bridge]
        Bridge --> Runtime[NSUM Runtime]
        Runtime --> Plugins[(Plugin DLLs)]
        Runtime --> Instance[Instance directory]
        Editor[NeoWorkspaceEditor] --> Repo[(Git repository)]
        Editor --> Plugins2[(Editor extensions)]
    end
    subgraph Server
        MCDR[MCDR plugin] --> RuntimeS[Runtime]
        RuntimeS --> ServerDir[Server directory]
    end
    Repo --> Runtime
    Repo --> RuntimeS
    Metadata[metadata site] --> Bridge
    Metadata --> HIC[HIC installer]
    HIC --> Runtime
```

## Module layers

```mermaid
flowchart LR
    NeoCore --> CommonLogger[CommonLoggerCPP]
    NeoWorkspace --> NeoCore
    NeoBuild --> NeoWorkspace
    NeoBuild --> NeoCore
    NeoCLI --> NeoBuild
    GUIWorker --> NeoBuild
    Editor[NeoWorkspaceEditor] --> NeoWorkspace
    Editor --> GUIWorker
    Plugins --> NeoCore
    HIC --> NeoCore
```

- **NeoCore**: interfaces, PluginLoader, paths, parallel downloader;
- **NeoWorkspace**: workspace.json, branches, Git operations, sync policies;
- **NeoBuild**: build engine, branch merge, pointer download, serverconfig, exporter loading;
- **NeoCLI/GUIWorker**: CLI and GUI domain layers;
- **Plugins**: loaded as DLLs at runtime.

## Data directories

The Runtime user-data root on Windows is chosen by `NeoBuild::getAppDataDir()`:

```text
%LOCALAPPDATA%\NeoServerUpdateModpack
```

On Linux it is `$XDG_DATA_HOME/NeoServerUpdateModpack` (fallback `~/.local/share/NeoServerUpdateModpack`).

| Directory | Content | Lifecycle |
|---|---|---|
| `.hmcl/nsum/runtime/` | Runtime installation | replace the whole directory on upgrade |
| `<appdata>/cache/repos/<slug>/` | Git repository cache | persistent; `git clean -fdx` after fetch/reset; re-cloned when invalid |
| `<appdata>/cache/<sha256>` | Pointer download content cache | persistent; SHA-256 addressed |
| `<appdata>/staging/<branch>/` | Build staging | transient; wiped before builds and deleted afterwards since 1.0.13 |
| `<runtime>/stores/mods/` | MCLHR content store | persistent cache; pruned to the current instance mods since 1.0.11 |
| `.hmcl/nsum/cache/files/` | bridge embedded-file cache | persistent on the HMCL side |
| `config/history/` | GUI history and remote cache | persistent |

**Ownership**: `cache/repos`, `staging`, and `stores` are chosen and created by the **NSUM Runtime**. The bridge only reads/mirrors `cache/repos` for branch inspection and passes `--repo`/`--modpack`/`--git-branch`/`--export`; it does not choose these roots.

**Why LocalAppData instead of `%TEMP%`**: `cache/repos` must survive reboots to avoid re-cloning hundreds of MB; `%TEMP%` may be purged by disk cleanup or reboot. `staging` is transient and is deleted after each build since 1.0.13, so its location no longer causes accumulation. For manual cleanup, remove `staging/` and `<slug>/.minecraft/`; keep the other persistent cache directories.

## Key constraints

- Runtime does not depend on system Git (bundled MinGit);
- Plugins interact via exported symbols; cross-DLL STL/Qt passing is constrained (see [ABI](../framework/abi.md));
- All paths are UTF-8 (Windows argv rebuilt);
- Sync failure aborts launch by default.

## Related

- [Design goals](./design-goals.md)
- [Data model](./data-model.md)
