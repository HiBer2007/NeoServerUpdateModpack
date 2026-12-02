#include "serverconfig_sync.h"
#include <PluginLoader.h>
#include <logger.h>
#include <path_utf8.h>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <QFile>
#include <QDir>
#include <QFileInfo>
#include <QCoreApplication>

namespace NeoBuild {

namespace fs = std::filesystem;

namespace {

std::string trim(const std::string& s)
{
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

} // namespace

ServerConfigSync::ServerConfigSync() = default;

bool ServerConfigSync::init(const std::string& savesDir,
    const std::string& repoRoot,
    const std::string& branchName)
{
    savesDir_ = savesDir;
    repoRoot_ = repoRoot;
    branchName_ = branchName;

    fs::path ruleBase = fs::u8path(repoRoot_) / "branches" / branchName_
        / "save" / "[save]" / "serverconfig" / ".rule";
    ruleDir_ = ruleBase.u8string();

    if (branchName_.empty()) {
        CLogger::Warn("ServerConfigSync: empty branch name, rules disabled");
        ruleDir_.clear();
    }

    loadRules();

    CLogger::Info("ServerConfigSync: initialized saves={} rules={}",
        savesDir_, ruleDir_.empty() ? "(none)" : ruleDir_);
    return true;
}

bool ServerConfigSync::hasRules() const
{
    return !ruleDir_.empty() && fsu8::exists(ruleDir_);
}

void ServerConfigSync::loadRules()
{
    defaultMode_ = ServerConfigMode::Full;
    fileModes_.clear();
    fileTrackedKeys_.clear();

    if (ruleDir_.empty() || !fsu8::exists(ruleDir_)) {
        return;
    }

    auto parseMode = [](const std::string& m, ServerConfigMode fallback) -> ServerConfigMode {
        if (m == "full" || m == "overwrite" || m == "force") return ServerConfigMode::Full;
        if (m == "partial" || m == "merge") return ServerConfigMode::Partial;
        if (m == "ignore") return ServerConfigMode::Ignore;
        return fallback;
    };

    try {
        fs::path globlePath = fs::u8path(ruleDir_) / "globle.json";
        if (fsu8::exists(globlePath)) {
            std::ifstream f(globlePath);
            nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
            if (j.is_object() && j.contains("default_mode") && j["default_mode"].is_string()) {
                defaultMode_ = parseMode(j["default_mode"].get<std::string>(),
                    ServerConfigMode::Full);
            }
            // 本层文件夹同步模式 (full 模式应用): skip/mirror/incremental_add/
            // incremental_overwrite, 默认 mirror (与原覆盖语义一致)
            if (j.is_object() && j.contains("folder_mode") && j["folder_mode"].is_string()) {
                const std::string fm = j["folder_mode"].get<std::string>();
                if (fm == "skip") folderMode_ = ServerConfigFolderMode::Skip;
                else if (fm == "incremental_add") folderMode_ = ServerConfigFolderMode::IncrementalAdd;
                else if (fm == "incremental_overwrite") folderMode_ = ServerConfigFolderMode::IncrementalOverwrite;
                else folderMode_ = ServerConfigFolderMode::Mirror;
            }
        }

        fs::path listPath = fs::u8path(ruleDir_) / "list.json";
        if (fsu8::exists(listPath)) {
            std::ifstream f(listPath);
            nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
            if (j.is_object() && j.contains("files") && j["files"].is_object()) {
                for (const auto& [path, val] : j["files"].items()) {
                    std::string rel = path;
                    std::replace(rel.begin(), rel.end(), '\\', '/');
                    if (val.is_string()) {
                        // 旧格式: { <rel>: "mode" }
                        fileModes_[rel] = parseMode(val.get<std::string>(),
                            ServerConfigMode::Full);
                        continue;
                    }
                    if (!val.is_object()) continue;
                    // 新格式: { <rel>: {mode, tracked_keys} } (与 sync_policies.files 一致)
                    const std::string mode = val.value("mode", "full");
                    fileModes_[rel] = parseMode(mode, ServerConfigMode::Full);
                    if (val.contains("tracked_keys") && val["tracked_keys"].is_array()) {
                        std::vector<std::string> keys;
                        for (const auto& k : val["tracked_keys"]) {
                            if (k.is_string()) {
                                keys.push_back(k.get<std::string>());
                            }
                        }
                        if (!keys.empty()) {
                            fileTrackedKeys_[rel] = std::move(keys);
                        }
                    }
                }
            }
        }

        CLogger::Info("ServerConfigSync: loaded rules: default={} listed={}",
            static_cast<int>(defaultMode_), fileModes_.size());
    } catch (const std::exception& e) {
        CLogger::Error("ServerConfigSync::loadRules exception: {}", e.what());
    }
}

ServerConfigMode ServerConfigSync::modeFor(const std::string& relPath) const
{
    auto it = fileModes_.find(relPath);
    if (it != fileModes_.end()) return it->second;
    return defaultMode_;
}

std::vector<std::string> ServerConfigSync::trackedKeysFor(
    const std::string& relPath) const
{
    auto it = fileTrackedKeys_.find(relPath);
    if (it != fileTrackedKeys_.end()) return it->second;
    return {};
}

std::string ServerConfigSync::sourcePathFor(const std::string& relPath) const
{
    if (ruleDir_.empty()) return "";
    fs::path src = fs::u8path(repoRoot_) / "branches" / branchName_
        / "save" / "[save]" / "serverconfig" / relPath;
    return src.u8string();
}

std::vector<ServerConfigEntry> ServerConfigSync::scanServerConfigs()
{
    entries_.clear();
    std::vector<ServerConfigEntry> result;

    try {
        if (!fsu8::exists(savesDir_) || !fsu8::is_directory(savesDir_)) {
            return result;
        }

        // 仓库侧源文件（ruleDir_ 的父目录 = save/[save]/serverconfig；.rule 为
        // 规则目录不算内容）。用于给「目标里尚不存在的文件」补齐 —— PLAN 规格
        // 是「每个存档都同步」，缺失文件也要按规则创建。
        std::vector<std::string> sourceRels;
        {
            const fs::path sourceDir = fs::u8path(ruleDir_).parent_path();
            std::error_code dirEc;
            if (!ruleDir_.empty() && fsu8::is_directory(sourceDir, dirEc)) {
                for (auto it = fs::recursive_directory_iterator(
                         sourceDir, fs::directory_options::skip_permission_denied,
                         dirEc);
                     it != fs::recursive_directory_iterator(); it.increment(dirEc)) {
                    if (dirEc) {
                        dirEc.clear();
                        continue;
                    }
                    if (!it->is_regular_file()) continue;
                    std::string rel = fs::relative(it->path(), sourceDir)
                        .generic_string();
                    if (rel == ".rule" || rel.rfind(".rule/", 0) == 0) continue;
                    sourceRels.push_back(rel);
                }
            }
        }

        for (const auto& worldEntry : fs::directory_iterator(fsu8::path(savesDir_),
            fs::directory_options::skip_permission_denied)) {

            if (!worldEntry.is_directory()) continue;

            std::string worldName = worldEntry.path().filename().u8string();
            fs::path serverConfigDir = worldEntry.path() / "serverconfig";

            std::set<std::string> existing;
            if (fsu8::exists(serverConfigDir) && fsu8::is_directory(serverConfigDir)) {
                for (const auto& configEntry : fs::recursive_directory_iterator(
                    serverConfigDir, fs::directory_options::skip_permission_denied)) {

                    if (!configEntry.is_regular_file()) continue;

                    ServerConfigEntry entry;
                    entry.worldName = worldName;
                    entry.configPath = configEntry.path().u8string();
                    entry.relativePath = fs::relative(configEntry.path(), serverConfigDir)
                        .generic_string();

                    existing.insert(entry.relativePath);
                    result.push_back(entry);
                }
            }

            // 仓库有、目标缺失 -> 生成条目（按规则创建；folder_mode=mode 时
            // incremental_add 也会补缺失文件）
            for (const auto& rel : sourceRels) {
                if (existing.count(rel)) continue;
                ServerConfigEntry entry;
                entry.worldName = worldName;
                entry.configPath = (serverConfigDir / rel).u8string();
                entry.relativePath = rel;
                result.push_back(entry);
            }
        }

        entries_ = result;

        CLogger::Info("ServerConfigSync: scanned {} configs across worlds",
            result.size());
    } catch (const std::exception& e) {
        CLogger::Error("ServerConfigSync::scanServerConfigs exception: {}", e.what());
    }

    return result;
}

bool ServerConfigSync::syncConfig(const ServerConfigEntry& entry,
    NeoCore::CancelToken* cancelToken)
{
    try {
        if (cancelToken && cancelToken->is_cancelled()) return false;

        if (ruleDir_.empty() || !fsu8::exists(ruleDir_)) {
            CLogger::Debug("ServerConfigSync: no rules, skipping {} -> {}",
                entry.worldName, entry.relativePath);
            return true;
        }

        std::string sourcePath = sourcePathFor(entry.relativePath);
        if (!fsu8::exists(sourcePath)) {
            CLogger::Info("ServerConfigSync: no repo version for {} -> {}",
                entry.worldName, entry.relativePath);
            return true;
        }

        if (cancelToken && cancelToken->is_cancelled()) return false;

        std::string remoteContent = readFile(sourcePath);

        ServerConfigMode mode = modeFor(entry.relativePath);
        if (mode == ServerConfigMode::Ignore) {
            ++skipped_;
            CLogger::Debug("ServerConfigSync: ignored: {}", entry.relativePath);
            return true;
        }

        std::string localContent = readFile(entry.configPath);
        if (remoteContent == localContent) {
            ++skipped_;
            CLogger::Debug("ServerConfigSync: identical, skipping: {}",
                entry.relativePath);
            return true;
        }

        bool ok = false;
        if (mode == ServerConfigMode::Partial) {
            ok = syncPartial(entry, remoteContent);
        } else if (mode == ServerConfigMode::Full) {
            // full = 应用本层设置: 遵守 save/[save]/serverconfig 文件夹同步模式
            ok = syncByFolderMode(entry, remoteContent);
        } else {
            // force: 强制覆盖 (与 config 同步逻辑 force 一致)
            ok = syncOverwrite(entry, remoteContent);
        }

        if (ok) {
            ++synced_;
            CLogger::Info("ServerConfigSync: {} '{}' for world {}",
                mode == ServerConfigMode::Partial ? "merged" : "updated",
                entry.relativePath, entry.worldName);
        } else {
            ++failed_;
            CLogger::Warn("ServerConfigSync: sync failed: {} -> {}",
                entry.configPath, entry.relativePath);
        }
        return ok;
    } catch (const std::exception& e) {
        CLogger::Error("ServerConfigSync::syncConfig exception: {}", e.what());
        return false;
    }
}

bool ServerConfigSync::syncByFolderMode(const ServerConfigEntry& entry,
    const std::string& remoteContent)
{
    // full 模式遵守本层文件夹同步模式 (skip/mirror/incremental_add/
    // incremental_overwrite), 语义与 SyncPolicyExecutor 文件夹策略一致
    switch (folderMode_) {
    case ServerConfigFolderMode::Skip:
        ++skipped_;
        CLogger::Debug("ServerConfigSync: folder skip: {}", entry.relativePath);
        return true;
    case ServerConfigFolderMode::IncrementalAdd:
        // 只补缺失: 目标已存在则不动 (无论内容差异)
        if (fsu8::exists(entry.configPath)) {
            ++skipped_;
            CLogger::Debug("ServerConfigSync: incremental_add exists: {}",
                entry.relativePath);
            return true;
        }
        return syncOverwrite(entry, remoteContent);
    case ServerConfigFolderMode::IncrementalOverwrite:
    case ServerConfigFolderMode::Mirror:
    default:
        // 增量覆盖/镜像: 全量写入 (镜像的"清空重写+删多余"由 L3 场景
        // 逐目标文件覆盖天然实现, 源中无对应文件的目标文件不在此循环内)
        return syncOverwrite(entry, remoteContent);
    }
}

bool ServerConfigSync::syncOverwrite(const ServerConfigEntry& entry,
    const std::string& remoteContent)
{
    if (remoteContent.empty() && fsu8::exists(entry.configPath)) {
        CLogger::Info("ServerConfigSync: empty repo version for {}",
            entry.relativePath);
        return true;
    }

    std::error_code ec;
    fs::path backupPath = fsu8::path(entry.configPath + ".backup");
    fs::copy_file(fsu8::path(entry.configPath), backupPath,
        fs::copy_options::overwrite_existing, ec);
    if (ec) {
        CLogger::Warn("ServerConfigSync: cannot create backup for {}",
            entry.relativePath);
    }

    if (writeFile(entry.configPath, remoteContent)) {
        if (fsu8::exists(backupPath)) {
            fs::remove(backupPath, ec);
        }
        return true;
    } else {
        if (fsu8::exists(backupPath)) {
            std::error_code rec;
            fs::copy_file(backupPath, fsu8::path(entry.configPath),
                fs::copy_options::overwrite_existing, rec);
            fs::remove(backupPath, rec);
        }
        return false;
    }
}

bool ServerConfigSync::syncPartial(const ServerConfigEntry& entry,
    const std::string& remoteContent)
{
    std::string sourcePath = sourcePathFor(entry.relativePath);
    std::string localContent = readFile(entry.configPath);

    NeoCore::PluginLoader loader;
    std::string parsersDir = (fs::u8path(
        QCoreApplication::applicationDirPath().toUtf8().toStdString()) / "parsers").u8string();
    if (fsu8::exists(parsersDir)) {
        loader.ScanDirectory(parsersDir);
    }

    NeoCore::IConfigParser* parser = loader.FindParser(sourcePath);
    if (!parser) {
        CLogger::Warn(
            "ServerConfigSync: no parser for '{}', falling back to full overwrite",
            entry.relativePath);
        return syncOverwrite(entry, remoteContent);
    }

    // 与 config 同步逻辑一致: 规则指定 tracked_keys 则按其合并, 否则取全部键
    std::vector<std::string> trackedKeys = trackedKeysFor(entry.relativePath);
    if (trackedKeys.empty()) {
        trackedKeys = parser->list_keys(sourcePath);
    }
    std::string merged = parser->merge_entries(
        sourcePath, trackedKeys, remoteContent, localContent);

    if (merged == localContent) {
        ++skipped_;
        CLogger::Debug("ServerConfigSync: partial merge identical: {}",
            entry.relativePath);
        return true;
    }

    return writeFile(entry.configPath, merged);
}

bool ServerConfigSync::syncAll(NeoCore::CancelToken* cancelToken)
{
    bool allOk = true;

    if (entries_.empty()) {
        entries_ = scanServerConfigs();
    }

    for (const auto& entry : entries_) {
        if (cancelToken && cancelToken->is_cancelled()) return false;

        if (!syncConfig(entry, cancelToken)) {
            allOk = false;
            CLogger::Warn("ServerConfigSync: sync failed for {} in world {}",
                entry.relativePath, entry.worldName);
        }
    }

    return allOk;
}

std::string ServerConfigSync::readFile(const std::string& filepath) const
{
    try {
        QFile f(QString::fromStdString(filepath));
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            return "";
        }
        QByteArray data = f.readAll();
        f.close();
        return data.toStdString();
    } catch (const std::exception& e) {
        CLogger::Error("ServerConfigSync::readFile exception: {}", e.what());
        return "";
    }
}

bool ServerConfigSync::writeFile(const std::string& filepath,
    const std::string& content) const
{
    try {
        fs::create_directories(fs::u8path(filepath).parent_path());

        QFile f(QString::fromStdString(filepath));
        if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            CLogger::Error("ServerConfigSync: cannot open file for writing: {}", filepath);
            return false;
        }
        f.write(content.c_str(), static_cast<qint64>(content.size()));
        f.close();
        return true;
    } catch (const std::exception& e) {
        CLogger::Error("ServerConfigSync::writeFile exception: {}", e.what());
        return false;
    }
}

} // namespace NeoBuild
