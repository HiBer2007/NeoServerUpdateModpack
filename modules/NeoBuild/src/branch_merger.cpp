#include "branch_merger.h"
#include <logger.h>
#include <workspace_manager.h>
#include <path_utf8.h>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <QFile>
#include <QDir>

namespace NeoBuild {

namespace fs = std::filesystem;

BranchMerger::BranchMerger() = default;

NeoWorkspace::BranchManifest BranchMerger::loadManifest(const std::string& dir)
{
    std::string path = dir + "/branch_manifest.json";
    std::ifstream f(fsu8::path(path));
    if (!f.is_open()) return {};
    try {
        auto j = nlohmann::json::parse(f);
        return NeoWorkspace::BranchManifest::fromJson(j);
    } catch (...) {}
    return {};
}

void BranchMerger::saveManifest(const std::string& dir,
    const NeoWorkspace::BranchManifest& manifest)
{
    std::string path = dir + "/branch_manifest.json";
    std::ofstream f(fsu8::path(path));
    f << manifest.toJson().dump(2) << std::endl;
}

MergeResult BranchMerger::merge(const std::vector<BranchLayer>& layers,
    const std::string& outputDir, bool overwriteChild,
    NeoCore::CancelToken* cancelToken)
{
    MergeResult result;
    if (layers.empty()) {
        result.success = false;
        result.message = "No branch layers to merge";
        return result;
    }

    try {
        std::error_code ec;
        fs::create_directories(fsu8::path(outputDir), ec);

        for (size_t i = 0; i < layers.size(); ++i) {
            if (cancelToken && cancelToken->is_cancelled()) {
                result.success = false;
                result.message = "Merge cancelled";
                return result;
            }
            const auto& layer = layers[i];
            CLogger::Info("BranchMerger: layer {} ({})", i, layer.name);
            bool isRoot = (i == layers.size() - 1);
            copyDirectoryWithManifest(layer.baseDir, outputDir,
                layer.overridesDir, layer.manifest,
                isRoot, result.mergedFiles,
                result.overriddenFiles, result.deletedFiles, cancelToken);
        }

        result.success = true;
        result.message = "Merged " + std::to_string(result.mergedFiles.size()) +
            " added, " + std::to_string(result.overriddenFiles.size()) +
            " overridden, " + std::to_string(result.deletedFiles.size()) + " deleted";
        CLogger::Info("BranchMerger: {}", result.message);
    } catch (const std::exception& e) {
        result.success = false;
        result.message = std::string("Merge exception: ") + e.what();
    }
    return result;
}

MergeResult BranchMerger::mergeDirectories(const std::string& parentDir,
    const std::string& childDir, const std::string& outputDir,
    const std::string& manifestPath, NeoCore::CancelToken* cancelToken)
{
    MergeResult result;
    try {
        std::error_code ec;
        fs::create_directories(fsu8::path(outputDir), ec);

        std::string overridesDir = childDir + "/.overrides";
        auto manifest = loadManifest(childDir);

        if (fsu8::exists(parentDir) && fsu8::is_directory(parentDir)) {
            copyDirectoryWithManifest(parentDir, outputDir, "",
                {}, false, result.mergedFiles,
                result.overriddenFiles, result.deletedFiles, cancelToken);
        }

        if (cancelToken && cancelToken->is_cancelled()) {
            result.success = false;
            result.message = "Merge cancelled";
            return result;
        }

        if (fsu8::exists(childDir) && fsu8::is_directory(childDir)) {
            std::vector<std::string> copied;
            copyDirectoryWithManifest(childDir, outputDir,
                overridesDir, manifest, true,
                copied, result.overriddenFiles,
                result.deletedFiles, cancelToken);
            for (auto& f : copied)
                if (std::find(result.mergedFiles.begin(), result.mergedFiles.end(), f) == result.mergedFiles.end())
                    result.mergedFiles.push_back(f);
        }

        result.success = true;
        result.message = "Merged " + std::to_string(result.mergedFiles.size()) +
            " files, " + std::to_string(result.overriddenFiles.size()) + " overridden";
    } catch (const std::exception& e) {
        result.success = false;
        result.message = std::string("Merge exception: ") + e.what();
    }
    return result;
}

bool BranchMerger::copyFileSilent(const std::string& src, const std::string& dst, bool overwrite)
{
    try {
        fs::copy_options opts = overwrite
            ? fs::copy_options::overwrite_existing : fs::copy_options::none;
        std::error_code ec;
        fs::copy_file(fsu8::path(src), fsu8::path(dst), opts, ec);
        if (ec) {
            CLogger::Warn("BranchMerger: copy failed {} -> {}: {}", src, dst, ec.message());
            return false;
        }
        QFile::setPermissions(QString::fromStdString(dst),
            QFileDevice::ReadOwner | QFileDevice::WriteOwner |
            QFileDevice::ReadGroup | QFileDevice::ReadOther);
        return true;
    } catch (const std::exception& e) {
        CLogger::Error("BranchMerger::copyFileSilent: {}", e.what());
        return false;
    }
}

void BranchMerger::copyDirectoryWithManifest(const std::string& srcDir,
    const std::string& dstDir, const std::string& overridesDir,
    const NeoWorkspace::BranchManifest& manifest,
    bool isRoot, std::vector<std::string>& copiedFiles,
    std::vector<std::string>& overridden,
    std::vector<std::string>& deletedFiles,
    NeoCore::CancelToken* cancelToken)
{
    std::error_code ec;
    fs::create_directories(fsu8::path(dstDir), ec);

    for (const auto& entry : fs::recursive_directory_iterator(fsu8::path(srcDir),
        fs::directory_options::skip_permission_denied)) {
        if (cancelToken && cancelToken->is_cancelled()) return;
        if (!entry.is_regular_file()) continue;

        fs::path rel = fs::relative(entry.path(), srcDir);
        std::string relStr = rel.generic_string();

        if (entry.path().filename() == "branch_manifest.json") continue;
        if (relStr.find(".overrides/") == 0) continue;

        auto it = manifest.markers.find(relStr);
        NeoWorkspace::FileMarker marker = (it != manifest.markers.end())
            ? it->second : NeoWorkspace::FileMarker::None;

        fs::path dst = fsu8::path(dstDir) / fsu8::path(relStr);

        if (marker == NeoWorkspace::FileMarker::Delete) {
            if (fsu8::exists(dst)) {
                fs::remove(dst, ec);
                deletedFiles.push_back(relStr);
            }
            continue;
        }

        std::string srcPath;
        if (marker == NeoWorkspace::FileMarker::Override &&
            !overridesDir.empty() && fsu8::exists(overridesDir)) {
            srcPath = overridesDir + "/" + relStr;
            if (!fsu8::exists(srcPath)) srcPath = entry.path().u8string();
        } else {
            srcPath = entry.path().u8string();
        }

        fs::create_directories(dst.parent_path(), ec);
        bool existed = fsu8::exists(dst);
        bool forceOver = (marker == NeoWorkspace::FileMarker::Override)
            || (isRoot && existed);

        if (copyFileSilent(srcPath, dst.u8string(), forceOver)) {
            if (existed) overridden.push_back(relStr);
            else copiedFiles.push_back(relStr);
        }
    }
}

} // namespace NeoBuild
