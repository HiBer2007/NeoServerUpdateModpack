---
title: ADR 0003 · MCLHR mod store and single mods export
description: MCLHR only content-addresses and hard-links in place; NSUM already exports mods/, so MCLHR link projection must never run at the same time.
lang: en
status: complete
updated: 2026-11-30
translation_of: /zh/1.0.14/developer/adr/0003-mclhr-store.md
---

# ADR 0003 · MCLHR mod store and single mods export

## Status

Accepted (2026-11-17, revised 2026-11-30).

## Context

NSUM builds a complete working tree with mod jars in `mods/`. MCLHR maps library coordinates to multiple stores and launch plans, and also offers `mc mods sync --mode link` to project external mod directories into `mods/`.

NeoForge **unconditionally loads every `.jar` in `mods/`**. If NSUM already exports `mods/` and MCLHR links it again, the same content appears under multiple names (`<name>_<sha16>.jar`, `<name>_<sha16>_<sha16>.jar`). NeoForge treats them as separate mods and the module system fails:

```text
ResolutionException: Module ... contains package ...,
module ... exports package ... to ...
```

## Decision

**Use exactly one. NSUM chooses "export the mods folder", so MCLHR mod link projection is not used.**

1. **Runtime `applyMclhrStore()` only content-addresses**: jars in `mods/**/*.jar` are stored as `<runtime>/stores/mods/<stem>_<sha16>.jar`, then linked back to the **original path** with `CreateHardLinkW`. It does not create a second filename or a second `mods` view. Cross-volume falls back to copying.
2. **Bridge never calls the MCLHR CLI**: `NSumMclhr` is removed; no `mc mods sync --instance ... --mode link --prune` after sync.
3. **`.mclhr/mods.json` is only a catalog** (store path and priority); it does not drive a second projection. MCLHR library resolution and launch planning remain usable independently.
4. **External MCLHR mod-directory aggregation and NSUM export are mutually exclusive**: using MCLHR `--mod-dir` requires disabling NSUM's `mods/` export. The bridge does not offer that combination; NSUM export is the default and only supported mode.
5. **Pre-launch cleanup**:
   - non-ZIP, truncated, or misnamed `.jar` files go to `<instance>/mods-invalid/`;
   - same-content files under multiple names (historical MCLHR link leftovers) go to `<instance>/mods-duplicates/`, keeping the original name without hash suffixes.

## Alternatives

| Option | Pros | Cons |
|---|---|---|
| NSUM export + MCLHR link together | Seems to support both features | NeoForge loads duplicates and module conflicts break launch (measured) |
| MCLHR link only, no mods export | Flexible multi-directory aggregation | NSUM build output is not directly launchable; an extra projection step is required |
| NSUM export only (this decision) | Single source of truth, predictable, no duplicate loading | MCLHR multi-directory mod projection is not available; external dirs must be merged manually |

## Consequences

- Positive: `mods/` has one source; the store still deduplicates disk content across instances; no `_sha16_sha16` duplicates.
- Negative: MCLHR `mc mods sync --mode link` cannot be used in NSUM instances; historical leftovers need one-time cleanup (the bridge quarantines them automatically).
- Affected: `NeoCLI` `applyMclhrStore` (in-place hard links), bridge `NSumSyncTask` (validation/dedupe), `stores/mods`, and release packaging (still exclude `stores/`).

## Related

- [MCLHR extension](../../extensions/mclhr.md)
- [NeoCLI module](../Modules/NeoCLI/README.md)
- [Release process](../release.md)
- [ADR 0006 · manifest .nsumpack](./0006-nsumpack-v2.md)
