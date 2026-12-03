---
title: MCLHR Integration
description: MCLHR only content-addresses and hard-links in place; NSUM already exports mods/, so MCLHR link projection must not run.
lang: en
status: complete
updated: 2026-11-30
translation_of: /zh/1.0.13/extensions/mclhr.md
---

# MCLHR Integration

MCLHR (`mclhr.jar`) maps library coordinates to multiple stores and launch plans, and offers `mc mods sync --mode link` to project external mod directories into `mods/`.

## Core constraint

**Choose one: MCLHR mod link or NSUM `mods/` export.**

NeoForge **unconditionally loads every `.jar` in `mods/`**. NSUM Runtime already exports a complete `mods/` tree. Running MCLHR link afterwards creates copies such as `_<sha16>` and `_<sha16>_<sha16>`; NeoForge treats them as separate mods and refuses to start with module/package conflicts.

NSUM therefore:

- treats the exported `mods/` tree as the only source;
- never invokes MCLHR mod link;
- keeps `.mclhr/mods.json` as a catalog only (store path and priority), not a second projection instruction;
- still allows MCLHR library resolution and launch planning independently.

## Flow

```mermaid
sequenceDiagram
    participant R as Runtime
    participant S as stores/mods
    participant I as Instance mods/
    R->>R: Build produces mods/**/*.jar
    R->>S: Store as <stem>_<sha16>.jar
    R->>I: CreateHardLinkW back to the original path (no new filename)
    R->>R: Write .mclhr/mods.json (catalog only)
    Note over R,I: Never run mclhr mc mods sync --mode link
```

## Pre-launch cleanup

After each sync, before launch, the bridge scans the instance `mods/`:

| Case | Action |
|---|---|
| Non-ZIP, truncated, or misnamed `.jar` | Move to `mods-invalid/` |
| Same content under multiple names (historical link leftovers) | Move to `mods-duplicates/`, keep the original name without hash suffixes |

These correspond to NeoForge `zip END header not found` and `ResolutionException: contains package` respectively.

## Directories

| Path | Content |
|---|---|
| `<runtime>/tools/mclhr/mclhr.jar` | MCLHR executable (library resolution / launch plan) |
| `<runtime>/stores/mods/` | Content-addressed mod store |
| `<instance>/.mclhr/mods.json` | Catalog record (not a second projection) |
| `<instance>/mods/` | The only mod loading directory |
| `<instance>/mods-invalid/` | Invalid jar quarantine |
| `<instance>/mods-duplicates/` | Duplicate-content quarantine |

## Notes

- Hard links cannot cross volumes (automatic copy fallback);
- Do not manually add another copy of the same jar to `mods/`;
- Using MCLHR `--mod-dir` aggregation requires disabling NSUM's `mods/` export; the bridge does not offer that combination;
- Deleting store files breaks links; re-sync rebuilds them.

## Related

- [Sync and launch](../user/sync-and-launch.md)
- [Server plugin](server-plugin/index.md)
