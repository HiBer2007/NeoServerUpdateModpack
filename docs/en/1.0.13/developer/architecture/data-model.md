---
title: Data Model
description: Relationships between workspace.json, branch_config, file_manifest, pointers, caches and instance markers.
lang: en
status: complete
updated: 2026-11-28
translation_of: /zh/1.0.13/developer/architecture/data-model.md
---

# Data Model

> **Version**: `workspace.json` is `version: 1.1` since 1.0.6 and adds `git.remotes[]`; `version: 1.0` workspaces remain supported.

## Entity relationships

```mermaid
erDiagram
    WORKSPACE ||--o{ BRANCH : defines
    BRANCH ||--|| BRANCH_CONFIG : has
    BRANCH_CONFIG ||--o{ POINTER : references
    BRANCH_CONFIG ||--|| FILE_MANIFEST : contains
    WORKSPACE ||--|| SYNC_POLICY : configures
    BRANCH ||--o{ CONTENT : stores
    CACHE ||--o{ POINTER : caches
    INSTANCE ||--|| INSTANCE_MARKER : records
```

## workspace.json

Workspace-level config: workspace (mc/modloader), git (remote/default_branch), branches[], sync_policies, export.metadata.

`git.remotes` records every access URL for the same repository in priority order; `git.remote` remains the primary legacy field. At runtime the fastest address is probed according to `--repo-preference` or the default `auto`, while the failure fallback order is preserved (since 1.0.7). RepoEditor saves, branch writes and `exec repo-remotes` keep all three address types:

```json
"git": {
  "remote": "git@github.com:owner/repo.git",
  "remotes": [
    { "type": "ssh",   "url": "git@github.com:owner/repo.git" },
    { "type": "https", "url": "https://github.com/owner/repo.git" },
    { "type": "http",  "url": "http://github.com/owner/repo.git" }
  ],
  "default_branch": "main"
}
```

- `branches[].parent` forms an inheritance chain (cycles rejected);
- `branches[].type` decides client/server use;
- Branch-level policies can override workspace policies.

## branch_config/<branch>.json

| Section | Structure | Purpose |
|---|---|---|
| `file_manifest` | `{relPath: sha256}` | File → content hash |
| `pointer_files` | `{sha256: {resolver, metadata}}` | Hash → download method |
| `serverconfig_sync` | `{enabled, scan_paths, rules}` | L3 save config |
| `custom_mods` | `{enabled, path, merge_order}` | External mod directory |

## Pointers

- Name: `branch_config/<sha256>.pointer`;
- Content: resolver + metadata (+ size/sha256);
- Target path is recorded in `file_manifest` (the pointer has no path).

## Caches

```text
.minecraft/versions/.cache/<sha256>        # build side
.hmcl/nsum/cache/files/<sha256>            # bridge embedded files
```

- Key = content SHA-256;
- Recompute the hash before use (zero trust);
- Caches survive instance deletion and are shared across instances.

## Instance marker

`<instance>/.NSUM/instance.json`:

| Field | Description |
|---|---|
| `repo` / `branch` / `gitBranch` | Repository and branches |
| `packFormat` / `sourceCommit` / `sourceGitBranch` / `defaultBranch` | Provenance |
| `branchType` | Client/server |
| `launchOnSyncFailure` | Whether to launch on failure |

## Lifecycle

```mermaid
stateDiagram-v2
    [*] --> Repo: clone
    Repo --> Merged: checkout + merge parents
    Merged --> Resolved: pointers resolved
    Resolved --> Instance: sync policies applied
    Instance --> [*]
```

## Consistency rules

- `file_manifest` hashes must match pointer/file content;
- Parent chains must be acyclic;
- Every hash in `pointer_files` must have a `.pointer` file (missing ones are reported at build time);
- The instance marker's `repo` must be the user-visible URL, not a local cache path.

## Related

- [Build pipeline](./build-pipeline.md)
- [Sync engine](./sync-engine.md)
