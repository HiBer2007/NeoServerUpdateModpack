#include "sync_policy_executor.h"
#include "mod_metadata.h"
#include <sync_policy.h>
#include <logger.h>
#include <PluginLoader.h>
#include <nlohmann/json.hpp>
#include <path_utf8.h>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>

namespace NeoBuild {

namespace fs = std::filesystem;

namespace {

constexpr const char* kNsumDir = ".NSUM";
constexpr const char* kCustomModsSub = "custom/mod";
constexpr const char* kHashesFile = ".NSUM/hashes.json";
constexpr const char* kHmclDir = ".hmcl";

// `save/[save]/serverconfig/` 是「存档同步目标」的源与规则（[save] = 每个
// 存档占位），由 L3（ServerConfigSync）路由到 <目标>/saves/<存档>/serverconfig，
// 绝不能按字面路径同步到目标工作目录。
constexpr const char* kSaveRoot = "save";

// HMCL 系统文件：工作区同步模式下目标目录里的这两个文件归 HMCL 所有，
// 本处理器「不识别、不校验、不修改」——不生成、不覆盖、也不作为多余项删除。
constexpr const char* kHmclSystemFiles[] = { "modpack.cfg", "hmclversion.cfg" };

std::string normalizeRel(const std::string& path)
{
    std::string p = path;
    std::replace(p.begin(), p.end(), '\\', '/');
    return p;
}

std::string relOf(const fs::path& base, const fs::path& p)
{
    fs::path rel = fs::relative(p, base);
    if (rel.empty()) return "";
    return normalizeRel(rel.u8string());
}

bool isProtectedRoot(const std::string& rel)
{
    if (rel == kNsumDir || rel.rfind(".NSUM/", 0) == 0) return true;
    if (rel == kHmclDir || rel.rfind(".hmcl/", 0) == 0) return true;
    for (const char* name : kHmclSystemFiles) {
        if (rel == name) return true;
    }
    return false;
}

bool isSaveSyncSource(const std::string& rel)
{
    return rel == kSaveRoot
        || rel.rfind(std::string(kSaveRoot) + "/", 0) == 0;
}

std::string computeSha256(const std::string& filepath)
{
    QFile f(QString::fromUtf8(filepath.data(), static_cast<int>(filepath.size())));
    if (!f.open(QIODevice::ReadOnly)) {
        return "";
    }

    QCryptographicHash hasher(QCryptographicHash::Sha256);
    // 64 KiB 分块：旧实现用 1 MiB 栈缓冲，在 CLI 主线程（默认 1 MiB 栈）
    // 会直接触发栈溢出 0xC00000FD。
    std::vector<char> buffer(64 * 1024);
    qint64 read = 0;
    while ((read = f.read(buffer.data(), static_cast<qint64>(buffer.size()))) > 0) {
        hasher.addData(buffer.data(), static_cast<int>(read));
    }
    f.close();
    return hasher.result().toHex().toStdString();
}

std::string readFile(const std::string& filepath)
{
    QFile f(QString::fromUtf8(filepath.data(), static_cast<int>(filepath.size())));
    if (!f.open(QIODevice::ReadOnly)) {
        return "";
    }
    std::string content = f.readAll().toStdString();
    f.close();
    return content;
}

bool writeFile(const std::string& filepath, const std::string& content)
{
    fs::create_directories(fsu8::path(filepath).parent_path());
    QFile f(QString::fromUtf8(filepath.data(), static_cast<int>(filepath.size())));
    if (!f.open(QIODevice::WriteOnly)) {
        return false;
    }
    f.write(content.data(), static_cast<qint64>(content.size()));
    f.close();
    return true;
}

bool copyFile(const std::string& src, const std::string& dst)
{
    std::error_code ec;
    fs::create_directories(fsu8::path(dst).parent_path(), ec);
    if (ec) return false;
    ec.clear();
    fs::copy_file(fsu8::path(src), fsu8::path(dst), fs::copy_options::overwrite_existing, ec);
    return !ec;
}

bool moveFile(const std::string& src, const std::string& dst)
{
    std::error_code ec;
    fs::create_directories(fsu8::path(dst).parent_path(), ec);
    if (ec) return false;
    ec.clear();
    fs::rename(fsu8::path(src), fsu8::path(dst), ec);
    if (ec) {
        ec.clear();
        if (!copyFile(src, dst)) return false;
        fs::remove(fsu8::path(src), ec);
    }
    return true;
}

} // namespace

struct ExecutorImpl {
    using Result = SyncPolicyExecutor::Result;
    std::string sourceDir;
    std::string targetDir;
    NeoWorkspace::SyncPolicy policy;
    NeoCore::IBuildProgress* progress;
    NeoCore::CancelToken* cancel;
    Result result;

    std::unordered_map<std::string, std::string> hashes;
    std::unordered_set<std::string> sourceFiles;
    std::vector<std::string> mirrorScopes;
    std::string modsScope;
    bool hasModsMirror = false;

    std::vector<std::string> parsersDir;

    bool cancelled() const
    {
        if (cancel && cancel->is_cancelled()) return true;
        if (progress && progress->is_cancelled()) return true;
        return false;
    }

    // L2: 配置文件特化，返回匹配条目或 nullptr
    const NeoWorkspace::SyncPolicyFile* matchFilePolicy(const std::string& rel) const
    {
        for (const auto& f : policy.files) {
            if (f.path == rel) return &f;
            if (!f.path.empty() && f.path.back() == '*') {
                std::string prefix = f.path.substr(0, f.path.size() - 1);
                if (rel.rfind(prefix, 0) == 0) return &f;
            }
        }
        return nullptr;
    }

    // L1: 文件夹策略最长前缀匹配，返回 policy 字符串（可能为 default）
    std::string matchFolderPolicy(const std::string& rel) const
    {
        std::string best;
        size_t bestLen = 0;

        for (const auto& f : policy.folders) {
            if (f.path.empty()) {
                if (bestLen == 0) best = f.policy;
                continue;
            }
            if (rel == f.path || rel.rfind(f.path + "/", 0) == 0) {
                if (f.path.size() > bestLen) {
                    bestLen = f.path.size();
                    best = f.policy;
                }
            }
        }

        if (!best.empty()) return best;
        return policy.defaultFolderPolicy;
    }

    std::string resolveDefault(const std::string& policyName) const
    {
        if (policyName == "default") {
            std::string d = policy.defaultFolderPolicy;
            return (d == "default" || d.empty()) ? "incremental_add" : d;
        }
        return policyName;
    }

    bool isModsScope(const std::string& scope) const
    {
        return scope == "mods" || (scope.size() > 5 && scope.rfind("/mods") == scope.size() - 5);
    }

    void loadHashes()
    {
        hashes.clear();
        std::string hashPath = (fsu8::path(targetDir) / kHashesFile).u8string();
        try {
            std::ifstream in(fsu8::path(hashPath));
            if (!in.is_open()) return;
            auto j = nlohmann::json::parse(in);
            if (j.is_object()) {
                for (auto& [k, v] : j.items()) {
                    if (v.is_string()) {
                        hashes[k] = v.get<std::string>();
                    }
                }
            }
        }
        catch (const std::exception& e) {
            CLogger::Warn("SyncPolicyExecutor: failed to load {}: {}",
                kHashesFile, e.what());
        }
    }

    void saveHashes()
    {
        nlohmann::json j = nlohmann::json::object();
        std::vector<std::string> keys;
        keys.reserve(hashes.size());
        for (const auto& [k, v] : hashes) {
            (void)v;
            keys.push_back(k);
        }
        std::sort(keys.begin(), keys.end());
        for (const auto& k : keys) {
            j[k] = hashes[k];
        }
        writeFile((fsu8::path(targetDir) / kHashesFile).u8string(), j.dump(2) + "\n");
    }

    // 目标是否存在（且是文件）
    bool targetExists(const std::string& rel) const
    {
        return fs::is_regular_file(fsu8::path(targetDir) / fsu8::path(rel));
    }

    // 旧版把目标 mods 硬链接进 <runtime>/stores/mods。若目标文件与 store
    // 中的对应内容仍是同一个文件（硬链接），说明它来自共享内容仓，而不是
    // 用户后来放进 mods 的自定义模组；仓库里已删除时必须删除，不能
    // harvest 成 custom 再 restore，否则会被“缓存复活”。
    bool targetIsStoreHardlink(const std::string& targetPath,
        const std::string& name) const
    {
        const std::string sha = computeSha256(targetPath);
        if (sha.size() < 16) return false;

        const fs::path store = fsu8::path(
            QCoreApplication::applicationDirPath().toUtf8().toStdString())
            / "stores" / "mods";
        const fs::path candidate = store / fsu8::path(
            fsu8::path(name).stem().u8string() + "_" + sha.substr(0, 16) + ".jar");
        std::error_code ec;
        if (!fs::is_regular_file(candidate, ec) || ec) return false;
        ec.clear();
        const bool same = fs::equivalent(
            fsu8::path(targetPath), candidate, ec);
        return !ec && same;
    }

    void pruneStaleHashes()
    {
        for (auto it = hashes.begin(); it != hashes.end();) {
            if (!sourceFiles.count(it->first) && !targetExists(it->first)) {
                it = hashes.erase(it);
            } else {
                ++it;
            }
        }
    }

    bool copyIfNeeded(const std::string& rel, bool overwrite)
    {
        std::string srcPath = (fsu8::path(sourceDir) / fsu8::path(rel)).u8string();
        std::string dstPath = (fsu8::path(targetDir) / fsu8::path(rel)).u8string();

        if (!overwrite && targetExists(rel)) {
            ++result.skippedFiles;
            return true;
        }

        std::string srcHash = computeSha256(srcPath);
        if (srcHash.empty()) {
            result.warnings.push_back("Sync failed (unreadable source): " + rel);
            return false;
        }

        if (overwrite && targetExists(rel)) {
            std::string dstHash = computeSha256(dstPath);
            if (dstHash == srcHash) {
                ++result.skippedFiles;
                hashes[rel] = srcHash;
                return true;
            }
        }

        if (!copyFile(srcPath, dstPath)) {
            result.warnings.push_back("Sync failed (copy error): " + rel);
            return false;
        }

        hashes[rel] = srcHash;
        ++result.copiedFiles;
        return true;
    }

    void mergeFile(const std::string& rel, const NeoWorkspace::SyncPolicyFile& filePolicy)
    {
        std::string srcPath = (fsu8::path(sourceDir) / fsu8::path(rel)).u8string();
        std::string dstPath = (fsu8::path(targetDir) / fsu8::path(rel)).u8string();

        std::string localContent;
        if (targetExists(rel)) {
            localContent = readFile(dstPath);
        }

        NeoCore::PluginLoader loader;
        std::string parsers = (fsu8::path(
            QCoreApplication::applicationDirPath().toUtf8().toStdString()) / "parsers").u8string();
        if (fsu8::exists(parsers)) {
            loader.ScanDirectory(parsers);
        }

        NeoCore::IConfigParser* parser = loader.FindParser(srcPath);
        if (!parser) {
            CLogger::Warn(
                "SyncPolicyExecutor: no parser for '{}', falling back to full copy", rel);
            if (!copyIfNeeded(rel, true)) {
                result.warnings.push_back("Sync failed (no parser): " + rel);
            }
            return;
        }

        std::vector<std::string> trackedKeys = filePolicy.trackedKeys;
        if (trackedKeys.empty()) {
            trackedKeys = parser->list_keys(srcPath);
        }

        std::string remoteContent = readFile(srcPath);
        std::string merged = parser->merge_entries(
            srcPath, trackedKeys, remoteContent, localContent);

        if (merged == localContent) {
            ++result.skippedFiles;
            return;
        }

        if (!writeFile(dstPath, merged)) {
            result.warnings.push_back("Sync failed (merge write error): " + rel);
            return;
        }

        hashes[rel] = computeSha256(srcPath);
        ++result.mergedFiles;
    }

    void collectSourceFiles()
    {
        sourceFiles.clear();

        if (!fsu8::is_directory(sourceDir)) return;

        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(
                 sourceDir, fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) {
                ec.clear();
                continue;
            }
            const fs::directory_entry& entry = *it;
            if (!entry.is_regular_file()) continue;

            std::string rel = relOf(fsu8::path(sourceDir), entry.path());
            if (rel.empty() || isProtectedRoot(rel)) continue;
            // 存档同步源由 L3 路由，不作为字面路径同步
            if (isSaveSyncSource(rel)) continue;

            sourceFiles.insert(rel);
        }
    }

    void collectScopes()
    {
        mirrorScopes.clear();
        hasModsMirror = false;
        modsScope.clear();

        for (const auto& f : policy.folders) {
            std::string p = resolveDefault(f.policy);
            if (p == "mirror") {
                mirrorScopes.push_back(f.path);
            }
            if (isModsScope(f.path) && p == "mirror") {
                hasModsMirror = true;
                modsScope = f.path;
            }
        }

        // 顶层 default_folder_policy = mirror 时，未显式列出的文件夹也要严格镜像；
        // 用空 scope 表示「根」，删除时跳过显式声明的文件夹与文件策略路径。
        if (resolveDefault("default") == "mirror"
            && std::find(mirrorScopes.begin(), mirrorScopes.end(), "") == mirrorScopes.end()) {
            mirrorScopes.push_back("");
        }
    }

    // 显式声明的文件夹/文件策略路径（根 scope 删除时跳过，交由各自策略处理）
    bool isExplicitlyManaged(const std::string& rel) const
    {
        for (const auto& f : policy.folders) {
            if (f.path.empty()) continue;
            if (rel == f.path || rel.rfind(f.path + "/", 0) == 0) return true;
        }
        for (const auto& f : policy.files) {
            if (f.path.empty()) continue;
            if (rel == f.path) return true;
        }
        return false;
    }

    bool inScope(const std::string& scope, const std::string& rel) const
    {
        if (scope.empty()) return true;
        return rel == scope || rel.rfind(scope + "/", 0) == 0;
    }

    // 通用 mirror 删除多余项（mods 作用域交给 runModsMirror）
    void deleteExtras()
    {
        if (!fsu8::is_directory(targetDir)) return;

        for (const auto& scope : mirrorScopes) {
            if (isModsScope(scope) && hasModsMirror) continue;

            std::error_code ec;
            fs::path scopePath = fsu8::path(targetDir) / fsu8::path(scope);
            if (!fsu8::exists(scopePath)) continue;

            for (auto it = fs::recursive_directory_iterator(
                     scopePath, fs::directory_options::skip_permission_denied, ec);
                 it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (ec) {
                    ec.clear();
                    continue;
                }
                if (cancelled()) return;

                const fs::directory_entry& entry = *it;
                if (!entry.is_regular_file()) continue;

                std::string rel = relOf(fsu8::path(targetDir), entry.path());
                if (rel.empty() || isProtectedRoot(rel)) continue;
                if (isSaveSyncSource(rel)) continue;
                // 根级 HMCL 版本描述/图标/游戏运行文件不属于同步内容，严格镜像不得删除
                if (scope.empty() && rel.find('/') == std::string::npos
                    && (rel.rfind("icon.", 0) == 0
                        || rel == "log4j2.xml"
                        || rel == "options.txt"
                        || rel.rfind("natives", 0) == 0
                        || (rel.size() > 4 && rel.rfind(".jar") == rel.size() - 4)
                        || (rel.size() > 5 && rel.rfind(".json") == rel.size() - 5))) {
                    continue;
                }
                // 根 scope 的严格镜像不得动存档目录：存档内容由 L3 serverconfig 规则管理
                if (scope.empty() && (rel.rfind("saves/", 0) == 0 || rel.rfind("save/", 0) == 0)) continue;
                if (scope.empty() && isExplicitlyManaged(rel)) continue;
                if (sourceFiles.count(rel)) continue;

                std::error_code r;
                fs::remove(entry.path(), r);
                if (r) {
                    result.warnings.push_back("Sync failed (delete error): " + rel);
                    continue;
                }
                hashes.erase(rel);
                ++result.deletedFiles;
                CLogger::Debug("SyncPolicyExecutor: deleted extra {}", rel);
            }
        }
    }

    // mods 严格镜像：harvest custom → 清除 .disabled → 复制库回 mods（冲突检测）
    void runModsMirror()
    {
        fs::path sourceMods = fsu8::path(sourceDir) / fsu8::path(modsScope);
        fs::path targetMods = fsu8::path(targetDir) / fsu8::path(modsScope);
        fs::path customLib = fsu8::path(targetDir) / kNsumDir / kCustomModsSub;

        std::error_code ec;
        fs::create_directories(customLib, ec);

        std::unordered_set<std::string> sourceJars;
        std::vector<std::string> sourceJarPaths;
        if (fsu8::is_directory(sourceMods)) {
            for (const auto& entry : fs::directory_iterator(
                     sourceMods, fs::directory_options::skip_permission_denied)) {
                if (!entry.is_regular_file()) continue;
                std::string name = entry.path().filename().u8string();
                if (name.size() < 4 ||
                    name.compare(name.size() - 4, 4, ".jar") != 0) {
                    continue;
                }
                sourceJars.insert(name);
                sourceJarPaths.push_back(entry.path().u8string());
            }
        }

        std::unordered_set<std::string> sourceModIds;
        for (const auto& jar : sourceJarPaths) {
            auto ids = extractModIds(jar);
            sourceModIds.insert(ids.begin(), ids.end());
        }

        // harvest + .disabled 清除
        if (fsu8::is_directory(targetMods)) {
            for (const auto& entry : fs::directory_iterator(
                     targetMods, fs::directory_options::skip_permission_denied)) {
                if (cancelled()) return;
                if (!entry.is_regular_file()) continue;

                std::string name = entry.path().filename().u8string();
                if (sourceJars.count(name)) continue;

                std::string relInTarget = modsScope.empty()
                    ? name
                    : modsScope + "/" + name;

                std::string base = name;
                bool isDisabled = false;
                // 注意 ".jar.disabled" 是 13 字符（旧代码用 12 → 永不命中）
                if (name.size() > 13 &&
                    name.compare(name.size() - 13, 13, ".jar.disabled") == 0) {
                    isDisabled = true;
                    base = name.substr(0, name.size() - 13);
                }
                // 规格：mods 镜像下 `.disabled` 后缀文件直接清除、不保留
                // （旧实现会收进 .NSUM/custom/mod 再还原回 mods）。
                if (isDisabled) {
                    std::error_code r;
                    fs::remove(entry.path(), r);
                    if (r) {
                        result.warnings.push_back(
                            "Sync failed (disabled mod cleanup): " + name);
                    } else {
                        ++result.deletedFiles;
                        CLogger::Info(
                            "SyncPolicyExecutor: cleared disabled mod {}", name);
                    }
                    continue;
                }

                // 上次同步写入的仓库内容（有 hash 记录）已从仓库移除 -> 删除
                if (hashes.count(relInTarget)) {
                    std::error_code r;
                    fs::remove(entry.path(), r);
                    if (r) {
                        result.warnings.push_back(
                            "Sync failed (removed repo mod cleanup): " + name);
                    } else {
                        hashes.erase(relInTarget);
                        ++result.deletedFiles;
                        CLogger::Info(
                            "SyncPolicyExecutor: removed repo mod {} (no longer in repo)",
                            name);
                    }
                    continue;
                }

                std::string libPath = (customLib / fsu8::path(name)).u8string();
                if (fsu8::exists(libPath)) {
                    std::error_code r;
                    fs::remove(entry.path(), r);
                    if (r) {
                        result.warnings.push_back(
                            "Sync failed (custom mod cleanup): " + name);
                    }
                    continue;
                }

                if (targetIsStoreHardlink(entry.path().u8string(), name)) {
                    std::error_code r;
                    fs::remove(entry.path(), r);
                    if (r) {
                        result.warnings.push_back(
                            "Sync failed (stale store mod cleanup): " + name);
                    } else {
                        hashes.erase(relInTarget);
                        ++result.deletedFiles;
                        CLogger::Info(
                            "SyncPolicyExecutor: removed stale store mod {} "
                            "(no longer in repo)", name);
                    }
                    continue;
                }

                std::error_code r;
                fs::rename(entry.path(), fsu8::path(libPath), r);
                if (r) {
                    r.clear();
                    if (!copyFile(entry.path().u8string(), libPath)) {
                        result.warnings.push_back(
                            "Sync failed (custom mod harvest): " + name);
                        continue;
                    }
                    fs::remove(entry.path(), r);
                }
                ++result.customHarvested;
                CLogger::Info(
                    "SyncPolicyExecutor: harvested custom mod {} -> {}/",
                    name, kNsumDir + std::string("/") + kCustomModsSub);
            }
        }

        // restore：库中模组复制回 mods（modId 冲突则保留在库中 + 警告）
        if (fsu8::is_directory(customLib)) {
            for (const auto& entry : fs::directory_iterator(
                     customLib, fs::directory_options::skip_permission_denied)) {
                if (cancelled()) return;
                if (!entry.is_regular_file()) continue;

                std::string name = entry.path().filename().u8string();
                // 只还原启用中的 .jar；`.jar.disabled` 属禁用态，规格要求
                // 直接清除、不还原到 mods。
                if (name.size() < 4 ||
                    name.compare(name.size() - 4, 4, ".jar") != 0) {
                    continue;
                }

                std::string dstPath = (targetMods / fsu8::path(name)).u8string();
                if (fsu8::exists(dstPath)) continue;

                bool conflict = false;
                auto ids = extractModIds(entry.path().u8string());
                for (const auto& id : ids) {
                    if (sourceModIds.count(id)) {
                        conflict = true;
                        break;
                    }
                }

                if (conflict) {
                    result.warnings.push_back(
                        "Custom mod '" + name
                        + "' conflicts with a repo mod, kept in " + kNsumDir
                        + "/" + kCustomModsSub);
                    continue;
                }

                std::error_code r;
                fs::create_directories(targetMods, r);
                r.clear();
                fs::copy_file(entry.path(), fsu8::path(dstPath),
                    fs::copy_options::overwrite_existing, r);
                if (r) {
                    result.warnings.push_back(
                        "Sync failed (custom mod restore): " + name);
                    continue;
                }

                ++result.customRestored;
                CLogger::Info(
                    "SyncPolicyExecutor: restored custom mod {}", name);
            }
        }
    }

    void run()
    {
        fs::path src = fsu8::path(sourceDir).lexically_normal();
        fs::path dst = fsu8::path(targetDir).lexically_normal();
        if (src == dst) {
            result.warnings.push_back(
                "Sync target equals build directory, skipping sync");
            result.success = true;
            return;
        }

        std::error_code ec;
        fs::create_directories(fsu8::path(targetDir), ec);
        if (ec) {
            result.success = false;
            result.warnings.push_back("Sync failed (cannot create target dir): "
                + ec.message());
            return;
        }

        fs::create_directories(fsu8::path(targetDir) / kNsumDir / "cache", ec);
        if (ec) {
            result.success = false;
            result.warnings.push_back("Sync failed (cannot create .NSUM dir): "
                + ec.message());
            return;
        }

        loadHashes();
        collectSourceFiles();
        collectScopes();

        std::vector<std::string> sortedFiles(sourceFiles.begin(), sourceFiles.end());
        std::sort(sortedFiles.begin(), sortedFiles.end());

        const size_t total = sortedFiles.size();
        size_t done = 0;
        int subHandle = -1;
        if (progress) {
            subHandle = progress->add_sub_bar("同步目标工作目录");
        }

        for (const auto& rel : sortedFiles) {
            if (cancelled()) break;

            ++done;
            if (subHandle > 0 && (done % 32 == 0 || done == total)) {
                int pct = total > 0
                    ? static_cast<int>(done * 100 / total)
                    : 100;
                progress->set_sub_progress(subHandle, pct);
                progress->set_sub_info(subHandle, std::to_string(done)
                    + "/" + std::to_string(total));
            }

            const NeoWorkspace::SyncPolicyFile* filePolicy = matchFilePolicy(rel);
            if (filePolicy) {
                if (filePolicy->mode == "ignore") {
                    ++result.skippedFiles;
                    continue;
                }
                if (filePolicy->mode == "partial") {
                    mergeFile(rel, *filePolicy);
                    continue;
                }
                if (filePolicy->mode == "force") {
                    copyIfNeeded(rel, true);
                    continue;
                }
                // mode == "full": 遵守文件夹策略 (回落, 与无文件策略一致)
            } else if (std::find(policy.configFiles.begin(),
                policy.configFiles.end(), rel) != policy.configFiles.end()) {
                // 用户标记为配置文件的路径: 无解析器时按全量覆盖处理 (full 语义)
                copyIfNeeded(rel, true);
                continue;
            }

            std::string folderPolicy = resolveDefault(matchFolderPolicy(rel));
            if (folderPolicy == "skip") {
                ++result.skippedFiles;
                continue;
            }
            if (folderPolicy == "mirror") {
                copyIfNeeded(rel, true);
                continue;
            }
            if (folderPolicy == "incremental_add") {
                copyIfNeeded(rel, false);
                continue;
            }
            // incremental_overwrite
            copyIfNeeded(rel, true);
        }

        if (subHandle > 0) {
            progress->remove_sub_bar(subHandle);
        }

        if (cancelled()) {
            result.warnings.push_back("Sync to target cancelled");
            saveHashes();
            return;
        }

        deleteExtras();
        if (hasModsMirror) {
            runModsMirror();
        }

        pruneStaleHashes();
        saveHashes();
    }
};

SyncPolicyExecutor::Result SyncPolicyExecutor::execute(
    const std::string& sourceDir,
    const std::string& targetDir,
    const NeoWorkspace::SyncPolicy& policy,
    NeoCore::IBuildProgress* progress,
    NeoCore::CancelToken* cancel)
{
    ExecutorImpl impl;
    impl.sourceDir = sourceDir;
    impl.targetDir = targetDir;
    impl.policy = policy;
    impl.progress = progress;
    impl.cancel = cancel;

    try {
        impl.run();
    }
    catch (const std::exception& e) {
        impl.result.success = false;
        impl.result.warnings.push_back(
            std::string("Sync to target failed: ") + e.what());
    }

    return impl.result;
}

} // namespace NeoBuild



