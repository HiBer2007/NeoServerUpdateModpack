---
title: Contributing
description: Branch/commit conventions, PR checklist, code rules (UTF-8 paths, English logs, no comments) and documentation updates.
lang: en
status: complete
updated: 2026-11-27
translation_of: /zh/1.0.10/developer/contributing.md
---

# Contributing

This page summarizes pre-commit conventions: branch strategy, commit messages, PR checks, hard code rules, and docs/code synchronization. Build commands and path rules follow the repository's `AGENTS.md` and `CMakePresets.json`.

## Branches

- `main` stays buildable/deployable; history is small steps on `main`.
- External contributions use short-lived topic branches: `feat/<scope>-<topic>`, `fix/<scope>-<topic>`, `docs/<topic>`, deleted after merge.
- Do not rewrite pushed `main` history; use `git revert`.
- One branch = one change; unrelated formatting increases review cost.
- Submodule changes are committed/pushed in their own repos first; the main repo updates the gitlink.

## Commit messages

Conventional Commits; subject in English, imperative, ≤72 chars; body may explain "why" in Chinese:

```text
<type>(<scope>): <summary>

<optional body: problem, constraints, verification>
```

| Type | Use |
|---|---|
| `feat` | New capability/format/command |
| `fix` | Bug fix |
| `chore` | Version bumps, dependency/submodule pointers, maintenance |
| `docs` | Docs only |
| `refactor` | Structural change without behavior change |
| `build` | CMake, presets, packaging |
| `release` | Release commit, e.g. `release: NSUM 1.0.5` |

## Code rules (hard requirements)

- All logs English, no non-ASCII in sources (GUI text excepted);
- Do not add comments; keep code self-documenting;
- Windows paths always UTF-8: use `fsu8::path` / `u8string()`, never `fs::path(std::string)` or `path.string()`; `std::ifstream`/`std::ofstream` must receive `fsu8::path(...)`, not a UTF-8 `std::string`;
- `GetModuleFileNameW`, `SHGetFolderPathW`, and other wide APIs are required; `applicationDirPath` must be converted with `.toUtf8()`;
- Build/export failures must propagate: `stepSyncTarget` / `SyncPolicyExecutor` / exporter failures must set `success=false` and exit non-zero; never continue to `Build completed successfully`;
- For path changes, verify Chinese runtime + Chinese workspace + Chinese target (`exec build --format hmcl`), and that an uncreatable target exits 1;
- Plugin factories must be `extern "C"` + `__declspec(dllexport)`;
- After changing shared class members/interfaces, rebuild every dependent target;
- Never read moved-from objects; no `std::string`/Qt crossing DLL boundaries without ABI care.

## PR checklist

- [ ] Build passes (`neo_deploy`);
- [ ] Smoke test after layout/class-member changes;
- [ ] `docs_check` passes when docs change;
- [ ] Commit message follows the convention;
- [ ] No build artifacts, `stores/`, `crash-report/`, logs committed;
- [ ] Public API changes update the matching module `usage.md`;
- [ ] Version only bumped when requested.

## Submodules

- Change and push in the submodule repository first;
- Update the main repository gitlink (`git add <submodule>`);
- Do not commit submodule worktree changes as if they were main-repo files.

## Docs

- Docs live in `docs/zh` and `docs/en`; both must be updated together;
- Follow `docs/_meta/style-guide.md`;
- Run `tools/docs_check.ps1` before committing.

## Linux CLI build

The Linux build is **CLI only** (`-DNSUM_LINUX_CLI=ON`) and does not build the GUI, Editor or HCI:

```bash
sudo apt install qt6-base-dev qt6-base-dev-tools nlohmann-json3-dev libspdlog-dev \
    libyaml-cpp-dev libtomlplusplus-dev libzip-dev build-essential ninja-build
# install libzippp from source if unavailable (needs CMAKE_POSITION_INDEPENDENT_CODE=ON)
cmake -S . -B build_linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DNSUM_LINUX_CLI=ON
cmake --build build_linux -j4
./tools/package_linux.sh build_linux NSUM_Runtime_<version>_linux-x86_64.tar.gz <docs-dir>
```

The archive bundles the Qt runtime and TLS plugin; the target only needs system `git`. Windows builds are unchanged (`NSUM_LINUX_CLI=OFF` by default).
## Related

- [Testing](./testing.md)
- [Release](./release.md)
