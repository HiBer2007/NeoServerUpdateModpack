---
title: Troubleshooting
description: Diagnose NSUM install, sync and launch problems by symptom, with log keywords and fixes.
lang: en
status: complete
updated: 2026-11-28
translation_of: /zh/1.0.14/user/troubleshooting.md
---

# Troubleshooting

First decide which layer failed: **HMCL/bridge** → **Runtime sync** → **game launch**. Each layer has its own logs.

## Log locations

| Log | Location |
|---|---|
| Runtime build log | `builder.log` in the runtime directory |
| bridge sync log | `<HMCL>/.hmcl/nsum/logs/` |
| HMCL log | HMCL's own log directory |
| Game crash | instance `crash-reports/` |

## Triage tree

```mermaid
flowchart TD
    A[Symptom] --> B{NSUM page/import OK?}
    B -- No --> C[bridge not loaded/incompatible]
    B -- Yes --> D{Sync OK?}
    D -- No --> E[Check the last log in .hmcl/nsum/logs]
    D -- Yes --> F{Game launches?}
    F -- No --> G[Check HMCL log and crash-reports]
    E --> E1[Network/download/pointer/Git/path]
```

## Symptom 1: install stuck at 0 B/s or download failure

**Log keywords**: `download`, `timeout`, `HTTP 502`, `curl`.

Cause: proxies/networks that dislike large parallel downloads; GitHub throttling.

Fix:

1. Retry (parallel failures fall back to a single stream);
2. Download the Runtime zip manually, place it in `.hmcl/nsum/downloads/`, and use "Install from downloads";
3. Check proxy/firewall and that the metadata site is reachable.

## Symptom 2: sync failure (download/pointer)

**Log keywords**: `PointerDownloader`, `resolve_url`, `SHA-256`, `No resolver`.

| Keyword | Cause | Fix |
|---|---|---|
| `No resolver found` | Pointer plugin not loaded/unknown type | Check the `pointers/` plugins and the resolver name |
| `SHA-256 hash mismatch` | Corrupted/tampered download | Delete the cached file and retry |
| `Download failed` | Network/invalid URL | Check the URL and network |


### Linux: TLS initialization failed (fixed in 1.0.9)

If the log contains:

```text
qt.network.ssl: The backend "cert-only" does not support QSslSocket
TLS initialization failed
```

the runtime was missing OpenSSL or the Qt TLS plugin. Since 1.0.9 the Linux archive contains `plugins/tls/libqopensslbackend.so`, `libssl.so.3`, `libcrypto.so.3`, and `lib/ossl-modules/`; start it with the bundled `./nsum` (it sets `QT_PLUGIN_PATH`, `LD_LIBRARY_PATH`, and `OPENSSL_MODULES`) instead of copying the binary elsewhere.

## Symptom 3: branch checkout fails

**Log keywords**: `pathspec ... did not match`, `checkout failed`.

Cause: confusing the Git branch with the modpack branch; missing remote branch.

Fix: re-select the Git branch in the branch dialog; confirm the branch exists.

## Symptom 4: game crashes on launch

1. Confirm the sync succeeded;
2. Check the Java version (HMCL instance settings);
3. Check that game version/loader match the server;
4. Read `crash-reports` and the HMCL log;
5. Remove conflicting client mods.

## Symptom: repository address is slow, hangs or times out

**Log keywords**: `Repository probe`, `Address failed`, `Process timed out`, `trying the next address`.

Cause: SSH key not configured, HTTPS blocked by a proxy/firewall, or a slow DNS/GitHub route.

Handling:

1. Default `auto` logs each probe latency; check `builder.log` for the slowest/unreachable address;
2. Change **Address priority** in the main program to **prefer SSH/HTTPS/HTTP**, or pass `--repo-preference ssh|https|http`;
3. To pin one address, use `--repo-preference manual` with that exact URL;
4. Shorten waits with `--repo-timeout 30` (runtime) or `probeTimeoutSeconds` / `cloneTimeoutSeconds` / `syncTimeoutSeconds` in `repo.properties` (bridge);
5. For SSH failures, use **SSH Key...** in the main program or run `exec git-ssh-key --test`;
6. Existing checkouts are reused via `git remote set-url` (bridge) or the cache directory (Runtime), never cloned twice.

## Symptom 5: Unicode/non-ASCII path errors

**Log keywords**: `No mapping for the Unicode character`, `TLS initialization failed` (older Linux builds), exit code `-1073740791` (0xC0000409), or `0 files synced` together with `Build completed successfully`.

### Before 1.0.10

`SyncPolicyExecutor`, `BuildEngine`, `InstallConfig`, and `PluginLoader` still constructed UTF-8 strings as ANSI paths, and `stepSyncTarget` failures were only warnings:

```text
Target sync complete: copied=0 merged=0 skipped=0
[*] 0 files synced, 0 failed.
[+] Build completed successfully.
[!] Sync to target failed: No mapping for the Unicode character exists in the target multi-byte code page.
```

### Since 1.0.10

- The runtime install directory, workspace, target instance, plugin/config/pointer/export paths are all UTF-8;
- `stepSyncTarget` failures now return non-zero:
  ```text
  Build failed: sync target directory failed
  ```
- Chinese paths no longer need to be moved to an ASCII directory.

Fix:

1. Check the version:
   ```powershell
   .\NeoServerUpdateModpack.exe info version
   ```
   The full version must be at least `1.0.10.0.1.16`;
2. Remove the old runtime directory and replace it with 1.0.10 as a whole (do not replace only the exe);
3. Run the sync again and confirm `Target sync complete` and `N files synced, 0 failed`;
4. If it still fails, collect `builder.log`, `info version`, the target path, and the full error text.

## Symptom 6: a mod deleted from the repository comes back / old files are rebuilt

**Symptoms**: a jar that was removed from every branch and pushed still appears in the instance `mods/`, or is linked back by MCLHR/other tools; logs may show `restored=N` or `[mclhr] jars linked=...`.

**Cause (before 1.0.11)**:

1. The cached repository worktree kept **untracked/ignored files**; `git reset --hard` only resets tracked files;
2. `runtime/stores/mods/` is a content-store cache and never removed old jars; `.mclhr/mods.json` points at the whole store;
3. A leftover store hardlink in target `mods/` with no hash record was treated as a custom mod, harvested into `.NSUM/custom/mod`, then restored — a loop.

**Since 1.0.11**:

- The cached repository runs `git clean -fdx` after reset; fetch/reset/checkout/clean failures abort instead of building from stale cache;
- `applyMclhrStore` prunes store jars not used by the current instance and logs `[mclhr] ... pruned-stale=N`;
- A leftover target mod that is still the same hardlink as its store jar is deleted with `removed stale store mod <name> (no longer in repo)`;
- Stale `.NSUM/hashes.json` entries that are neither in source nor target are removed.

Fix:

1. Upgrade the runtime to at least `1.0.14.0.1.20`;
2. Run one sync; cleanup is automatic. If the file was copied (not hardlinked) by an older tool, manually delete the target `mods/<name>.jar` and the store copy once;
3. Do not clear `.NSUM/hashes.json` as a workaround — that makes old files look like custom mods.

## Symptom 7: disk usage keeps growing / old jars remain in caches

**Directories**:

```text
%LOCALAPPDATA%\NeoServerUpdateModpack\staging\<branch>\
%LOCALAPPDATA%\NeoServerUpdateModpack\cache\repos\<slug>\.minecraft\versions\
```

**Cause (before 1.0.13)**:

- staging was cleaned only before the next build and never after; one directory per branch remained;
- the cache repository only ran `git reset --hard`; untracked `.minecraft/` was not removed;
- cleanup failures only logged a warning, so old content could still be built.

**Since 1.0.13**:

- staging is force-wiped before each build and a failure aborts;
- HMCL sync builds delete staging when done; CLI build/export cleans it with a scope guard;
- the cache repository runs `git clean -fdx` before and after builds;
- logs:
  ```text
  BuildEngine: cleaned output dir ...\staging\<branch>
  BuildEngine: removed staging dir ...\staging\<branch>
  ```
- a normal build should leave no `staging/<branch>`.

**One-time cleanup of old leftovers**:

```powershell
Remove-Item "$env:LOCALAPPDATA\NeoServerUpdateModpack\staging" -Recurse -Force
Remove-Item "$env:LOCALAPPDATA\NeoServerUpdateModpack\cache\repos\*\.minecraft" -Recurse -Force
```

Keep `cache/repos` itself; only its `.minecraft` build leftovers need removal.

## Symptom 8: no NSUM page in HMCL

- Confirm `mods/nsum-bridge-*.jar` exists and is enabled;
- Confirm the HMCL version meets bridge requirements;
- Check the HMCL log for bridge load errors (missing FLF API dependencies).

## Symptom 9: bundled Git unavailable

```powershell
.\NeoServerUpdateModpack.exe info git
.\NeoServerUpdateModpack.exe exec git-update
```

If it still fails, check `git_path` in `install.conf`, or install system Git as a fallback.

## Symptom 10: MCLHR projection fails

**Log keywords**: `mclhr`, `mc mods sync`.

- Confirm `<runtime>/tools/mclhr/mclhr.jar` exists;
- Check the command and exit code in the bridge log;
- Depending on configuration it may be skipped without blocking launch.

## FLFHMCL compatibility

> **FLFHMCL docs**: compatibility, launch failures and log diagnostics: [FLFHMCL FAQ](https://github.com/HiBer2007/FLFHMCL/blob/docs/bilingual/docs/en/users/flfhmcl/faq.mdx) and [diagnostics](https://github.com/HiBer2007/FLFHMCL/blob/docs/bilingual/docs/en/users/flfhmcl/diagnostics.mdx).

## Report template

```text
Runtime: <info version output>
HMCL: <version>
bridge: <jar version>
OS: <Windows version / Java version>
Symptom:
Reproduction steps:
Logs: <last log in .hmcl/nsum/logs / builder.log>
```
