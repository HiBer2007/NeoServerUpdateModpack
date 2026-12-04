---
title: Sync and Launch
description: The full chain from clicking launch to entering the game: injection, branch selection, Runtime sync and failure policy.
lang: en
status: complete
updated: 2026-11-27
translation_of: /zh/1.0.14/user/sync-and-launch.md
---

# Sync and Launch

Launching an NSUM instance does not start the game directly: HMCL first runs a **Runtime sync**, and only continues when it succeeds.

## Sequence

```mermaid
sequenceDiagram
    participant U as Player
    participant H as HMCL
    participant B as nsum-bridge
    participant R as NSUM Runtime
    U->>H: Click launch
    H->>B: checkGameState injection
    B->>B: Read .NSUM/instance.json
    B->>U: Branch selection dialog
    B->>R: exec build --format hmcl --export <instance>
    R->>R: clone/fetch → checkout → merge → pointer download → sync
    R-->>B: Progress/result
    alt Sync succeeded
        B-->>H: Continue original launch
        H->>U: Launch game
    else Sync failed
        B-->>U: Show error (abort by default)
    end
```

## Injection point

bridge injects the sync task into HMCL's launch check phase:

- wraps `LauncherHelper.checkGameState` via Mixin;
- task chain: `NSumSyncTask` (NSUM update check) → original launch flow;
- progress is shown in the HMCL task dialog and can be cancelled.

## Branch selection

On first launch/first sync there is a three-step selection (inside the task dialog, not a separate window):

1. Git branch (`git_branch`);
2. Modpack branch (`branch`);
3. Confirm.

The choice is stored in `<instance>/.NSUM/instance.json` and reused; read-only/single candidates are skipped.

## What the sync does

1. Clone or fetch the repository (`.hmcl/nsum/repos/`);
2. Checkout the Git branch and fast-forward to upstream;
3. Merge parent branches for the modpack branch;
4. Resolve pointers, download missing files by SHA-256 and verify;
5. Apply `sync_policies` and file markers (delete/override);
6. Write the instance directory (HMCL format).

## Failure policy

| Case | Default behavior |
|---|---|
| Network/download failure | Sync fails, launch aborts, error shown |
| `launchOnSyncFailure=true` | Launch with stale content (not recommended) |
| User cancels | Sync and launch abort |

After a failure, check the latest log in `.hmcl/nsum/logs/`.

## MCLHR integration

**Choose one: MCLHR mod link or NSUM `mods/` export.**

Runtime already exports `mods/`; the bridge never calls `mclhr mc mods sync --mode link`. Runtime only content-addresses files into `<runtime>/stores/mods` and hard-links them back to the original path. Otherwise NeoForge loads duplicate `_<sha16>` copies and reports module conflicts.

Before launch the bridge quarantines:

- invalid/non-ZIP `.jar` files → `mods-invalid/`;
- same content under multiple names → `mods-duplicates/`.

## Why some directories are missing

Whether `config/`, `global_packs/`, `resource_packs/` appear depends on:

1. whether the repository branch actually commits those files;
2. whether `sync_policies.folders` allows copying them.

For HBNS-V3 the current policy is:

```json
{
  "config": "skip",
  "defaultconfigs": "skip",
  "global_packs": "mirror",
  "mods": "mirror"
}
```

So `config` and `defaultconfigs` are not released; `global_packs` is mirrored; `resource_packs` is copied only if present and not skipped.

To release `config`, change the workspace policy to `incremental_add` / `mirror` and commit the config files to the branch. NSUM cannot create directories that do not exist in the repository.

## FLFHMCL

The launcher injection layer (FLFHMCL) behavior is described in its own docs.

> **FLFHMCL docs**: Agent launch flow, Early Display and instance selection: [FLFHMCL first launch](https://github.com/HiBer2007/FLFHMCL/blob/docs/bilingual/docs/en/users/flfhmcl/first-launch.mdx).

## Related

- [Quick start](./quick-start.md)
- [Troubleshooting](./troubleshooting.md)
