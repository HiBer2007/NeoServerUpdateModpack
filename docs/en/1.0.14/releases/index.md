---
title: Releases
description: NSUM version highlights and release links.
lang: en
status: complete
updated: 2026-11-29
translation_of: /zh/1.0.14/releases/index.md
---

# Releases

Full release history: [GitHub Releases](https://github.com/HiBer2007/NeoServerUpdateModpack/releases).

## 1.0.14 (2026-12-04)

- **Fixes the 1.0.13 export regression**: NSUM/MCBBS/Modrinth `target.output_path` now uses staging instead of the cache repository's `.minecraft/versions`; the post-build `git clean -xfd` in the `BuildEngine` destructor can no longer delete the build_dir before export;
- **Exports are still cleaned**: `StagingCleanup` removes staging after build/export; cache-repository `.minecraft` leftovers are still cleaned;
- **Verified**: NSUM export produced `1,082 B`; MCBBS and Modrinth exports exited 0; `staging/base=False` and `cache/.minecraft=False`;
- 1.0.13 staging cleanup, 1.0.12 cache self-healing, 1.0.11 store pruning, and 1.0.10 Unicode paths are retained;
- Full version `1.0.14.0.1.20`.

## 1.0.13 (2026-12-03)

- **Build staging no longer accumulates**: `stepMergeBranches` force-deletes `staging/<branch>` before every build; delete/create failures abort instead of continuing with old staging;
- **Post-build cleanup**: HMCL sync builds remove staging in the `BuildEngine` destructor; CLI build/export uses a scope guard, so success, failure, and cancellation leave no `<branch>/mods` leftovers;
- **Cache repo cleaned before and after**: the cache repository runs `git clean -fdx` before the build and again afterwards, removing build artifacts accidentally written to `cache/repos/<repo>/.minecraft/versions`;
- **Verified**: adding an old `staging/base/mods/STAGING_STALE.jar` produced `cleaned output dir` / `removed staging dir`; the output had no stale jar and staging was gone; `exec build` still reported `7 files synced, 0 failed`;
- Full version `1.0.14.0.1.20`.

## 1.0.12 (2026-12-03)

- **Cache invalidation now self-heals**: the cache is disposable; when `git fetch` or `git checkout` fails, `ensureRepoCloned` deletes the cache and re-clones from the repository URL instead of refusing immediately;
- **Exit only if re-clone also fails**: only when every repository address fails (network, auth, disk permissions) does the command fail; the next run retries, so the cache cannot get stuck in a permanent refusal state;
- **Build-time cleanup retained**: after re-cloning, the cache still runs `git clean -fdx`; 1.0.11 MCLHR store pruning and stale hardlink cleanup are retained;
- **Verified**: after setting the local cache's `origin` to an invalid URL, the build logged `Cache fetch failed` → `Cache is stale or broken; rebuilding it from scratch` → `Repository cloned` → `Build completed successfully` with exit 0; it exits 1 only when the remote is unreachable (530/SSH timeout), listing each address failure;
- Full version `1.0.14.0.1.20`.

## 1.0.11 (2026-12-03)

- **Stale cache no longer rebuilt**: after fetch + reset the cached repository runs `git clean -fdx`, removing old untracked/ignored files (verified with a leftover `branches/.../mods/*.jar` and `.minecraft/`); fetch, reset, checkout, or clean failures now abort instead of falling back to an old worktree;
- **Old MCLHR store no longer resurrects deleted mods**: `applyMclhrStore` keeps only store jars for the current instance's mods and logs `pruned-stale=N`; during sync, a leftover target mod that is still the same hardlink as its store jar (`fs::equivalent`) is deleted as a stale store artifact instead of being harvested into custom and restored;
- **Hash manifest cleanup**: stale `.NSUM/hashes.json` entries that are neither in the current source nor in the target are removed;
- **Verified**: a manually injected `STALE_CACHE_TEST.jar` in the cache was removed by `git clean` and did not reach the output; a store jar hardlinked into target mods was deleted with `removed stale store mod StaleTest.jar`; normal `client-Voxy` sync: `292 files synced, 0 failed`, `jars linked=277 pruned-stale=12`;
- Full version `1.0.14.0.1.20`.

## 1.0.10 (2026-12-02)

- **Unicode paths throughout**: runtime install directory, workspace/repository, target instance, plugin directories, config/pointer/export paths now use UTF-8-aware `fsu8::path` / `QString::fromUtf8`; the `No mapping for the Unicode character exists...` failure is gone under Chinese paths;
- **Target sync failures are fatal**: `stepSyncTarget` failure now returns exit 1 with `Build failed: sync target directory failed`; `0 files synced` + `Build completed successfully` can no longer happen;
- **Installer/plugin paths**: `InstallConfig` (`install.conf`), `PluginLoader`, `ModpackExporter`, and `PointerDownloader` all use UTF-8; `SHGetFolderPathW` replaces the ANSI variant;
- **Verified**: runtime under `K:\中文路径测试\运行时`, Chinese workspace and output: `client-Voxy` sync reported `286 files synced, 0 failed` and wrote the correct `earlyWindowProvider`; an invalid target path now exits 1.

## 1.0.9 (2026-11-29)

- **Linux HTTPS fix**: the Linux runtime now bundles `libssl.so.3` (required by `libqopensslbackend.so`) and OpenSSL `ossl-modules`, and sets `OPENSSL_MODULES`; Qt no longer falls back to `cert-only`, so pointer mods download over HTTPS;
- **Sync failures are no longer silent**: if any pointer file fails to download or place, `exec build` exits non-zero and reports the failed count; the bridge aborts instead of launching a server with missing mods;
- **nsum-bridge-mcdr 0.5.3**: NeoForge libraries prefer BMCLAPI (ForgeCDN/official fallback), embedded installer URLs are rewritten automatically, `_run` has a timeout, and MCDR config is written via `modify_mcdr_config`;

## 1.0.8 (2026-11-29)

- **Fixed server core exported as vanilla**: when a `workspace.json` branch has `core: vanilla` but a `neoforge`/`forge`/`fabric`/`quilt` loader, loading/export normalizes the core from the loader; Editor CLI infers `--core` for server branches from the parent/workspace modloader; `.nsumpack` now writes `neoforge` etc.;
- **nsum-bridge-mcdr 0.5.2**: legacy packs with `core: vanilla` and a NeoForge loader correct the core and write it back to `.NSUM/instance.json` (no vanilla `server.jar`); after sync a template MCDR `start_command` is replaced with the real launch command (Forge/NeoForge prefer `bash run.sh nogui`), while custom commands are preserved; installers prefer `.nsum/cache` with mirror/cache fallback, and `sourceCommit` is refreshed after sync;
- **Linux CLI release**: `NSUM_Runtime_1.0.8_linux-x86_64.tar.gz`, no GUI/Editor/HCI, bundled Qt runtime; only system `git` is required;
- Windows Runtime/CLI/Installer and the Linux tarball are rebuilt with these fixes;
- Format unchanged: `pack_format 3` / `workspace.json 1.1`; full version `1.0.8.0.1.14`.
## 1.0.7 (2026-11-28)

- **Automatic fastest address**: with multiple URLs the runtime CLI probes each address and the bridge probes in parallel and prefer the lowest-latency one;
- **Timeout fallback**: per-address timeouts (8s probe / 120s clone / 300s sync) automatically try the next address;
- **Manual selection**: `--repo-preference auto|ssh|https|http|manual` (runtime), `.hmcl/nsum/repo.properties` `preference=auto|ssh|https|http|manual|<URL>` (bridge), editor primary selector and explicit URL input;
- The main program repository page adds an **Address priority** selector (auto fastest / prefer SSH / HTTPS / HTTP); a clone attempt times out after 60s and falls back;
- Companion **MCDR server plugin 0.5.0**: `.nsumpack` import (pack_format 2/3, `repository.urls`, `embedded` cache), `!!nsum` commands, and Neoforge/Velocity server updates; forwards `repo_preference` / `repo_timeout_seconds` to the Runtime.

## 1.0.6 (2026-11-28)

- **Multiple repository URLs**: `workspace.json` is now `version: 1.1` with `git.remotes[]` (SSH/HTTPS/HTTP, primary first); `.nsumpack` moves to `pack_format` / `schema` **3** with `repository.urls[]`; legacy `url` is still written;
- **SSH key management**: **SSH Key...** beside the main-program repository input, the editor Git menu, and `exec git-ssh-key` (list/generate/public-key/test/configure) in both CLIs; `GIT_SSH_COMMAND` is injected automatically, fixing the 300s clone timeout caused by bundled MinGit without SSH configuration;
- **Repository URL management**: `exec repo-remotes`; the editor Repository settings tab now has SSH/HTTPS/HTTP fields plus a primary selector;
- **System Git priority**: `use_system_git=true` in `install.conf` now really skips bundled Git;
- bridge `0.4.5.17`: probes `repository.urls` in order, falls back on failure and reuses an existing checkout via `git remote set-url`.

## 1.0.5 (2026-11-27)

- Headless editor CLI: `info` / `exec` / `help` with built-in Git commands for AI/scripts;
- `.nsumpack` became manifest-only `pack_format 2`: `nsum.index.json` by default, embedded files require explicit `--embed-patterns` and record their source commit;
- bridge `0.4.4.17`: installs `embedded[]` files and caches them by SHA-256;
- Documentation rebuilt (four sections, bilingual, Nextra-ready).

## 1.0.4 (2026-11-26)

- Multi-threaded Range downloads for runtime and HIC dependencies (single-stream fallback);
- bridge parallel downloader.

## 1.0.3

- Fixed non-ASCII path crashes (UTF-8 argv/path end-to-end);
- Improved bundled Git detection and auto-update.

## Older releases

See GitHub Releases and the corresponding tags.

## Related

- [Updates](../user/updates.md)
- [Release process](../developer/release.md)
