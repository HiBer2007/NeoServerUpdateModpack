---
title: Server Plugin
description: NSUM's MCDR plugin: server core install, config rewrite, repository sync and launch.
lang: en
status: complete
updated: 2026-11-28
translation_of: /zh/1.0.10/extensions/server-plugin/index.md
---

# Server Plugin

The NSUM server side is driven by an MCDR plugin (separate repository): it installs the core, syncs repository content and launches the server.

- Repository: [HiBer2007/nsum-bridge-mcdr](https://github.com/HiBer2007/nsum-bridge-mcdr)
- Current version: **0.5.3**
- Requires NSUM Runtime **>= 1.0.7** (older runtimes still sync, but without fastest selection/timeout fallback)

## Capabilities

| Capability | Description |
|---|---|
| `.nsumpack` import | pack_format 2/3, `repository.urls[]`, `embedded[]`, legacy `overrides/` (0.5.3) |
| Core install | vanilla / plugin / modded / hybrid / proxy / geyser |
| Config rewrite | Update MCDR `config.yml` handler and `start_command` per core |
| Repository sync | Run the Runtime sync for the `server` branch |
| Multi-address selection | `repo_preference` is forwarded to the Runtime: fastest / timeout fallback / manual |
| Server commands | `!!nsum status`, `!!nsum sync`, `!!nsum install <pack>` |
| Plugin merge | Merge `plugin/<name>/` into `plugins/<name>/` |
| Bundled Git | Resolve bundled Git via `gitpath` and prepend PATH |

## Plugin configuration

```json
{
  "repo": "git@github.com:you/your-server-repo.git",
  "repo_preference": "auto",
  "repo_timeout_seconds": 0
}
```

- `repo_preference`: `auto` (default, fastest) / `ssh` / `https` / `http` / `manual` (only `repo`);
- `repo_timeout_seconds`: per-address probe/clone timeout; `0` uses the Runtime defaults (8s probe, 120s clone).

The file lives in the MCDR plugin data directory (`config/nsum_bridge/config.json`); the CLI sync also accepts `--repo-preference` / `--repo-timeout`.

### `.nsumpack` import

```json
{
  "nsumpack": "/opt/nsum/server.nsumpack",
  "nsumpack_install": "if_missing"
}
```

`if_missing` imports only when `.NSUM/instance.json` is missing; `always` re-imports on every start; `never` ignores it. You can also use `!!nsum install <pack>` or CLI `--nsumpack <pack>`. Import writes `instance.json` (including `repoUrls`, `branchType`, `core`, `gameVersion`, loader version), installs files declared by `embedded[]` and caches them under `.nsum/cache/files/<sha256>`; legacy packs fall back to extracting all `overrides/`.


## Installer cache and mirrors (0.5.3+)

When installing NeoForge/Forge/Fabric/Quilt the bridge uses a local installer cache first:

```text
<srv>/.nsum/cache/neoforge-<version>-installer.jar
<srv>/.nsum/cache/forge-<mc>-<version>-installer.jar
```

- A cache file must be a non-empty JAR starting with the ZIP magic `PK`; invalid files are ignored;
- If the official Maven download fails, the BMCLAPI mirror is tried; if all fail, a valid existing cache is used instead of aborting;
- `installer_timeout_seconds` (default 120) limits each address; `installer_mirrors` appends custom URL templates.

## sourceCommit update (0.5.3+)

After a successful sync the bridge resolves `git_branch`/`HEAD` with `git ls-remote` and writes the real remote commit to `.NSUM/instance.json` (`sourceCommit`, `sourceGitBranch`), so it no longer stays at the commit recorded when the `.nsumpack` was imported.

## Library mirrors and installer timeout (0.5.3+)

The NeoForge installer's `--mirror` does not rewrite absolute library URLs embedded in the installer, so the bridge rewrites `https://maven.neoforged.net/releases` to a mirror inside a copy of the installer before running `--installServer`:

1. `https://bmclapi2.bangbang93.com/maven` (preferred, more sources);
2. `https://neoforged.forgecdn.net/releases`;
3. official `https://maven.neoforged.net/releases`.

Each attempt is bounded by `installer_run_timeout_seconds` (default 600s); a timeout kills the process group and moves to the next mirror instead of hanging MCDR. `maven_mirrors` appends custom mirror bases.

## MCDR config saving (0.5.3+)

Uses MCDR 2.7+'s `modify_mcdr_config({"handler": ..., "start_command": ...})` so the change is written and applied immediately; only older versions fall back to `save_config()`. No more "does not support automatic saving" followed by editing `config.yml` by hand.

## Core categories

| Category | Examples |
|---|---|
| vanilla | vanilla |
| plugin | paper / purpur / folia |
| modded | forge / neoforge / fabric / quilt |
| hybrid | mohist / arclight / cardboard |
| proxy | velocity / bungeecord / waterfall |
| geyser | geyser |

> Only branches with `branchType=server` may install a plugin-server core.

## Flow

```mermaid
flowchart LR
    A[Read instance/branch config] --> B[Resolve core]
    B --> C[Install/update core]
    C --> D[Sync server branch]
    D --> E[Rewrite config.yml]
    E --> F[Launch server]
```

## Pages

- [Install](./install.md): core selection and installation;
- [Sync](./sync.md): server sync flow;
- [Config](./config.md): config.yml rewrite and plugin directories.

## Related

- [Client bridge](../client-bridge/index.md)
- [Sync and launch](../../user/sync-and-launch.md)
