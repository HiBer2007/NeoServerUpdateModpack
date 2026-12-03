#include <path_utf8.h>
#include "cli_dispatcher.h"
#include "cli_output.h"

#include <logger.h>
#include <error_codes.h>
#include <PluginLoader.h>
#include <IConfigParser.h>
#include <IModpackExporter.h>

#include <workspace_manager.h>
#include <repo_urls.h>
#include <ssh_key.h>
#include <git_operations.h>
#include <history_store.h>

#include <build_engine.h>
#include <modpack_exporter.h>
#include <serverconfig_sync.h>
#include <pointer_downloader.h>
#include <parallel_downloader.h>
#include <IPluginPointer.h>
#include <platform_api.h>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <algorithm>
#include <functional>
#include <regex>
#include <unordered_set>
#include <cctype>
#include <QDateTime>
#include <cstdlib>
#include <csignal>
#include <thread>
#include <chrono>

#include <QProcess>
#include <QElapsedTimer>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QString>
#include <QSysInfo>
#include <QUrl>
#include <QCoreApplication>
#include <QCryptographicHash>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

/// 当前进程 exe 所在目录（宽字符 API + UTF-8），供 MCLHR 共享仓定位。
static std::string toolExeDir()
{
#ifdef _WIN32
    wchar_t wbuf[4096] = {};
    const DWORD n = GetModuleFileNameW(nullptr, wbuf, 4096);
    if (n == 0) return std::string(".");
    const int len = WideCharToMultiByte(CP_UTF8, 0, wbuf, static_cast<int>(n),
        nullptr, 0, nullptr, nullptr);
    std::string utf8(len > 0 ? static_cast<size_t>(len) : 0, '\0');
    if (len > 0) {
        WideCharToMultiByte(CP_UTF8, 0, wbuf, static_cast<int>(n),
            utf8.data(), len, nullptr, nullptr);
    }
    return fs::u8path(utf8).parent_path().u8string();
#else
    return std::string(".");
#endif
}

/// 计算单文件 SHA-256（十六进制小写）；失败返回空串。
inline bool pathExists(const std::string& value) { std::error_code ec; return fs::exists(fs::u8path(value), ec); }
inline bool pathExists(const char* value) { return pathExists(std::string(value)); }
inline bool pathExists(const fs::path& value) { std::error_code ec; return fs::exists(value, ec); }
inline bool pathIsDir(const std::string& value) { std::error_code ec; return fs::is_directory(fs::u8path(value), ec); }
inline bool pathIsDir(const fs::path& value) { std::error_code ec; return fs::is_directory(value, ec); }

std::string sha256HexOfFile(const fs::path& path)
{
    QFile file(QString::fromStdString(path.u8string()));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) {
        return {};
    }
    return hash.result().toHex().toStdString();
}

/// MCLHR 兼容层（用户裁定 2026-11-17）：
/// 把实例 mods/ 下的 jar 收进共享内容仓 <exe>/stores/mods（按 SHA-256 命名），
/// 再用硬链接把实例中的文件指向仓内文件：
///   - 同一 jar 被多个分支/实例使用时只占一份磁盘空间；
///   - 仓目录作为 MCLHR 的 store，可被 `mclhr mc mods sync` 直接物化/聚合；
///   - 同时写 <实例>/.mclhr/mods.json，声明 store 来源与链接模式。
std::string stagingPathOf(const NeoCore::BuildTarget& target)
{
    if (!target.staging_dir.empty()) return target.staging_dir;
    return (fsu8::path(target.cache_dir).parent_path()
        / "staging" / fsu8::path(target.branch)).u8string();
}

struct StagingCleanup {
    std::string dir;
    ~StagingCleanup()
    {
        if (dir.empty()) return;
        std::error_code ec;
        fs::remove_all(fsu8::path(dir), ec);
    }
};
void applyMclhrStore(const std::string& outputDir)
{
    fs::path out = fs::u8path(outputDir);
    fs::path mods = out / "mods";
    if (!pathIsDir(mods)) {
        return;
    }
    fs::path store = fs::u8path(toolExeDir()) / "stores" / "mods";
    std::error_code ec;
    fs::create_directories(store, ec);
    if (ec) {
        NeoCLI::CliOutput::warning("[mclhr] cannot create store: " + ec.message());
        return;
    }

    int linked = 0;
    int copied = 0;
    int skipped = 0;
    std::unordered_set<std::string> expectedStoreNames;
    for (auto it = fs::recursive_directory_iterator(mods);
         it != fs::recursive_directory_iterator(); ++it) {
        if (!it->is_regular_file()) {
            continue;
        }
        const fs::path source = it->path();
        if (source.extension() != ".jar") {
            continue;
        }
        const std::string sha = sha256HexOfFile(source);
        if (sha.size() != 64) {
            ++skipped;
            continue;
        }
        const std::string storedName =
            source.stem().u8string() + "_" + sha.substr(0, 16) + ".jar";
        expectedStoreNames.insert(storedName);
        const fs::path stored = store / fs::u8path(storedName);
        if (!fs::is_regular_file(stored)) {
            std::error_code copyEc;
            fs::copy_file(fsu8::path(source), fsu8::path(stored), fs::copy_options::overwrite_existing, copyEc);
            if (copyEc) {
                ++skipped;
                continue;
            }
            ++copied;
        }
        bool linkedNow = false;
#ifdef _WIN32
        fs::remove(source, ec);
        if (CreateHardLinkW(source.wstring().c_str(), stored.wstring().c_str(), nullptr)) {
            linkedNow = true;
        }
#endif
        if (!linkedNow) {
            std::error_code fallbackEc;
            fs::copy_file(fsu8::path(stored), fsu8::path(source), fs::copy_options::overwrite_existing, fallbackEc);
        }
        ++linked;
    }

    fs::path catalogDir = out / ".mclhr";
    fs::create_directories(catalogDir, ec);
    if (!ec) {
        json catalog;
        catalog["schema"] = 1;
        catalog["generatedBy"] = "nsum";
        catalog["sources"] = json::array({
            {{"path", store.u8string()}, {"mode", "link"}, {"priority", 100}}
        });
        std::ofstream file(catalogDir / "mods.json", std::ios::binary);
        if (file.is_open()) {
            file << catalog.dump(2);
        }
    }

    int pruned = 0;
    std::error_code pruneEc;
    for (auto it = fs::directory_iterator(store, pruneEc);
         !pruneEc && it != fs::directory_iterator(); it.increment(pruneEc)) {
        if (!it->is_regular_file()) continue;
        const std::string storeName = it->path().filename().u8string();
        if (storeName.size() < 4
            || storeName.compare(storeName.size() - 4, 4, ".jar") != 0) {
            continue;
        }
        if (expectedStoreNames.count(storeName)) continue;
        std::error_code removeEc;
        fs::remove(it->path(), removeEc);
        if (!removeEc) ++pruned;
    }

    NeoCLI::CliOutput::info("[mclhr] mods store: " + store.u8string());
    NeoCLI::CliOutput::info("[mclhr] jars linked=" + std::to_string(linked)
        + " copied-to-store=" + std::to_string(copied)
        + " skipped=" + std::to_string(skipped)
        + " pruned-stale=" + std::to_string(pruned));
}

} // namespace


namespace NeoCLI {

static CliDispatcher* g_activeDispatcher = nullptr;

static void signalHandler(int signum)
{
    if (g_activeDispatcher) {
        g_activeDispatcher->cancel();
    }
    if (signum == SIGINT) {
        std::signal(SIGINT, signalHandler);
    }
}

static std::string slugifyRepo(const std::string& url)
{
    std::string s = url;
    for (auto& c : s) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-' && c != '_') {
            c = '_';
        }
    }
    if (s.size() > 64) {
        s = s.substr(0, 64);
    }
    return s;
}

// IBuildProgress 的 CLI 适配器：进度/日志输出到终端，取消走 CancelToken。
class CliBuildProgress : public NeoCore::IBuildProgress {
public:
    explicit CliBuildProgress(NeoCore::CancelToken* token)
        : token_(token)
    {
    }

    void set_main_stage(const std::string& stage) override { stage_ = stage; }
    void set_main_progress(int percent) override
    {
        CliOutput::progress(percent, stage_ + ": " + message_);
    }
    void set_main_message(const std::string& message) override { message_ = message; }

    int add_sub_bar(const std::string& label) override
    {
        (void)label;
        return ++nextHandle_;
    }
    void remove_sub_bar(int handle) override { (void)handle; }
    void set_sub_progress(int handle, int percent) override
    {
        (void)handle;
        (void)percent;
    }
    void set_sub_info(int handle, const std::string& info) override
    {
        (void)handle;
        (void)info;
    }

    void log(const std::string& line) override { CliOutput::info(line); }
    bool is_cancelled() const override { return token_ && token_->is_cancelled(); }

private:
    NeoCore::CancelToken* token_;
    std::string stage_;
    std::string message_;
    int nextHandle_ = 0;
};

static std::string exeDir()
{
#ifdef _WIN32
    wchar_t wbuf[4096] = {};
    const DWORD n = GetModuleFileNameW(nullptr, wbuf, 4096);
    if (n == 0) return std::string(".");
    const int len = WideCharToMultiByte(CP_UTF8, 0, wbuf, static_cast<int>(n),
        nullptr, 0, nullptr, nullptr);
    std::string utf8(len > 0 ? static_cast<size_t>(len) : 0, '\0');
    if (len > 0) {
        WideCharToMultiByte(CP_UTF8, 0, wbuf, static_cast<int>(n),
            utf8.data(), len, nullptr, nullptr);
    }
    return fs::u8path(utf8).parent_path().u8string();
#else
    char buf[4096] = {};
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf));
    if (n > 0) return fs::u8path(std::string(buf, n)).parent_path().u8string();
    return std::string(".");
#endif
}

static QString installedGitVersion(const QString& gitExe)
{
    if (gitExe.isEmpty() || !QFileInfo::exists(gitExe)) return {};
    QProcess p;
    p.start(gitExe, {"--version"});
    if (!p.waitForFinished(8000)) return {};
    if (p.exitCode() != 0) return {};
    return QString::fromUtf8(p.readAllStandardOutput()).trimmed();
}

// MinGit ships mingw64/bin/git.exe and cmd/git.exe (no top-level bin/);
// PortableGit ships bin/git.exe. Return the first runnable one.
static QString findRunnableGit(const QString& gitDir)
{
    const QStringList candidates = {
        QDir(gitDir).absoluteFilePath("bin/git.exe"),
        QDir(gitDir).absoluteFilePath("mingw64/bin/git.exe"),
        QDir(gitDir).absoluteFilePath("ucrt64/bin/git.exe"),
        QDir(gitDir).absoluteFilePath("cmd/git.exe"),
    };
    for (const auto& c : candidates) {
        if (!installedGitVersion(c).isEmpty()) return c;
    }
    return {};
}

// Mirrors NeoInstaller::ProgressPage::writeInstallConfig format.
static bool writeGitInstallConfigFile(const std::string& confPath,
    const std::string& installRoot, const std::string& gitExe)
{
    std::ofstream c(fsu8::path(confPath));
    if (!c) return false;
    c << "# NeoServer Install Configuration\n";
    c << "install_path=" << installRoot << "\n";
    c << "install_editor=false\n";
    c << "use_system_git=false\n";
    c << "git_path=" << gitExe << "\n";
    c.close();
    return true;
}

// Layout detection mirrors the Installer: the installed layout puts the exe
// directly at the install root (exeDir == installPath, install.conf beside it),
// while the dev/deploy layout puts the exe in build/deploy with the root at
// exeDir/.. (build). tools/git or an existing install.conf beside the exe
// marks the installed layout.
struct GitInstallLayout {
    QString installRoot;
    std::vector<QString> confPaths;
};

static GitInstallLayout detectGitInstallLayout(const QString& exeDir)
{
    GitInstallLayout l;
    QString dir = QDir::cleanPath(exeDir);
    bool installedLayout =
        QFileInfo::exists(dir + "/tools/git") ||
        QFileInfo::exists(dir + "/install.conf");
    if (installedLayout) {
        l.installRoot = dir;
        l.confPaths = { dir + "/install.conf" };
    } else {
        l.installRoot = QDir::cleanPath(QDir(dir).absoluteFilePath(".."));
        l.confPaths = { l.installRoot + "/install.conf" };
    }
    return l;
}

// Writes install.conf to the layout's true install root only (one file,
// matching the Installer). Returns the paths actually written.
static std::vector<std::string> writeGitInstallConfFiles(
    const std::vector<QString>& confPaths,
    const std::string& installRoot, const std::string& gitExe)
{
    std::vector<std::string> out;
    for (const auto& p : confPaths) {
        std::string s = QDir::toNativeSeparators(p).toStdString();
        if (writeGitInstallConfigFile(s, installRoot, gitExe)) out.push_back(s);
    }
    return out;
}

static void fillExportMetadata(NeoCore::ExportMetadata& meta,
    const std::string& wsJson)
{
    if (wsJson.empty()) return;
    NeoWorkspace::WorkspaceManager wm;
    if (!wm.loadFromFile(wsJson)) return;
    meta.name = wm.workspaceName();
    meta.game_version = wm.minecraftVersion();
    meta.modloader = wm.modloader();
    meta.modloader_version = wm.modloaderVersion();
}

static std::string branchTypeOf(const std::string& wsJson, const std::string& branchName)
{
    if (wsJson.empty()) return "universal";
    NeoWorkspace::WorkspaceManager wm;
    if (!wm.loadFromFile(wsJson)) return "universal";
    for (const auto& b : wm.branches()) {
        if (b.name == branchName) {
            return b.type.empty() ? "universal" : b.type;
        }
    }
    return "universal";
}

static std::string branchCoreOf(const std::string& wsJson, const std::string& branchName)
{
    if (wsJson.empty()) return "";
    NeoWorkspace::WorkspaceManager wm;
    if (!wm.loadFromFile(wsJson)) return "";
    for (const auto& b : wm.branches()) {
        if (b.name == branchName) {
            return b.core;
        }
    }
    return "";
}

static std::string defaultBranchOf(const std::string& wsJson)
{
    if (wsJson.empty()) return "main";
    try {
        std::ifstream f(fsu8::path(wsJson));
        if (!f.is_open()) return "main";
        nlohmann::json j;
        f >> j;
        if (j.contains("git") && j["git"].is_object()) {
            return j["git"].value("default_branch", "main");
        }
    } catch (...) {
    }
    return "main";
}

static std::string workspaceRemoteOf(const std::string& wsJson)
{
    if (wsJson.empty()) return {};
    try {
        std::ifstream f(fsu8::path(wsJson));
        if (!f.is_open()) return {};
        nlohmann::json j;
        f >> j;
        if (j.contains("git") && j["git"].is_object()) {
            return j["git"].value("remote", "");
        }
    } catch (...) {
    }
    return {};
}

static std::string repoUrlsOf(const std::string& wsJson, const std::string& primary)
{
    std::vector<NeoWorkspace::RepoUrl> urls;
    if (!wsJson.empty()) {
        try {
            std::ifstream f(fsu8::path(wsJson));
            if (f.is_open()) {
                nlohmann::json j;
                f >> j;
                urls = NeoWorkspace::workspaceRepoUrls(j);
            }
        } catch (...) {
        }
    }
    if (urls.empty()) urls = NeoWorkspace::inferRepoUrls(primary);
    return NeoWorkspace::repoUrlsJson(urls).dump();
}
static std::string gitHeadOf(const std::string& workDir, const std::string& gitPath)
{
    QProcess ps;
    ps.setWorkingDirectory(QString::fromStdString(workDir));
    ps.start(QString::fromStdString(gitPath), {"rev-parse", "HEAD"});
    if (!ps.waitForFinished(15000)) {
        ps.kill();
        return "";
    }
    return QString::fromUtf8(ps.readAllStandardOutput()).trimmed().toStdString();
}
CliDispatcher::CliDispatcher()
{
    auto prev = std::signal(SIGINT, signalHandler);
    if (prev == SIG_IGN) {
        std::signal(SIGINT, SIG_IGN);
    }
}

int CliDispatcher::dispatch(const CliCommand& cmd)
{
    g_activeDispatcher = this;

    cancelToken_.reset();
    CliOutput::setQuiet(cmd.silent);
    CliOutput::setVerbose(cmd.verbose);
    CliOutput::setJsonMode(cmd.json);

    if (cmd.category == CliCategory::Help) {
        ArgParser().printHelp();
        g_activeDispatcher = nullptr;
        return 0;
    }
    if (cmd.category == CliCategory::Version) {
        ArgParser().printVersion();
        g_activeDispatcher = nullptr;
        return 0;
    }
    if (cmd.help) {
        ArgParser().printHelp(cmd.category);
        g_activeDispatcher = nullptr;
        return 0;
    }

    CLogger::Init("builder.log", "builder");

    int ret = 2;
    if (cmd.category == CliCategory::Info) {
        ret = dispatchInfo(cmd);
    } else if (cmd.category == CliCategory::Flow) {
        ret = dispatchFlow(cmd);
    } else if (cmd.category == CliCategory::Exec) {
        ret = dispatchExec(cmd);
    } else {
        CliOutput::error("Unknown command: '" + cmd.error
            + "'. Use --help for usage.");
    }

    g_activeDispatcher = nullptr;
    return ret;
}

int CliDispatcher::dispatchInfo(const CliCommand& cmd)
{
    if (cmd.verb == "version")      return cmdInfoVersion(cmd);
    if (cmd.verb == "system")       return cmdInfoSystem(cmd);
    if (cmd.verb == "git")          return cmdInfoGit(cmd);
    if (cmd.verb == "git-branches") return cmdListBranches(cmd);
    if (cmd.verb == "modpacks")     return cmdListModpacks(cmd);
    if (cmd.verb == "status")       return cmdStatus(cmd);
    if (cmd.verb == "workspace")    return cmdInfoWorkspace(cmd);
    if (cmd.verb == "preview")      return cmdInfoPreview(cmd);
    if (cmd.verb == "plugins")      return cmdInfoPlugins(cmd);
    if (cmd.verb == "exporters")    return cmdInfoExporters(cmd);
    if (cmd.verb == "pointers")     return cmdInfoPointers(cmd);
    if (cmd.verb == "history")      return cmdInfoHistory(cmd);
    if (cmd.verb == "debug")        return cmdInfoDebug(cmd);
    return notImplemented(cmd);
}

int CliDispatcher::dispatchFlow(const CliCommand& cmd)
{
    if (cmd.verb == "console") return cmdFlowConsole(cmd);
    return notImplemented(cmd);
}

int CliDispatcher::dispatchExec(const CliCommand& cmd)
{
    repoPreference_ = cmd.get("repo-preference");
    if (repoPreference_.empty()) {
        const char* env = std::getenv("NSUM_REPO_PREFERENCE");
        repoPreference_ = env ? env : "auto";
    }
    if (cmd.has("repo-timeout")) {
        const int seconds = std::atoi(cmd.get("repo-timeout").c_str());
        if (seconds > 0) {
            repoProbeTimeoutMs_ = seconds * 1000;
            repoCloneTimeoutMs_ = seconds * 1000;
        }
    }
    if (cmd.verb == "build")              return cmdBuild(cmd);
    if (cmd.verb == "export")             return cmdExport(cmd);
    if (cmd.verb == "sync-serverconfig")  return cmdSyncServerConfig(cmd);
    if (cmd.verb == "verify-repo")         return cmdVerifyRepo(cmd);
    if (cmd.verb == "resolve-pointer")     return cmdResolvePointer(cmd);
    if (cmd.verb == "crash-test")         return cmdCrashTest(cmd);
    if (cmd.verb == "git-update")         return cmdGitUpdate(cmd);
    if (cmd.verb == "repo-trust")         return cmdRepoTrust(cmd);
    if (cmd.verb == "repo-trust-check")   return cmdRepoTrustCheck(cmd);
    if (cmd.verb == "repo-remotes")       return cmdRepoRemotes(cmd);
    if (cmd.verb == "git-ssh-key")        return cmdGitSshKey(cmd);
    return notImplemented(cmd);
}

void CliDispatcher::setGitConfig(const std::string& gitPath, bool useSystemGit)
{
    gitPath_ = gitPath;
    useSystemGit_ = useSystemGit;
}

int CliDispatcher::cmdCrashTest(const CliCommand& cmd)
{
    if (cmd.json) {
        CliOutput::jsonBlock({
            {"category", "exec"},
            {"command", "crash-test"},
            {"data", {
                {"message", "Crashing in 3 seconds to generate a crash report"},
                {"note", "Crash report will be written under the crash-report directory"}
            }}
        });
    }
    CLogger::Warn("CRASH TEST: 3...");
    std::this_thread::sleep_for(std::chrono::seconds(1));
    CLogger::Warn("CRASH TEST: 2...");
    std::this_thread::sleep_for(std::chrono::seconds(1));
    CLogger::Warn("CRASH TEST: 1...");
    std::this_thread::sleep_for(std::chrono::seconds(1));
    CLogger::Error("CRASH TEST: BOOM!");
    {
        volatile int* nullPtr = nullptr;
        *nullPtr = 0;
    }
    return 0;
}

int CliDispatcher::cmdGitUpdate(const CliCommand& cmd)
{
#ifndef _WIN32
    CliOutput::error("git-update is only available on Windows. Install git with your package manager.");
    return 1;
#endif
    // 这条命令的语义就是「安装/更新内置 Git」：即使当前是系统 Git 模式也执行，
    // 安装完成后 install.conf 会写成 use_system_git=false，下次启动即用内置 Git。
    if (useSystemGit_) {
        CliOutput::info("当前使用系统 Git；本命令将安装内置 Git 并在 install.conf 中切换为内置。");
    }

    CliOutput::title("Install Git");

    QString exeDirQ = QString::fromStdString(exeDir());
    GitInstallLayout layout = detectGitInstallLayout(exeDirQ);
    QString installRoot = layout.installRoot;
    QString gitDir = QDir(installRoot).absoluteFilePath("tools/git");
    QDir().mkpath(gitDir);
    QString gitExe = findRunnableGit(gitDir);
    QString currentVer = gitExe.isEmpty() ? QString() : installedGitVersion(gitExe);

    std::string installRootStr = QDir::toNativeSeparators(installRoot).toStdString();
    std::string gitExeStr = gitExe.isEmpty()
        ? "" : QDir::toNativeSeparators(gitExe).toStdString();

    // 内置 Git 自动更新：查询 GitHub 最新 MinGit 版本，与已安装版本比较。
    QString latestTag;
    QString latestUrl;
    {
        QProcess ps;
        ps.start("powershell", {"-NoProfile", "-Command",
            "[Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12;"
            "$r=Invoke-RestMethod -Uri 'https://api.github.com/repos/git-for-windows/git/releases/latest';"
            "$u='';foreach($a in $r.assets){if($a.name -like '*MinGit*64-bit*.zip'){$u=$a.browser_download_url;break}};"
            "Write-Output ($r.tag_name + '|' + $u)"});
        ps.waitForFinished(30000);
        QString out = QString::fromUtf8(ps.readAllStandardOutput()).trimmed();
        int bar = out.indexOf('|');
        if (bar > 0) {
            latestTag = out.left(bar).trimmed();
            latestUrl = out.mid(bar + 1).trimmed();
        }
    }
    const bool force = cmd.get("force") == "true" || cmd.get("force") == "1";
    QString latestBare = latestTag;
    if (latestBare.startsWith("v") || latestBare.startsWith("V")) {
        latestBare = latestBare.mid(1);
    }
    const bool hasUpdate = !currentVer.isEmpty() && !latestBare.isEmpty()
        && !currentVer.contains(latestBare);
    if (!currentVer.isEmpty() && !force && (latestTag.isEmpty() || !hasUpdate)) {
        CliOutput::info("Bundled Git already present: " + currentVer.toStdString());
        if (!latestTag.isEmpty()) {
            CliOutput::info("Latest available: " + latestTag.toStdString());
        }

        std::vector<std::string> confPaths = writeGitInstallConfFiles(layout.confPaths, installRootStr, gitExeStr);

        if (cmd.json) {
            nlohmann::json conf = nlohmann::json::array();
            for (auto& p : confPaths) conf.push_back(p);
            CliOutput::jsonBlock({
                {"category", "exec"},
                {"command", "git-update"},
                {"data", {
                    {"installed", true},
                    {"already_installed", true},
                    {"updated", false},
                    {"use_system_git", false},
                    {"install_root", installRootStr},
                    {"git_path", gitExeStr},
                    {"git_version", currentVer.toStdString()},
                    {"latest_version", latestTag.toStdString()},
                    {"install_conf", conf}
                }}
            });
        } else {
            CliOutput::success("Git is ready at " + gitExeStr);
            CliOutput::info("Version: " + currentVer.toStdString());
            CliOutput::info("Install config written: install.conf");
        }
        return 0;
    }

    // 覆盖安装前先备份旧目录，失败可回滚。
    QString backupDir;
    if (QDir(gitDir).exists() && !QDir(gitDir).isEmpty()) {
        backupDir = gitDir + ".bak-"
            + QDateTime::currentDateTime().toString("yyyyMMddHHmmss");
        QDir().rename(gitDir, backupDir);
        QDir().mkpath(gitDir);
    }

    if (currentVer.isEmpty()) {
        CliOutput::info("Installing bundled Git to " + gitDir.toStdString());
    } else {
        CliOutput::info("Updating bundled Git " + currentVer.toStdString()
            + " -> " + latestTag.toStdString());
    }

    QProcess ps;
    if (latestUrl.isEmpty()) {
        ps.start("powershell", {"-NoProfile", "-Command",
            "[Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12;"
            "$r=Invoke-RestMethod -Uri 'https://api.github.com/repos/git-for-windows/git/releases/latest';"
            "foreach($a in $r.assets){if($a.name -like '*MinGit*64-bit*.zip'){"
            "Write-Output $a.browser_download_url;break}}"});
        ps.waitForFinished(30000);
        latestUrl = QString::fromUtf8(ps.readAllStandardOutput()).trimmed();
    }
    QString url = latestUrl;
    if (url.isEmpty() || !url.startsWith("http")) {
        CliOutput::error("Failed to get Git URL");
        return 1;
    }

    QString zip = QDir::tempPath() + "/neo_git_install.zip";
    QFile::remove(zip);

    // 下载链：GitHub 官方 → 清华 TUNA 镜像 → 南大镜像 → PowerShell。
    // 国内网络访问 GitHub Release 资产经常极慢或挂起，镜像可显著改善。
    const QString fileName = url.section('/', -1);
    QStringList urls = { url };
    if (!fileName.isEmpty()) {
        urls << "https://mirrors.tuna.tsinghua.edu.cn/github-release/git-for-windows/git/LatestRelease/" + fileName;
        urls << "https://mirror.nju.edu.cn/github-release/git-for-windows/git/LatestRelease/" + fileName;
    }

    auto tryCurl = [](const QString& link, const QString& dest) -> bool {
        QProcess dl;
        dl.start("curl.exe", {"--ssl-no-revoke", "-L", "--retry", "2", "--max-time", "1800",
                              "-o", dest, link});
        if (!dl.waitForFinished(1860000)) { dl.kill(); return false; }
        return dl.exitCode() == 0 && QFileInfo::exists(dest) && QFileInfo(dest).size() > 0;
    };
    auto tryPowerShell = [](const QString& link, const QString& dest) -> bool {
        QProcess dl;
        dl.start("powershell", {"-NoProfile", "-Command",
            "[Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12;"
            "Invoke-WebRequest -UseBasicParsing -Uri '" + link + "' -OutFile '" + dest + "'"});
        if (!dl.waitForFinished(900000)) { dl.kill(); return false; }
        return dl.exitCode() == 0 && QFileInfo::exists(dest) && QFileInfo(dest).size() > 0;
    };

    auto tryParallel = [](const QString& link, const QString& dest) -> bool {
        NeoCore::ParallelDownloadOptions options =
            NeoCore::ParallelDownloadOptions::fromEnvironment();
        if (options.threads <= 1) return false;
        NeoCore::ParallelDownloadResult r = NeoCore::ParallelDownloader::download(
            QUrl(link), dest, options,
            [](qint64 received, qint64 total) {
                if (total <= 0) return;
                static int lastPercent = -1;
                const int percent = static_cast<int>(received * 100 / total);
                if (percent != lastPercent && percent % 10 == 0) {
                    lastPercent = percent;
                    CliOutput::info("  " + std::to_string(percent) + "%");
                }
            });
        if (r.success) {
            CliOutput::info("Multi-thread download complete ("
                + std::to_string(r.threadsUsed) + " threads)");
            return true;
        }
        if (!r.message.isEmpty())
            CliOutput::info("Parallel download skipped: " + r.message.toStdString());
        QFile::remove(dest);
        return false;
    };

    bool downloaded = false;
    for (const auto& link : urls) {
        CliOutput::info("Downloading " + link.toStdString());
        QFile::remove(zip);
        if (tryParallel(link, zip)) { downloaded = true; break; }
        if (tryCurl(link, zip)) { downloaded = true; break; }
        CliOutput::warning("curl 下载失败，尝试下一个源");
    }
    if (!downloaded) {
        CliOutput::info("Downloading (PowerShell) " + url.toStdString());
        QFile::remove(zip);
        downloaded = tryPowerShell(url, zip);
    }
    if (!downloaded) {
        CliOutput::error("Download failed (official + mirrors)");
        return 1;
    }

    QProcess tar;
    tar.setWorkingDirectory(gitDir);
    tar.start("tar", {"-xf", zip});
    tar.waitForFinished(120000);
    if (tar.exitCode() != 0) {
        QProcess ps2;
        ps2.start("powershell", {"-Command", "Expand-Archive", "-Path", zip,
            "-DestinationPath", gitDir, "-Force"});
        ps2.waitForFinished(120000);
    }
    QFile::remove(zip);

    gitExe = findRunnableGit(gitDir);
    currentVer = gitExe.isEmpty() ? QString() : installedGitVersion(gitExe);
    if (currentVer.isEmpty()) {
        if (!backupDir.isEmpty()) {
            QDir(gitDir).removeRecursively();
            QDir().rename(backupDir, gitDir);
            CliOutput::warning("Git update failed — previous bundled Git restored");
        }
        CliOutput::error("Git install failed: no runnable git.exe found under " + gitDir.toStdString());
        return 1;
    }
    if (!backupDir.isEmpty()) {
        QDir(backupDir).removeRecursively();
    }
    gitExeStr = QDir::toNativeSeparators(gitExe).toStdString();

    std::vector<std::string> confPaths = writeGitInstallConfFiles(layout.confPaths, installRootStr, gitExeStr);

    if (cmd.json) {
        nlohmann::json conf = nlohmann::json::array();
        for (auto& p : confPaths) conf.push_back(p);
        CliOutput::jsonBlock({
            {"category", "exec"},
            {"command", "git-update"},
            {"data", {
                {"installed", true},
                {"already_installed", false},
                {"use_system_git", false},
                {"install_root", installRootStr},
                {"git_path", gitExeStr},
                {"git_version", currentVer.toStdString()},
                {"install_conf", conf}
            }}
        });
    } else {
        CliOutput::success("Git installed to " + gitDir.toStdString());
        CliOutput::info("Version: " + currentVer.toStdString());
        CliOutput::info("Install config written: install.conf");
    }
    return 0;
}

int CliDispatcher::cmdVerifyRepo(const CliCommand& cmd)
{
    const std::string repoUrl = cmd.get("repo");

    if (repoUrl.empty()) {
        CliOutput::error("No repository URL specified. Use --repo <url>.");
        return 2;
    }

    CliOutput::title("Verify Repository");
    CliOutput::info("Repository: " + repoUrl);

    std::string workDir = ensureRepoCloned(repoUrl, cmd.get("git-branch"));
    if (workDir.empty()) return 1;

    NeoWorkspace::GitOperations gitOps;
    bool isRepo = gitOps.isGitRepository(workDir);
    std::string wsJson = findWorkspaceJson(workDir);
    bool hasWs = !wsJson.empty();

    auto branchResult = gitOps.listBranches(workDir);
    int branchCount = 0;
    {
        std::istringstream stream(branchResult.stdoutOutput);
        std::string line;
        while (std::getline(stream, line)) {
            if (!line.empty()) ++branchCount;
        }
    }

    auto revResult = gitOps.revParse(workDir, "HEAD");
    std::string head = revResult.exitCode == 0 ? revResult.stdoutOutput : "";
    {
        auto trimPos = head.find_last_not_of(" \t\r\n");
        if (trimPos == std::string::npos) head.clear();
        else head.erase(trimPos + 1);
    }

    nlohmann::json data;
    data["repo"] = repoUrl;
    data["workdir"] = workDir;
    data["is_git_repository"] = isRepo;
    data["has_workspace"] = hasWs;
    data["workspace_json"] = hasWs ? wsJson : "";
    data["branch_count"] = branchCount;
    data["head"] = head;
    data["valid"] = isRepo && hasWs;

    if (cmd.json) {
        CliOutput::jsonBlock({
            {"category", "exec"},
            {"command", "verify-repo"},
            {"data", data}
        });
    } else {
        CliOutput::info(std::string("Is git repository: ") + (isRepo ? "yes" : "no"));
        CliOutput::info(std::string("Has workspace.json: ") + (hasWs ? "yes" : "no"));
        CliOutput::info("Branch count: " + std::to_string(branchCount));
        if (!head.empty()) CliOutput::info("HEAD: " + head);
        if (isRepo && hasWs) {
            CliOutput::success("Repository is valid.");
        } else {
            CliOutput::error("Repository is invalid.");
        }
    }

    return (isRepo && hasWs) ? 0 : 1;
}

int CliDispatcher::cmdRepoTrust(const CliCommand& cmd)
{
    const std::string repoUrl = cmd.get("repo");
    if (repoUrl.empty()) {
        CliOutput::error("No repository specified. Use --repo <path>.");
        return 2;
    }

    const std::string workDir = resolveRepoPath(repoUrl);
    NeoWorkspace::GitOperations gitOps;
    const bool alreadyTrusted = gitOps.isTrustedRepository(workDir);

    if (alreadyTrusted) {
        if (cmd.json) {
            CliOutput::jsonBlock({
                {"category", "exec"},
                {"command", "repo-trust"},
                {"data", {
                    {"path", workDir},
                    {"trusted", true},
                    {"already_trusted", true}
                }}
            });
        } else {
            CliOutput::info("Repository is already trusted: " + workDir);
            CliOutput::success("No change needed.");
        }
        return 0;
    }

    auto result = gitOps.trustRepository(workDir);
    if (result.exitCode != 0) {
        CliOutput::error("Failed to trust repository: " + result.stderrOutput);
        if (cmd.json) {
            CliOutput::jsonBlock({
                {"category", "exec"},
                {"command", "repo-trust"},
                {"data", {
                    {"path", workDir},
                    {"trusted", false},
                    {"already_trusted", false},
                    {"error", result.stderrOutput}
                }}
            });
        }
        return 1;
    }

    if (cmd.json) {
        CliOutput::jsonBlock({
            {"category", "exec"},
            {"command", "repo-trust"},
            {"data", {
                {"path", workDir},
                {"trusted", true},
                {"already_trusted", false}
            }}
        });
    } else {
        CliOutput::success("Repository trusted: " + workDir);
    }
    return 0;
}

int CliDispatcher::cmdRepoTrustCheck(const CliCommand& cmd)
{
    const std::string repoUrl = cmd.get("repo");
    if (repoUrl.empty()) {
        CliOutput::error("No repository specified. Use --repo <path>.");
        return 2;
    }

    const std::string workDir = resolveRepoPath(repoUrl);
    NeoWorkspace::GitOperations gitOps;
    const bool trusted = gitOps.isTrustedRepository(workDir);
    const bool dubious = gitOps.isDubiousOwnership(workDir);
    const bool isRepo = gitOps.isGitRepository(workDir);
    const bool usable = !dubious || trusted;

    if (cmd.json) {
        CliOutput::jsonBlock({
            {"category", "exec"},
            {"command", "repo-trust-check"},
            {"data", {
                {"path", workDir},
                {"trusted", trusted},
                {"is_git_repository", isRepo},
                {"dubious_ownership", dubious}
            }}
        });
    } else {
        CliOutput::info("Repository: " + workDir);
        CliOutput::info(std::string("Trusted: ") + (trusted ? "yes" : "no"));
        CliOutput::info(std::string("Dubious ownership: ") + (dubious ? "yes" : "no"));
        if (usable) {
            CliOutput::success("Repository is usable.");
        } else {
            CliOutput::error("Repository is not trusted. Run: exec repo-trust --repo <path>");
        }
    }

    return usable ? 0 : 1;
}

int CliDispatcher::cmdResolvePointer(const CliCommand& cmd)
{
    if (cmd.positional.empty()) {
        CliOutput::error("No pointer file specified. Usage: exec resolve-pointer <file.pointer>");
        return 2;
    }

    const std::string pointerPath = cmd.positional[0];
    CliOutput::title("Resolve Pointer");
    CliOutput::info("Pointer file: " + pointerPath);

    std::ifstream fin(fsu8::path(pointerPath));
    if (!fin.is_open()) {
        CliOutput::error("Cannot open pointer file: " + pointerPath);
        return 1;
    }
    nlohmann::json root;
    try {
        fin >> root;
    } catch (const nlohmann::json::exception& e) {
        CliOutput::error("Invalid pointer JSON: " + std::string(e.what()));
        return 1;
    }

    NeoCore::PointerFileData pfd = NeoCore::PointerFileData::fromJson(root);
    if (pfd.sha256.empty()) {
        CliOutput::error("Pointer file missing 'sha256' field.");
        return 1;
    }
    if (pfd.resolvers.empty()) {
        CliOutput::error("Pointer file has no resolvers.");
        return 1;
    }

    NeoBuild::PointerDownloader downloader;
    downloader.scanResolvers((fs::u8path(exeDir()) / "pointers").u8string());

    NeoCore::PointerInfo pointer = pfd.resolvers.front();
    pointer.sha256 = pfd.sha256;

    auto resolved = downloader.resolveUrl(pointer);

    nlohmann::json data;
    data["file"] = pointerPath;
    data["sha256"] = pfd.sha256;
    data["resolver"] = resolved.resolver;
    data["url"] = resolved.success ? resolved.url : "";
    data["success"] = resolved.success;
    if (!resolved.success) data["error"] = resolved.errorMessage;

    if (cmd.json) {
        CliOutput::jsonBlock({
            {"category", "exec"},
            {"command", "resolve-pointer"},
            {"data", data}
        });
    } else if (resolved.success) {
        CliOutput::info("Resolver: " + resolved.resolver);
        CliOutput::info("URL: " + resolved.url);
        CliOutput::success("Pointer resolved.");
    } else {
        CliOutput::error("Failed to resolve pointer: " + resolved.errorMessage);
    }

    return resolved.success ? 0 : 1;
}

int CliDispatcher::notImplemented(const CliCommand& cmd)
{
    CliOutput::error("Command '" + ArgParser::categoryName(cmd.category)
        + " " + cmd.verb + "' is not implemented yet. See PLAN.md chapter 23.");
    return 2;
}

int CliDispatcher::cmdInfoVersion(const CliCommand& cmd)
{
    const std::string buildType =
#ifdef _DEBUG
        "debug"
#else
        "release"
#endif
        ;

    if (cmd.json) {
        CliOutput::jsonBlock({
            {"category", "info"},
            {"command", "version"},
            {"data", {
                {"version", ArgParser::version()},
                {"internal_version", ArgParser::buildVersion()},
                {"full_version", std::string(NSUM_FULL_VERSION)},
                {"git_commit", ArgParser::gitCommit()},
                {"build_type", buildType}
            }}
        });
    } else {
        CliOutput::info("Version: " + ArgParser::version()
            + " (" + buildType + ")");
        CliOutput::info("Internal version: " + ArgParser::buildVersion());
        CliOutput::info("Full version: " + std::string(NSUM_FULL_VERSION));
        CliOutput::info("Git commit: " + ArgParser::gitCommit());
    }
    return 0;
}

std::string CliDispatcher::gitVersion() const
{
    QProcess ps;
    ps.start(QString::fromStdString(gitPath_), {"--version"});
    if (!ps.waitForFinished(5000)) return {};
    QString out = QString::fromUtf8(ps.readAllStandardOutput()).trimmed();
    if (out.isEmpty()) out = QString::fromUtf8(ps.readAllStandardError()).trimmed();
    return out.toStdString();
}

int CliDispatcher::cmdInfoSystem(const CliCommand& cmd)
{
    std::string exeDir = QCoreApplication::applicationDirPath().toUtf8().toStdString();
    nlohmann::json data;
    data["platform"] = QSysInfo::prettyProductName().toStdString();
    data["os"] = QSysInfo::productType().toStdString();
    data["kernel"] = QSysInfo::kernelVersion().toStdString();
    data["cpu_arch"] = QSysInfo::currentCpuArchitecture().toStdString();
    data["exe_dir"] = exeDir;
    data["data_dir"] = NeoBuild::getAppDataDir();
    data["cache_dir"] = NeoBuild::getCacheDir();
    data["config_dir"] = NeoBuild::getConfigDir();
    data["temp_dir"] = NeoBuild::getTempDir();
    data["default_workspace_dir"] = NeoBuild::getDefaultWorkspaceDir();
    uint64_t freeBytes = NeoBuild::getFreeDiskBytes(exeDir);
    data["workdir_free_bytes"] = freeBytes;
    data["git_available"] = NeoBuild::isGitAvailable();
    data["git_path"] = gitPath_;
    data["use_system_git"] = useSystemGit_;

    if (cmd.json) {
        CliOutput::jsonBlock({{"category", "info"}, {"command", "system"}, {"data", data}});
    } else {
        CliOutput::title("System");
        CliOutput::info("Platform: " + data["platform"].get<std::string>());
        CliOutput::info("Kernel: " + data["kernel"].get<std::string>());
        CliOutput::info("CPU architecture: " + data["cpu_arch"].get<std::string>());
        CliOutput::info("Exe dir: " + exeDir);
        CliOutput::info("Data dir: " + data["data_dir"].get<std::string>());
        CliOutput::info("Cache dir: " + data["cache_dir"].get<std::string>());
        CliOutput::info("Config dir: " + data["config_dir"].get<std::string>());
        CliOutput::info("Temp dir: " + data["temp_dir"].get<std::string>());
        CliOutput::info("Default workspace: " + data["default_workspace_dir"].get<std::string>());
        CliOutput::info("Free disk: " + std::to_string(freeBytes) + " bytes");
        CliOutput::info("Git: " + data["git_path"].get<std::string>()
            + (useSystemGit_ ? " (system)" : " (bundled)"));
    }
    return 0;
}

int CliDispatcher::cmdInfoGit(const CliCommand& cmd)
{
    nlohmann::json data;
    data["git_path"] = gitPath_;
    data["use_system_git"] = useSystemGit_;
    data["git_version"] = gitVersion();

    if (cmd.json) {
        CliOutput::jsonBlock({{"category", "info"}, {"command", "git"}, {"data", data}});
    } else {
        CliOutput::title("Git");
        CliOutput::info("Path: " + gitPath_
            + (useSystemGit_ ? " (system)" : " (bundled)"));
        if (!data["git_version"].get<std::string>().empty()) {
            CliOutput::info("Version: " + data["git_version"].get<std::string>());
        } else {
            CliOutput::warning("Could not determine git version.");
        }
    }
    return 0;
}

static nlohmann::json branchConfigToJson(const NeoWorkspace::WorkspaceManager::BranchConfig& b)
{
    nlohmann::json j;
    j["name"] = b.name;
    j["parent"] = b.parent;
    j["game_version"] = b.gameVersion;
    j["modloader"] = b.modloader;
    j["modloader_version"] = b.modloaderVersion;
    j["hidden"] = b.hidden;
    j["description"] = b.description;
    j["type"] = b.type;
    j["core"] = b.core;
    return j;
}

int CliDispatcher::cmdInfoWorkspace(const CliCommand& cmd)
{
    const std::string repoUrl = cmd.get("repo");
    if (repoUrl.empty()) {
        CliOutput::error("No repository URL specified. Use --repo <url>.");
        return 2;
    }

    std::string workDir = ensureRepoCloned(repoUrl, cmd.get("git-branch"));
    if (workDir.empty()) return 1;

    std::string wsJson = findWorkspaceJson(workDir);
    if (wsJson.empty()) {
        CliOutput::error("workspace.json not found in repository root.");
        return 1;
    }

    NeoWorkspace::WorkspaceManager wm;
    if (!wm.loadFromFile(wsJson)) {
        CliOutput::error("Failed to parse workspace.json.");
        return 1;
    }

    nlohmann::json data;
    data["workdir"] = workDir;
    data["name"] = wm.workspaceName();
    data["minecraft_version"] = wm.minecraftVersion();
    data["modloader"] = wm.modloader();
    data["git_remote"] = wm.gitRemote();
    data["default_branch"] = wm.defaultBranch();

    nlohmann::json branchesArr = nlohmann::json::array();
    for (const auto& b : wm.branches()) {
        auto obj = branchConfigToJson(b);
        obj["inheritance_chain"] = wm.branchInheritanceChain(b.name);
        branchesArr.push_back(obj);
    }
    data["branches"] = branchesArr;

    if (cmd.json) {
        CliOutput::jsonBlock({{"category", "info"}, {"command", "workspace"}, {"data", data}});
    } else {
        CliOutput::title("Workspace");
        CliOutput::info("Name: " + wm.workspaceName());
        CliOutput::info("Minecraft: " + wm.minecraftVersion());
        CliOutput::info("Modloader: " + wm.modloader());
        CliOutput::info("Remote: " + wm.gitRemote());
        CliOutput::info("Default branch: " + wm.defaultBranch());
        CliOutput::info(std::to_string(wm.branches().size()) + " branch(es).");
        for (const auto& b : wm.branches()) {
            auto chain = wm.branchInheritanceChain(b.name);
            std::string chainStr;
            for (size_t i = 0; i < chain.size(); ++i) {
                if (i) chainStr += " -> ";
                chainStr += chain[i];
            }
            CliOutput::info("  " + b.name + " [parent="
                + (b.parent.empty() ? "(root)" : b.parent) + "]"
                + (chainStr.empty() ? "" : " chain=" + chainStr));
        }
    }
    return 0;
}

int CliDispatcher::cmdInfoPreview(const CliCommand& cmd)
{
    const std::string repoUrl = cmd.get("repo");
    const std::string modpackBranch = cmd.get("modpack");
    const std::string fmt = cmd.get("format");
    const std::string previewTarget = cmd.get("export");
    const std::string gitBranch = cmd.get("git-branch");

    if (repoUrl.empty()) {
        CliOutput::error("No repository URL specified. Use --repo <url>.");
        return 2;
    }
    if (modpackBranch.empty()) {
        CliOutput::error("No modpack branch specified. Use --modpack <branch>.");
        return 2;
    }

    std::string format = fmt.empty() ? "mcbbs" : fmt;
    if (format != "mcbbs" && format != "modrinth" && format != "hmcl" && format != "nsum") {
        CliOutput::error("Unsupported format: " + format + ". Use mcbbs, modrinth, hmcl, or nsum.");
        return 2;
    }

    std::string workDir = ensureRepoCloned(repoUrl, cmd.get("git-branch"));
    if (workDir.empty()) return 1;

    std::string wsJson = findWorkspaceJson(workDir);
    if (wsJson.empty()) {
        CliOutput::error("workspace.json not found in repository root.");
        return 1;
    }

    std::string previewOut = (fs::temp_directory_path() / "nsum_preview").u8string();
    NeoBuild::BuildEngine engine;
    engine.setGitPath(gitPath_);
    if (!engine.init(workDir, NeoBuild::getCacheDir(), previewOut)) {
        CliOutput::error("Failed to initialize build engine.");
        return 1;
    }

    CliOutput::info("Running virtual build for preview: " + modpackBranch);
    auto result = engine.build(modpackBranch, nullptr, &cancelToken_, gitBranch);
    if (!result.success) {
        CliOutput::error("Preview build failed: " + result.errorMessage);
        return 1;
    }

    NeoCore::ExportMetadata meta;
    fillExportMetadata(meta, wsJson);

    NeoBuild::ModpackExporter exporter;
    exporter.scanExporters((fs::u8path(exeDir()) / "exporters").u8string());
    // hmcl 为工作区同步：给了 --export 目标游戏目录才能做真实 U/M/D 比对
    // （否则 generateUmdStructure 无目标可扫，全部标记为新增）。
    auto tree = exporter.previewStructure(format, result.outputDir, meta, previewTarget);
    if (format == "hmcl" && previewTarget.empty()) {
        CliOutput::warning(
            "No --export target dir given for hmcl: entries are all marked 'U' "
            "(no modify/delete comparison against a real game dir).");
    }

    nlohmann::json data;
    data["format"] = format;
    data["branch"] = modpackBranch;
    data["entries"] = tree;

    if (cmd.json) {
        CliOutput::jsonBlock({{"category", "info"}, {"command", "preview"}, {"data", data}});
    } else {
        CliOutput::title("Preview");
        CliOutput::info("Format: " + format);
        CliOutput::info("Branch: " + modpackBranch);
        CliOutput::info(std::to_string(tree.size()) + " entries.");
    }
    return 0;
}

static nlohmann::json scanMetaDir(const std::string& dir)
{
    nlohmann::json arr = nlohmann::json::array();
    std::error_code ec;
    if (!pathExists(dir) || !pathIsDir(dir)) return arr;
    for (const auto& entry : fs::directory_iterator(fs::u8path(dir))) {
        if (!entry.is_regular_file()) continue;
        auto ext = entry.path().extension().u8string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
            [](unsigned char c) { return std::tolower(c); });
        if (ext != ".json") continue;
        std::ifstream f(entry.path());
        if (!f.is_open()) continue;
        try {
            nlohmann::json meta = nlohmann::json::parse(f);
            meta["file"] = entry.path().filename().u8string();
            arr.push_back(meta);
        } catch (const std::exception&) {
        }
    }
    return arr;
}

int CliDispatcher::cmdInfoPlugins(const CliCommand& cmd)
{
    std::string base = exeDir();
    nlohmann::json data;
    data["parsers"] = scanMetaDir((fs::u8path(base) / "parsers").u8string());
    data["pointers"] = scanMetaDir((fs::u8path(base) / "pointers").u8string());
    data["exporters"] = scanMetaDir((fs::u8path(base) / "exporters").u8string());
    data["parser_count"] = data["parsers"].size();
    data["pointer_count"] = data["pointers"].size();
    data["exporter_count"] = data["exporters"].size();

    if (cmd.json) {
        CliOutput::jsonBlock({{"category", "info"}, {"command", "plugins"}, {"data", data}});
    } else {
        CliOutput::title("Plugins");
        CliOutput::info("Parsers: " + std::to_string(data["parser_count"].get<size_t>()));
        CliOutput::info("Pointers: " + std::to_string(data["pointer_count"].get<size_t>()));
        CliOutput::info("Exporters: " + std::to_string(data["exporter_count"].get<size_t>()));
        for (const auto& p : data["parsers"]) {
            CliOutput::info("  [parser] " + p.value("name", ""));
        }
        for (const auto& p : data["pointers"]) {
            CliOutput::info("  [pointer] " + p.value("name", ""));
        }
        for (const auto& p : data["exporters"]) {
            CliOutput::info("  [exporter] " + p.value("name", ""));
        }
    }
    return 0;
}

int CliDispatcher::cmdInfoExporters(const CliCommand& cmd)
{
    auto arr = scanMetaDir((fs::u8path(exeDir()) / "exporters").u8string());
    nlohmann::json data;
    data["exporters"] = arr;
    if (cmd.json) {
        CliOutput::jsonBlock({{"category", "info"}, {"command", "exporters"}, {"data", data}});
    } else {
        CliOutput::title("Exporters");
        for (const auto& e : arr) {
            std::string line = e.value("format", "") + " (" + e.value("extension", "") + ") - "
                + e.value("name", "");
            if (e.contains("fields") && e["fields"].is_array()) {
                line += " [" + std::to_string(e["fields"].size()) + " fields]";
            }
            CliOutput::info(line);
        }
    }
    return 0;
}

namespace {

struct ConsoleField {
    std::string key;
    std::string label;
    std::string type;
    bool required = false;
};

struct FlowConsoleData {
    std::string repo;
    std::string repoLocalPath;
    std::string branch;
    std::string modpack;
    std::string format;
    std::string exportOutput;
    std::map<std::string, std::string> extra;
};

static std::string trimStr(std::string s)
{
    auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(),
        [&](unsigned char c) { return !isSpace(c); }));
    s.erase(std::find_if(s.rbegin(), s.rend(),
        [&](unsigned char c) { return !isSpace(c); }).base(), s.end());
    return s;
}

static int flowPageIndex(const std::string& name)
{
    static const std::vector<std::string> names = {
        "repo", "branch", "modpack", "export-type", "export-dir",
        "extra-info", "checklist", "build", "done"};
    for (size_t i = 0; i < names.size(); ++i) {
        if (name == names[i]) return static_cast<int>(i);
    }
    return -1;
}

// Human/prompt output: stderr in --json mode so stdout stays machine-readable.
static void consolePrint(const std::string& text)
{
    if (CliOutput::isJsonMode()) {
        std::cerr << text;
        std::cerr.flush();
    } else {
        std::cout << text;
        std::cout.flush();
    }
}

// Read one line from stdin. Returns false on EOF (cancel).
static bool readConsoleLine(std::string& out)
{
    std::cout.flush();
    std::cerr.flush();
    if (!std::getline(std::cin, out)) return false;
    return true;
}

// Numbered choice prompt; loops until a valid pick or empty line (cancel).
// Returns true and sets out on success; false on cancel.
static bool promptConsoleChoice(const std::string& title,
    const std::vector<std::string>& options, std::string& out)
{
    for (;;) {
        consolePrint(title + ":\n");
        for (size_t i = 0; i < options.size(); ++i) {
            consolePrint("  [" + std::to_string(i + 1) + "] " + options[i] + "\n");
        }
        consolePrint("  [q] cancel\n");
        consolePrint("> ");
        std::string line;
        if (!readConsoleLine(line)) return false;
        std::string t = trimStr(line);
        if (t.empty() || t == "q" || t == "quit" || t == "cancel") return false;
        try {
            int n = std::stoi(t);
            if (n >= 1 && n <= static_cast<int>(options.size())) {
                out = options[n - 1];
                return true;
            }
        } catch (...) {
        }
        for (const auto& o : options) {
            if (o == t) { out = o; return true; }
        }
        CliOutput::warning("Invalid selection: " + t);
    }
}

// Text prompt; empty input is rejected unless allowEmpty. False on cancel.
static bool promptConsoleText(const std::string& prompt,
    bool allowEmpty, std::string& out)
{
    for (;;) {
        consolePrint(prompt + "> ");
        std::string line;
        if (!readConsoleLine(line)) {
            if (allowEmpty) { out.clear(); return true; }
            return false;
        }
        std::string t = trimStr(line);
        if (t.empty()) {
            if (allowEmpty) { out.clear(); return true; }
            consolePrint("(empty not allowed, enter value or 'q' to cancel)\n");
            continue;
        }
        if (t == "q" || t == "quit" || t == "cancel") return false;
        out = t;
        return true;
    }
}

static std::vector<std::string> listExportFormats()
{
    std::vector<std::string> out;
    auto arr = scanMetaDir((fs::u8path(exeDir()) / "exporters").u8string());
    for (const auto& e : arr) {
        std::string fmt = e.value("format", "");
        std::string ext = e.value("extension", "");
        if (fmt.empty()) continue;
        out.push_back(ext.empty() ? fmt : (fmt + " (" + ext + ")"));
    }
    std::sort(out.begin(), out.end());
    return out;
}

static std::string formatKeyFromDisplay(const std::string& display)
{
    auto pos = display.find(' ');
    if (pos == std::string::npos) return display;
    std::string ext = trimStr(display.substr(pos + 1));
    if (ext.size() > 1 && ext.front() == '(' && ext.back() == ')') {
        ext = ext.substr(1, ext.size() - 2);
    }
    return ext == ".mrpack" ? "modrinth" : (ext == ".zip" ? "mcbbs" : "hmcl");
}

static std::vector<ConsoleField> exporterFieldsFor(const std::string& formatId)
{
    std::vector<ConsoleField> out;
    auto arr = scanMetaDir((fs::u8path(exeDir()) / "exporters").u8string());
    for (const auto& e : arr) {
        if (e.value("format", "") != formatId) continue;
        if (!e.contains("fields") || !e["fields"].is_array()) return out;
        for (const auto& f : e["fields"]) {
            ConsoleField cf;
            cf.key = f.value("key", "");
            cf.label = f.value("label", "");
            cf.type = f.value("type", "");
            cf.required = f.value("required", false);
            if (!cf.key.empty()) out.push_back(cf);
        }
        break;
    }
    return out;
}

} // namespace

int CliDispatcher::cmdFlowConsole(const CliCommand& cmd)
{
    int startIndex = 0;
    int endIndex = 6; // checklist: collect data, never build
    if (cmd.has("to")) {
        int idx = flowPageIndex(cmd.get("to"));
        if (idx < 0) {
            CliOutput::error("Invalid --to page: '" + cmd.get("to")
                + "'. Use --help for usage.");
            return 2;
        }
        if (idx > 6) {
            CliOutput::error("--to '" + cmd.get("to")
                + "' is not supported by console (max is 'checklist'). "
                "Use --help for usage.");
            return 2;
        }
        endIndex = idx;
    }
    if (cmd.has("from")) {
        int idx = flowPageIndex(cmd.get("from"));
        if (idx < 0) {
            CliOutput::error("Invalid --from page: '" + cmd.get("from")
                + "'. Use --help for usage.");
            return 2;
        }
        if (idx > 6) {
            CliOutput::error("--from '" + cmd.get("from")
                + "' is not supported (max build). Use --help for usage.");
            return 2;
        }
        startIndex = idx;
    }
    if (startIndex > endIndex) startIndex = endIndex;

    std::map<std::string, std::string> prefill;
    for (const auto& kv : cmd.prefill) {
        auto eq = kv.find('=');
        if (eq == std::string::npos) {
            CliOutput::error("Invalid --prefill '" + kv
                + "'. Expected key=value. Use --help for usage.");
            return 2;
        }
        std::string k = trimStr(kv.substr(0, eq));
        std::string v = kv.substr(eq + 1);
        if (k.empty() || v.empty()) {
            CliOutput::error("Invalid --prefill '" + kv
                + "'. Expected key=value. Use --help for usage.");
            return 2;
        }
        prefill[k] = v;
    }

    CliOutput::title("flow console");

    FlowConsoleData d;
    bool cancelled = false;

    auto cancelledOut = [&]() -> int {
        if (cancelled) {
            std::cerr << "Flow cancelled." << std::endl;
            return 1;
        }
        return 0;
    };

    // repo page (dependency for branch/modpack)
    if (endIndex >= 1 || startIndex == 0) {
        if (prefill.count("repo")) {
            d.repo = prefill["repo"];
            CliOutput::info("Using prefilled repo: " + d.repo);
        } else if (startIndex <= 0) {
            std::string v;
            CliOutput::info("Repo — Git repository URL or local path:");
            if (!promptConsoleText("repo", false, v)) { cancelled = true; return cancelledOut(); }
            d.repo = v;
        } else {
            CliOutput::error("repo is required before the branch page. "
                "Pass --prefill repo=<url|path>.");
            return 2;
        }
        if (d.repo.rfind("file://", 0) == 0) {
            d.repo = QUrl(QString::fromStdString(d.repo)).toLocalFile().toStdString();
        }
        if (pathExists(fs::u8path(d.repo) / ".git")) {
            d.repoLocalPath = d.repo;
        } else if (d.repo.rfind("http", 0) == 0 || d.repo.rfind("git@", 0) == 0
            || d.repo.rfind("ssh://", 0) == 0) {
            std::string wd = ensureRepoCloned(d.repo, "");
            if (wd.empty()) return 1;
            d.repoLocalPath = wd;
        } else if (pathExists(d.repo)) {
            d.repoLocalPath = d.repo;
        } else {
            CliOutput::error("Repository not found: " + d.repo);
            return 1;
        }
    }

    // branch page
    if (endIndex >= 1) {
        if (prefill.count("branch")) {
            d.branch = prefill["branch"];
            CliOutput::info("Using prefilled branch: " + d.branch);
        } else {
            NeoWorkspace::GitOperations gitOps;
            auto result = gitOps.listBranches(d.repoLocalPath);
            if (result.exitCode != 0) result = gitOps.listRemoteBranches(d.repoLocalPath);
            std::vector<std::string> branches;
            std::istringstream stream(result.stdoutOutput);
            std::string line;
            while (std::getline(stream, line)) {
                while (!line.empty() && (line[0] == ' ' || line[0] == '*'))
                    line.erase(0, 1);
                if (line.empty()) continue;
                if (line.find("->") != std::string::npos) continue;
                if (line.find("origin/") == 0) line.erase(0, 7);
                if (line.find("remotes/") == 0) {
                    auto pos = line.find('/', 8);
                    if (pos != std::string::npos) line = line.substr(pos + 1);
                }
                branches.push_back(line);
            }
            std::sort(branches.begin(), branches.end());
            branches.erase(std::unique(branches.begin(), branches.end()), branches.end());
            if (branches.empty()) {
                CliOutput::error("No branches found in repository.");
                return 1;
            }
            if (!promptConsoleChoice("Select branch", branches, d.branch)) {
                cancelled = true;
                return cancelledOut();
            }
        }
    }

    // modpack page
    if (endIndex >= 2) {
        std::string wsJson = findWorkspaceJson(d.repoLocalPath);
        if (wsJson.empty()) {
            CliOutput::error("workspace.json not found in repository root.");
            return 1;
        }
        NeoWorkspace::WorkspaceManager wm;
        if (!wm.loadFromFile(wsJson)) {
            CliOutput::error("Failed to parse workspace.json.");
            return 1;
        }
        std::vector<std::string> modpacks;
        for (const auto& b : wm.branches()) {
            if (b.hidden) continue;
            std::string desc = b.description.empty()
                ? std::string() : (" - " + b.description);
            modpacks.push_back(b.name + desc);
        }
        if (prefill.count("modpack")) {
            d.modpack = prefill["modpack"];
            CliOutput::info("Using prefilled modpack: " + d.modpack);
        } else {
            if (modpacks.empty()) {
                CliOutput::error("No modpack branches defined in workspace.json.");
                return 1;
            }
            std::string display;
            if (!promptConsoleChoice("Select modpack", modpacks, display)) {
                cancelled = true;
                return cancelledOut();
            }
            auto space = display.find(' ');
            d.modpack = space == std::string::npos ? display : display.substr(0, space);
        }
    }

    // export-type page
    if (endIndex >= 3) {
        if (prefill.count("format")) {
            d.format = prefill["format"];
            CliOutput::info("Using prefilled format: " + d.format);
        } else {
            auto formats = listExportFormats();
            if (formats.empty()) {
                CliOutput::error("No exporter plugins found in exporters/.");
                return 1;
            }
            std::string display;
            if (!promptConsoleChoice("Select export format", formats, display)) {
                cancelled = true;
                return cancelledOut();
            }
            d.format = formatKeyFromDisplay(display);
        }
    }

    // export-dir page
    if (endIndex >= 4) {
        std::string dir;
        if (prefill.count("exportdir")) {
            dir = prefill["exportdir"];
            CliOutput::info("Using prefilled export dir: " + dir);
        } else {
            CliOutput::info("Export dir — directory where the modpack is written.");
            if (!promptConsoleText("export-dir", false, dir)) {
                cancelled = true;
                return cancelledOut();
            }
        }
        std::string ext = d.format == "modrinth" ? ".mrpack" : ".zip";
        std::string base = d.modpack.empty() ? "modpack" : d.modpack;
        if (d.format == "hmcl") {
            d.exportOutput = dir;
        } else {
            d.exportOutput = dir + "/" + base + "_modpack" + ext;
        }
    }

    // extra-info page
    if (endIndex >= 5) {
        auto fields = exporterFieldsFor(d.format);
        for (const auto& f : fields) {
            std::string val;
            if (prefill.count(f.key)) {
                val = prefill[f.key];
                CliOutput::info("Using prefilled " + f.key + ": " + val);
            } else {
                std::string label = f.label.empty() ? f.key : f.label;
                std::string v;
                if (!promptConsoleText(label, !f.required, v)) {
                    cancelled = true;
                    return cancelledOut();
                }
                val = v;
            }
            if (!val.empty()) d.extra[f.key] = val;
        }
    }

    json data;
    data["repo"] = d.repo;
    data["repo_local_path"] = d.repoLocalPath;
    data["branch"] = d.branch;
    data["modpack"] = d.modpack;
    data["format"] = d.format;
    data["export_dir"] = d.exportOutput;
    if (!d.extra.empty()) {
        json extra = json::object();
        for (const auto& kv : d.extra) extra[kv.first] = kv.second;
        data["extra"] = extra;
    }
    CliOutput::jsonBlock({{"category", "flow"}, {"command", "console"}, {"data", data}});
    return 0;
}

int CliDispatcher::cmdInfoPointers(const CliCommand& cmd)
{
    const std::string repoUrl = cmd.get("repo");
    if (repoUrl.empty()) {
        CliOutput::error("No repository URL specified. Use --repo <url>.");
        return 2;
    }

    std::string workDir = ensureRepoCloned(repoUrl, cmd.get("git-branch"));
    if (workDir.empty()) return 1;

    std::string wsJson = findWorkspaceJson(workDir);
    if (wsJson.empty()) {
        CliOutput::error("workspace.json not found.");
        return 1;
    }

    NeoWorkspace::WorkspaceManager wm;
    if (!wm.loadFromFile(wsJson)) {
        CliOutput::error("Failed to parse workspace.json.");
        return 1;
    }

    auto ptrs = wm.pointerFiles();
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& [sha, info] : ptrs) {
        nlohmann::json e;
        e["sha256"] = sha;
        e["resolver"] = info.resolver;
        if (info.metadata.is_object()) e["metadata"] = info.metadata;
        arr.push_back(e);
    }

    nlohmann::json data;
    data["count"] = static_cast<int>(ptrs.size());
    data["pointers"] = arr;

    if (cmd.json) {
        CliOutput::jsonBlock({{"category", "info"}, {"command", "pointers"}, {"data", data}});
    } else {
        CliOutput::title("Pointers");
        CliOutput::info(std::to_string(ptrs.size()) + " pointer(s).");
        for (const auto& [sha, info] : ptrs) {
            CliOutput::info("  " + sha.substr(0, 12) + "..." + " resolver=" + info.resolver);
        }
    }
    return 0;
}

int CliDispatcher::cmdInfoHistory(const CliCommand& cmd)
{
    std::string typeFilter = cmd.get("type");
    auto stored = NeoWorkspace::HistoryStore::readRecentRepos();

    nlohmann::json arr = nlohmann::json::array();
    for (const auto& e : stored) {
        std::string tname;
        int tier = static_cast<int>(e.type);
        if (tier == static_cast<int>(NeoWorkspace::RepoType::Local)) tname = "local";
        else if (tier == static_cast<int>(NeoWorkspace::RepoType::Cache)) tname = "cache";
        else tname = "remote";

        if (!typeFilter.empty() && typeFilter != tname) continue;

        nlohmann::json obj;
        obj["type"] = tname;
        obj["location"] = e.location;
        if (!e.cachePath.empty()) obj["cache_path"] = e.cachePath;
        arr.push_back(obj);
    }

    nlohmann::json data;
    data["count"] = arr.size();
    data["history_dir"] = NeoWorkspace::HistoryStore::historyDir();
    data["recent_cache_dir"] = NeoWorkspace::HistoryStore::recentCacheDir();
    data["entries"] = arr;

    if (cmd.json) {
        CliOutput::jsonBlock({{"category", "info"}, {"command", "history"}, {"data", data}});
    } else {
        CliOutput::title("History");
        CliOutput::info(std::to_string(arr.size()) + " recent repo(s).");
        for (const auto& e : arr) {
            CliOutput::info("  [" + e["type"].get<std::string>()
                + "] " + e["location"].get<std::string>());
        }
    }
    return 0;
}

int CliDispatcher::cmdInfoDebug(const CliCommand& cmd)
{
    nlohmann::json data;
    const std::string buildType =
#ifdef _DEBUG
        "debug"
#else
        "release"
#endif
        ;
    data["version"] = ArgParser::version();
    data["build_type"] = buildType;
    data["platform"] = QSysInfo::prettyProductName().toStdString();
    data["os"] = QSysInfo::productType().toStdString();
    data["cpu_arch"] = QSysInfo::currentCpuArchitecture().toStdString();
    data["exe_dir"] = QCoreApplication::applicationDirPath().toUtf8().toStdString();
    data["data_dir"] = NeoBuild::getAppDataDir();
    data["cache_dir"] = NeoBuild::getCacheDir();
    data["config_dir"] = NeoBuild::getConfigDir();
    data["temp_dir"] = NeoBuild::getTempDir();
    data["git_path"] = gitPath_;
    data["use_system_git"] = useSystemGit_;
    data["git_version"] = gitVersion();
    data["parser_count"] = scanMetaDir((fs::u8path(exeDir()) / "parsers").u8string()).size();
    data["pointer_count"] = scanMetaDir((fs::u8path(exeDir()) / "pointers").u8string()).size();
    data["exporter_count"] = scanMetaDir((fs::u8path(exeDir()) / "exporters").u8string()).size();

    if (cmd.json) {
        CliOutput::jsonBlock({{"category", "info"}, {"command", "debug"}, {"data", data}});
    } else {
        CliOutput::title("Debug");
        CliOutput::info("Version: " + ArgParser::version() + " (" + buildType + ")");
        CliOutput::info("OS: " + data["platform"].get<std::string>());
        CliOutput::info("CPU architecture: " + data["cpu_arch"].get<std::string>());
        CliOutput::info("Exe dir: " + data["exe_dir"].get<std::string>());
        CliOutput::info("Git: " + data["git_path"].get<std::string>()
            + (useSystemGit_ ? " (system)" : " (bundled)"));
        if (!data["git_version"].get<std::string>().empty()) {
            CliOutput::info("Git version: " + data["git_version"].get<std::string>());
        }
        CliOutput::info("Parsers: " + std::to_string(data["parser_count"].get<size_t>())
            + ", Pointers: " + std::to_string(data["pointer_count"].get<size_t>())
            + ", Exporters: " + std::to_string(data["exporter_count"].get<size_t>()));
    }
    return 0;
}

bool CliDispatcher::isCancelled() const { return cancelToken_.is_cancelled(); }
void CliDispatcher::cancel() { cancelToken_.request_cancel(); }

int CliDispatcher::cmdRepoRemotes(const CliCommand& cmd)
{
    std::string repo = cmd.get("repo");
    if (repo.empty()) repo = fs::current_path().u8string();
    const fs::path repoPath = fs::u8path(resolveRepoPath(repo));
    const fs::path wsPath = repoPath / "workspace.json";
    if (!pathExists(wsPath)) {
        CliOutput::error("workspace.json not found: " + wsPath.u8string());
        return 1;
    }

    nlohmann::json workspace;
    try {
        std::ifstream input(fsu8::path(wsPath));
        input >> workspace;
    } catch (const std::exception& ex) {
        CliOutput::error(std::string("failed to read workspace.json: ") + ex.what());
        return 1;
    }

    std::vector<NeoWorkspace::RepoUrl> urls = NeoWorkspace::workspaceRepoUrls(workspace);
    if (urls.empty()) {
        urls = NeoWorkspace::inferRepoUrls(workspace.value("git", nlohmann::json::object())
            .value("remote", ""));
    }

    const auto applyOverride = [&urls](const std::string& type, const std::string& value) {
        urls.erase(std::remove_if(urls.begin(), urls.end(),
            [&type](const NeoWorkspace::RepoUrl& item) { return item.type == type; }), urls.end());
        if (value.empty()) return;
        urls.push_back({type, value});
        for (const auto& inferred : NeoWorkspace::inferRepoUrls(value)) {
            const bool exists = std::any_of(urls.begin(), urls.end(),
                [&inferred](const NeoWorkspace::RepoUrl& item) {
                    return item.url == inferred.url;
                });
            if (!exists) urls.push_back(inferred);
        }
    };
    if (cmd.has("ssh")) applyOverride("ssh", cmd.get("ssh"));
    if (cmd.has("https")) applyOverride("https", cmd.get("https"));
    if (cmd.has("http")) applyOverride("http", cmd.get("http"));

    const std::string primary = cmd.get("primary");
    if (!primary.empty()) {
        const auto it = std::find_if(urls.begin(), urls.end(),
            [&primary](const NeoWorkspace::RepoUrl& item) { return item.type == primary; });
        if (it == urls.end()) {
            CliOutput::error("primary type not present in remotes: " + primary);
            return 1;
        }
        std::rotate(urls.begin(), it, it + 1);
    }
    if (urls.empty()) {
        CliOutput::error("no repository URLs available");
        return 1;
    }

    NeoWorkspace::ensureWorkspaceRepoUrls(workspace);
    auto& git = workspace["git"];
    git["remotes"] = NeoWorkspace::repoUrlsJson(urls);
    git["remote"] = urls.front().url;

    try {
        std::ofstream output(fsu8::path(wsPath));
        output << workspace.dump(2) << "\n";
    } catch (const std::exception& ex) {
        CliOutput::error(std::string("failed to write workspace.json: ") + ex.what());
        return 1;
    }

    CliOutput::jsonBlock({
        {"category", "exec"},
        {"command", "repo-remotes"},
        {"data", {
            {"repo", repoPath.u8string()},
            {"remote", urls.front().url},
            {"remotes", NeoWorkspace::repoUrlsJson(urls)}
        }}
    });
    return 0;
}

int CliDispatcher::cmdGitSshKey(const CliCommand& cmd)
{
    NeoWorkspace::SshConfig config = NeoWorkspace::loadSshConfig();
    if (cmd.has("ssh")) config.sshPath = cmd.get("ssh");
    if (cmd.has("host")) config.host = cmd.get("host");
    if (cmd.has("path")) config.keyPath = cmd.get("path");
    if (config.keyPath.empty()) config.keyPath = NeoWorkspace::defaultSshKeyPath();
    if (config.host.empty()) config.host = "github.com";

    std::string error;
    std::string action = "list";
    if (cmd.has("generate")) action = "generate";
    else if (cmd.has("public-key")) action = "public-key";
    else if (cmd.has("test")) action = "test";
    else if (cmd.has("configure")) action = "configure";
    else if (cmd.has("list")) action = "list";

    nlohmann::json data;
    data["host"] = config.host;
    data["key_path"] = config.keyPath;
    data["ssh_path"] = config.sshPath.empty() ? NeoWorkspace::defaultSshPath() : config.sshPath;
    data["config_path"] = NeoWorkspace::sshConfigPath();

    bool ok = true;
    if (action == "generate") {
        if (config.keyPath.empty()) {
            error = "cannot resolve default key path";
            ok = false;
        } else {
            ok = NeoWorkspace::generateSshKey(config.keyPath, cmd.get("comment"), error);
            if (ok) {
                config.keyPath = cmd.get("path").empty() ? config.keyPath : cmd.get("path");
                config.sshPath = data["ssh_path"];
                config.gitSshCommand = NeoWorkspace::effectiveSshCommand(config);
                std::string saveError;
                if (!NeoWorkspace::saveSshConfig(config, saveError)) {
                    ok = false;
                    error = saveError;
                }
                data["public_key"] = NeoWorkspace::readSshPublicKey(config.keyPath);
            }
        }
    } else if (action == "public-key") {
        data["public_key"] = NeoWorkspace::readSshPublicKey(config.keyPath);
        if (data["public_key"].get<std::string>().empty()) {
            ok = false;
            error = "public key not found: " + config.keyPath;
        }
    } else if (action == "configure") {
        ok = NeoWorkspace::configureSshHost(config.host, config.keyPath, error);
        if (ok) {
            config.gitSshCommand = NeoWorkspace::effectiveSshCommand(config);
            std::string saveError;
            if (!NeoWorkspace::saveSshConfig(config, saveError)) {
                ok = false;
                error = saveError;
            }
            data["ssh_config"] = config.host;
            data["identity_file"] = config.keyPath;
        }
    } else if (action == "test") {
        std::string output;
        ok = NeoWorkspace::testSshConnection(config.host, config.sshPath, config.keyPath, output, error);
        data["output"] = output;
    } else {
        nlohmann::json keys = nlohmann::json::array();
        for (const auto& key : NeoWorkspace::listSshKeys()) {
            keys.push_back({
                {"path", key.path},
                {"public_key", key.publicKey},
                {"comment", key.comment},
                {"fingerprint", key.fingerprint}
            });
        }
        data["keys"] = keys;
    }

    if (!ok) {
        data["error"] = error;
        CliOutput::jsonBlock({
            {"category", "exec"},
            {"command", "git-ssh-key"},
            {"ok", false},
            {"data", data}
        });
        CliOutput::error(error);
        return 1;
    }
    data["ok"] = true;
    CliOutput::jsonBlock({
        {"category", "exec"},
        {"command", "git-ssh-key"},
        {"ok", true},
        {"data", data}
    });
    return 0;
}

std::string CliDispatcher::resolveWorkDir(const std::string& repoUrl) const
{
    std::string base = NeoBuild::getCacheDir();
    if (base.empty()) {
        base = fs::temp_directory_path().u8string();
    }
    fs::path dir = fs::u8path(base) / "repos" / slugifyRepo(repoUrl);
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir.u8string();
}

// 本地存在的路径 (含 file:// 前缀) → 直接用该路径; 否则视为远程 URL → 缓存目录
std::string CliDispatcher::resolveRepoPath(const std::string& repoUrl) const
{
    std::string path = repoUrl;
    const std::string filePrefix = "file://";
    if (path.rfind(filePrefix, 0) == 0) {
        path = path.substr(filePrefix.size());
        if (path.size() >= 3 && path[0] == '/' && path[2] == ':') {
            path = path.substr(1);
        }
    }
    std::error_code ec;
    if (pathIsDir(fs::u8path(path))) {
        return fs::u8path(path).lexically_normal().u8string();
    }
    return resolveWorkDir(repoUrl);
}

static std::vector<std::string> orderedRepoCandidates(const std::string& primary,
    const std::string& preference, NeoWorkspace::GitOperations& git, int probeTimeoutMs)
{
    std::vector<std::string> result;
    if (preference == "manual") {
        result.push_back(primary);
        return result;
    }
    auto inferred = NeoWorkspace::inferRepoUrls(primary);
    std::vector<std::string> all;
    for (const auto& item : inferred) {
        if (std::find(all.begin(), all.end(), item.url) == all.end()) all.push_back(item.url);
    }
    if (all.empty()) all.push_back(primary);

    const bool typed = preference == "ssh" || preference == "https" || preference == "http";
    if (typed) {
        for (const auto& url : all) {
            if (NeoWorkspace::detectedUrlType(url) == preference) result.push_back(url);
        }
        for (const auto& url : all) {
            if (std::find(result.begin(), result.end(), url) == result.end()) result.push_back(url);
        }
        return result;
    }

    struct Probe { std::string url; qint64 latencyMs; };
    std::vector<Probe> probes;
    for (const auto& url : all) {
        QElapsedTimer timer;
        timer.start();
        const auto probe = git.lsRemote(url, probeTimeoutMs);
        probes.push_back({url, probe.exitCode == 0 ? timer.elapsed() : -1});
    }
    std::stable_sort(probes.begin(), probes.end(), [](const Probe& a, const Probe& b) {
        if (a.latencyMs < 0 && b.latencyMs < 0) return false;
        if (a.latencyMs < 0) return false;
        if (b.latencyMs < 0) return true;
        return a.latencyMs < b.latencyMs;
    });
    for (const auto& probe : probes) {
        result.push_back(probe.url);
        CLogger::Info("Repository probe: {} -> {}", probe.url,
            probe.latencyMs >= 0 ? std::to_string(probe.latencyMs) + "ms" : "unreachable");
    }
    return result;
}
std::string CliDispatcher::ensureRepoCloned(const std::string& repoUrl,
    const std::string& gitBranch)
{
    std::string workDir = resolveWorkDir(repoUrl);
    NeoWorkspace::GitOperations gitOps;

    // 陌生仓库 (dubious ownership): git 拒绝访问, CLI 发出警告并退出
    if (gitOps.isDubiousOwnership(workDir)) {
        CliOutput::warning("Repository ownership is dubious (untrusted repository).");
        CliOutput::error("Run 'exec repo-trust --repo <path>' to trust it, then retry.");
        CLogger::Error("Dubious ownership detected for {}", workDir);
        return {};
    }

    auto cloneFresh = [&]() -> bool {
        const auto candidates = orderedRepoCandidates(repoUrl, repoPreference_, gitOps,
            repoProbeTimeoutMs_);
        CliOutput::info("Cloning repository: " + repoUrl);
        std::string lastError;
        for (const auto& candidate : candidates) {
            if (cancelToken_.is_cancelled()) return false;
            CliOutput::info("Trying repository address: " + candidate);
            std::error_code ec;
            fs::remove_all(fs::u8path(workDir), ec);
            auto result = gitOps.clone(candidate, workDir, repoCloneTimeoutMs_);
            if (result.exitCode == 0) {
                if (candidate != repoUrl) {
                    CliOutput::warning("Primary repository address failed, using: " + candidate);
                }
                CliOutput::success("Repository cloned.");
                return true;
            }
            lastError = result.stderrOutput;
            if (lastError.find("detected dubious ownership") != std::string::npos) {
                CliOutput::warning("Source repository ownership is dubious (untrusted repository).");
                CliOutput::error("Run 'exec repo-trust --repo <path>' to trust it, then retry.");
                CLogger::Error("Dubious ownership detected for source of {}", repoUrl);
                return false;
            }
            CliOutput::warning("Address failed: " + candidate + " (" + lastError + ")");
        }
        CliOutput::error("Failed to clone repository: " + lastError);
        CLogger::Error("Clone failed for {}: {}", repoUrl, lastError);
        return false;
    };

    bool freshClone = false;
    bool isRepo = gitOps.isGitRepository(workDir);

    if (!isRepo) {
        if (!cloneFresh()) return {};
        freshClone = true;
    } else {
        CliOutput::info("Fetching latest changes...");
        if (cancelToken_.is_cancelled()) return {};
        auto result = gitOps.fetch(workDir);
        if (result.exitCode != 0) {
            CliOutput::warning("Cache fetch failed: " + result.stderrOutput);
            CliOutput::warning("Cache is stale or broken; rebuilding it from scratch.");
            CLogger::Warn(
                "Cache repository fetch failed, re-cloning instead of using stale cache: {}",
                workDir);
            if (!cloneFresh()) return {};
            freshClone = true;
        }
    }

    if (!gitBranch.empty()) {
        CliOutput::info("Checking out branch: " + gitBranch);
        if (cancelToken_.is_cancelled()) return {};
        auto result = gitOps.checkout(workDir, gitBranch);
        if (result.exitCode != 0) {
            CliOutput::warning("Checkout failed: " + result.stderrOutput);
            if (!freshClone) {
                CliOutput::warning("Cache checkout failed; rebuilding the cache from scratch.");
                CLogger::Warn(
                    "Cache checkout failed, re-cloning instead of failing permanently: {}",
                    workDir);
                if (!cloneFresh()) return {};
                freshClone = true;
                if (cancelToken_.is_cancelled()) return {};
                result = gitOps.checkout(workDir, gitBranch);
            }
            if (result.exitCode != 0) {
                CliOutput::error("Failed to checkout branch " + gitBranch + ": "
                    + result.stderrOutput);
                return {};
            }
        }
    }

    return workDir;
}

std::string CliDispatcher::findWorkspaceJson(const std::string& workDir) const
{
    fs::path wsPath = fs::u8path(workDir) / "workspace.json";
    if (pathExists(wsPath)) {
        return wsPath.u8string();
    }
    return {};
}

std::string CliDispatcher::findBuildOutputDir(const std::string& workDir,
    const std::string& modpackBranch) const
{
    // sync_target 已废弃 (2026-08-05)，输出目录固定 .minecraft/versions/<branch>
    return (fs::u8path(workDir) / ".minecraft/versions" / modpackBranch).u8string();
}

int CliDispatcher::cmdBuild(const CliCommand& cmd)
{
    const std::string repoUrl = cmd.get("repo");
    const std::string modpackBranch = cmd.get("modpack");
    const std::string gitBranch = cmd.get("git-branch");
    const std::string exportFormat = cmd.get("format");
    const std::string exportPath = cmd.get("export");

    CliOutput::title("Build Modpack");
    if (repoUrl.empty()) {
        CliOutput::error("No repository URL specified. Use --repo <url>.");
        return 2;
    }
    if (modpackBranch.empty()) {
        CliOutput::error("No modpack branch specified. Use --modpack <branch>.");
        return 2;
    }
    CliOutput::info("Repository: " + repoUrl);
    CliOutput::info("Modpack branch: " + modpackBranch);
    if (!gitBranch.empty())
        CliOutput::info("Git branch: " + gitBranch);

    std::string fmt = exportFormat.empty() ? "mcbbs" : exportFormat;
    if (fmt != "mcbbs" && fmt != "modrinth" && fmt != "hmcl" && fmt != "nsum") {
        CliOutput::error("Unsupported format: " + fmt + ". Use mcbbs, modrinth, hmcl, or nsum.");
        return 2;
    }

    std::string workDir = ensureRepoCloned(repoUrl, gitBranch);
    if (workDir.empty()) return 1;

    if (cancelToken_.is_cancelled()) {
        CliOutput::warning("Build cancelled by user.");
        return 0;
    }

    std::string wsJson = findWorkspaceJson(workDir);
    if (wsJson.empty()) {
        CliOutput::error("workspace.json not found in repository root.");
        return 1;
    }

    NeoBuild::ModpackExporter exporter;
    exporter.scanExporters((fs::u8path(exeDir()) / "exporters").u8string());
    NeoCore::IModpackExporter* plugin = exporter.exporterForFormat(fmt);
    if (!plugin) {
        CliOutput::error("Exporter plugin not found for format: " + fmt);
        return 1;
    }

    NeoCore::BuildTarget target;
    target.workspace_path = workDir;
    target.workspace_json = wsJson;
    target.cache_dir = NeoBuild::getCacheDir();
    target.branch = modpackBranch;
    target.sync_to_directory = (fmt == "hmcl");
    target.git_branch = gitBranch;
    fillExportMetadata(target.metadata, wsJson);
    target.metadata.extra["branch"] = modpackBranch;
    target.metadata.extra["git_branch"] = gitBranch;
    target.metadata.extra["branch_type"] = branchTypeOf(wsJson, modpackBranch);
    target.metadata.extra["core"] = branchCoreOf(wsJson, modpackBranch);
    // 包内记录用户给定的仓库地址（而不是本地缓存路径），否则客户端会同步到过期缓存。
    std::string exportRepo = repoUrl;
    if (exportRepo.empty() || pathIsDir(fs::u8path(exportRepo))) {
        const std::string remote = workspaceRemoteOf(wsJson);
        if (!remote.empty()) exportRepo = remote;
    }
    if (exportRepo.empty()) exportRepo = workDir;
    target.metadata.extra["repo"] = exportRepo;
    target.metadata.extra["repo_urls"] = repoUrlsOf(wsJson, exportRepo);
target.metadata.extra["git_commit"] = gitHeadOf(workDir, gitPath_);
    target.metadata.extra["default_branch"] = defaultBranchOf(wsJson);
    {
        std::string embed = cmd.get("embed-patterns");
        if (embed.empty()) embed = cmd.get("embed");
        if (!embed.empty()) target.metadata.extra["embed_patterns"] = embed;
    }

    if (target.sync_to_directory) {
        if (!exportPath.empty()) {
            target.output_path = exportPath;
        } else {
            target.output_path = findBuildOutputDir(workDir, modpackBranch);
        }
        if (target.output_path.empty()) {
            CliOutput::error("Cannot resolve sync target directory from workspace.json.");
            return 1;
        }
    } else {
        target.output_path = (fs::u8path(workDir) / ".minecraft" / "versions").u8string();
    }

    StagingCleanup stagingCleanup{stagingPathOf(target)};

    CliBuildProgress progress(&cancelToken_);
    CliOutput::info("Starting build...");
    auto result = plugin->build_modpack(target, &progress, &cancelToken_);

    if (cancelToken_.is_cancelled()) {
        CliOutput::warning("Build cancelled by user.");
        return 0;
    }

    if (!result.success) {
        CliOutput::error("Build failed: " + result.errorMessage);
        CLogger::Error("Build failed for {}: {}",
            modpackBranch, result.errorMessage);
        return 1;
    }

    CliOutput::success("Build completed successfully.");
    CliOutput::info("Output directory: " + result.outputDir);
    CliOutput::info(std::to_string(result.syncedFiles) + " files synced, "
        + std::to_string(result.failedFiles) + " failed.");

    for (const auto& w : result.warnings) {
        CliOutput::warning(w);
    }

    if (target.sync_to_directory) {
        applyMclhrStore(result.outputDir);
    }

    if (!target.sync_to_directory && !exportPath.empty()) {
        CliOutput::info("Exporting to: " + exportPath);
        if (!plugin->export_modpack(result.outputDir, exportPath, target.metadata)) {
            CliOutput::error("Export failed.");
            return 1;
        }
        CliOutput::success("Exported to: " + exportPath);
    }

    return 0;
}

int CliDispatcher::cmdExport(const CliCommand& cmd)
{
    const std::string exportPath = cmd.get("export");
    const std::string exportFormat = cmd.get("format");
    const std::string repoUrl = cmd.get("repo");
    const std::string modpackBranch = cmd.get("modpack");
    const std::string gitBranch = cmd.get("git-branch");

    CliOutput::title("Export Modpack");

    if (exportPath.empty()) {
        CliOutput::error("No export path specified. Use --export <path>.");
        return 2;
    }
    if (exportFormat.empty()) {
        CliOutput::error("No export format specified. Use --format <mcbbs|modrinth|hmcl>.");
        return 2;
    }

    std::string fmt = exportFormat;
    if (fmt != "mcbbs" && fmt != "modrinth" && fmt != "hmcl" && fmt != "nsum") {
        CliOutput::error("Unsupported format: " + fmt + ". Use mcbbs, modrinth, hmcl, or nsum.");
        return 2;
    }

    std::string workDir;
    std::string buildOutputDir;
    NeoCore::ExportMetadata builtMeta;
    bool hasBuiltMeta = false;

    if (!repoUrl.empty() && !modpackBranch.empty()) {
        workDir = ensureRepoCloned(repoUrl, gitBranch);
        if (workDir.empty()) return 1;

        if (cancelToken_.is_cancelled()) {
            CliOutput::warning("Export cancelled by user.");
            return 0;
        }

        std::string wsJson = findWorkspaceJson(workDir);
        if (wsJson.empty()) {
            CliOutput::error("workspace.json not found in repository root.");
            return 1;
        }

        NeoBuild::ModpackExporter exporter;
        exporter.scanExporters((fs::u8path(exeDir()) / "exporters").u8string());
        NeoCore::IModpackExporter* plugin = exporter.exporterForFormat(fmt);
        if (!plugin) {
            CliOutput::error("Exporter plugin not found for format: " + fmt);
            return 1;
        }

        NeoCore::BuildTarget target;
        target.workspace_path = workDir;
        target.workspace_json = wsJson;
        target.cache_dir = NeoBuild::getCacheDir();
        target.branch = modpackBranch;
        target.sync_to_directory = (fmt == "hmcl");
        target.git_branch = gitBranch;
        fillExportMetadata(target.metadata, wsJson);
        target.metadata.extra["branch"] = modpackBranch;
        target.metadata.extra["git_branch"] = gitBranch;
        target.metadata.extra["branch_type"] = branchTypeOf(wsJson, modpackBranch);
        target.metadata.extra["core"] = branchCoreOf(wsJson, modpackBranch);
        if (!target.metadata.extra.contains("repo")
            || !target.metadata.extra["repo"].is_string()
            || target.metadata.extra["repo"].get<std::string>().empty()) {
            std::string exportRepo = workspaceRemoteOf(wsJson);
        if (exportRepo.empty()) exportRepo = workDir;
        target.metadata.extra["repo"] = exportRepo;
        target.metadata.extra["repo_urls"] = repoUrlsOf(wsJson, exportRepo);
        }
        target.metadata.extra["git_commit"] = gitHeadOf(workDir, gitPath_);
        target.metadata.extra["default_branch"] = defaultBranchOf(wsJson);
        {
            std::string embed = cmd.get("embed-patterns");
        if (embed.empty()) embed = cmd.get("embed");
            if (!embed.empty()) target.metadata.extra["embed_patterns"] = embed;
        }

        if (target.sync_to_directory) {
            if (!exportPath.empty()) {
                target.output_path = exportPath;
            } else {
                target.output_path = findBuildOutputDir(workDir, modpackBranch);
            }
            if (target.output_path.empty()) {
                CliOutput::error("Cannot resolve sync target directory from workspace.json.");
                return 1;
            }
        } else {
            target.output_path = (fs::u8path(workDir) / ".minecraft" / "versions").u8string();
        }

        StagingCleanup stagingCleanup{stagingPathOf(target)};

        CliBuildProgress progress(&cancelToken_);
        CliOutput::info("Building before export...");
        auto buildResult = plugin->build_modpack(target, &progress, &cancelToken_);

        if (cancelToken_.is_cancelled()) {
            CliOutput::warning("Export cancelled by user.");
            return 0;
        }

        if (!buildResult.success) {
            CliOutput::error("Build failed: " + buildResult.errorMessage);
            return 1;
        }

        buildOutputDir = buildResult.outputDir;
        builtMeta = target.metadata;
        hasBuiltMeta = true;
        CliOutput::success("Build complete. Exporting...");
    } else {
        CliOutput::info("Standalone export mode. Searching for workspace...");

        if (!repoUrl.empty()) {
            workDir = resolveWorkDir(repoUrl);
        } else if (pathExists(fs::current_path() / "workspace.json")) {
            workDir = fs::current_path().u8string();
        } else if (pathExists(fs::current_path().parent_path() / "workspace.json")) {
            workDir = fs::current_path().parent_path().u8string();
        }

        if (workDir.empty()) {
            CliOutput::error(
                "No workspace found. Provide --repo <url> or run from a workspace directory.");
            return 1;
        }

        if (!modpackBranch.empty()) {
            buildOutputDir = findBuildOutputDir(workDir, modpackBranch);
        } else {
            CliOutput::warning("No --modpack specified. Searching for any built output...");
            fs::path versionsDir = fs::u8path(workDir) / ".minecraft" / "versions";
            if (pathExists(versionsDir)) {
                for (const auto& entry : fs::directory_iterator(versionsDir)) {
                    if (entry.is_directory()
                        && entry.path().filename().u8string().find(".cache") == std::string::npos
                        && pathExists(entry.path() / "mods")) {
                        buildOutputDir = entry.path().u8string();
                        break;
                    }
                }
            }
        }

        if (buildOutputDir.empty() || !pathExists(buildOutputDir)) {
            CliOutput::error("No previously-built output found. Build first with --repo --modpack.");
            return 1;
        }

        CliOutput::info("Using workspace: " + workDir);
        CliOutput::info("Using build output: " + buildOutputDir);
    }

    NeoBuild::ModpackExporter exporter;
    std::string exportersDir = (fs::u8path(exeDir()) / "exporters").u8string();
    exporter.scanExporters(exportersDir);

    NeoCore::ExportMetadata meta;
    if (hasBuiltMeta) {
        meta = builtMeta;
    } else {
        meta.name = "NeoServer";
        meta.version = "1.0";
        meta.game_version = "1.21.4";
    }

    if (!workDir.empty()) {
        fillExportMetadata(meta, findWorkspaceJson(workDir));
    }

    if (fmt == "hmcl") {
        CliOutput::success("Workspace sync completed: " + buildOutputDir);
        return 0;
    }

    if (!exporter.exportModpack(fmt, buildOutputDir, exportPath, meta, &cancelToken_)) {
        CliOutput::error("Export failed for format: " + fmt);
        return 1;
    }

    CliOutput::success("Export completed: " + exportPath);
    return 0;
}

int CliDispatcher::cmdListBranches(const CliCommand& cmd)
{
    const std::string repoUrl = cmd.get("repo");
    const std::string gitBranch = cmd.get("git-branch");

    CliOutput::title("Git Branches");

    if (repoUrl.empty()) {
        CliOutput::error("No repository URL specified. Use --repo <url>.");
        return 2;
    }

    std::string workDir = ensureRepoCloned(repoUrl, gitBranch);
    if (workDir.empty()) return 1;

    NeoWorkspace::GitOperations gitOps;
    auto result = gitOps.listBranches(workDir);
    if (result.exitCode != 0) {
        result = gitOps.listRemoteBranches(workDir);
        if (result.exitCode != 0) {
            CliOutput::error("Failed to list branches: " + result.stderrOutput);
            return 1;
        }
    }

    std::istringstream stream(result.stdoutOutput);
    std::string line;
    std::vector<std::string> branches;

    while (std::getline(stream, line)) {
        while (!line.empty() && (line[0] == ' ' || line[0] == '*'))
            line.erase(0, 1);
        if (line.empty()) continue;
        if (line.find("->") != std::string::npos) continue;
        if (line.find("origin/") == 0) line.erase(0, 7);
        if (line.find("remotes/") == 0) {
            auto pos = line.find('/', 8);
            if (pos != std::string::npos)
                line = line.substr(pos + 1);
        }
        branches.push_back(line);
    }

    std::sort(branches.begin(), branches.end());
    auto last = std::unique(branches.begin(), branches.end());
    branches.erase(last, branches.end());

    if (cmd.json) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& b : branches) arr.push_back(b);
        CliOutput::jsonBlock({{"category", "info"},
            {"command", "git-branches"}, {"data", {{"count", branches.size()}, {"branches", arr}}}});
        return 0;
    }

    std::vector<std::vector<std::string>> rows;
    for (const auto& b : branches) {
        rows.push_back({b});
    }

    CliOutput::table({"Branch"}, rows);
    CliOutput::info(std::to_string(branches.size()) + " branches found.");
    return 0;
}

int CliDispatcher::cmdListModpacks(const CliCommand& cmd)
{
    const std::string repoUrl = cmd.get("repo");
    const std::string gitBranch = cmd.get("git-branch");

    CliOutput::title("Modpack Branches");

    if (repoUrl.empty()) {
        CliOutput::error("No repository URL specified. Use --repo <url>.");
        return 2;
    }

    std::string workDir = ensureRepoCloned(repoUrl, gitBranch);
    if (workDir.empty()) return 1;

    std::string wsJson = findWorkspaceJson(workDir);
    if (wsJson.empty()) {
        CliOutput::error("workspace.json not found in repository root.");
        return 1;
    }

    NeoWorkspace::WorkspaceManager wm;
    if (!wm.loadFromFile(wsJson)) {
        CliOutput::error("Failed to parse workspace.json.");
        return 1;
    }

    auto branches = wm.branches();
    const std::string wsMinecraft = wm.minecraftVersion();
    const std::string wsModloader = wm.modloader();
    const std::string wsLoaderVersion = wm.modloaderVersion();

    if (cmd.json) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& b : branches) {
            nlohmann::json item = branchConfigToJson(b);
            if (item["game_version"].get<std::string>().empty()) {
                item["game_version"] = wsMinecraft;
            }
            if (item["modloader"].get<std::string>().empty()) {
                item["modloader"] = wsModloader;
            }
            if (item["modloader_version"].get<std::string>().empty()) {
                item["modloader_version"] = wsLoaderVersion;
            }
            arr.push_back(item);
        }
        CliOutput::jsonBlock({{"category", "info"},
            {"command", "modpacks"}, {"data", {{"count", branches.size()}, {"branches", arr}}}});
        return 0;
    }

    std::vector<std::string> headers = {"Branch", "Parent", "Game Version", "Modloader", "Hidden", "Description"};
    std::vector<std::vector<std::string>> rows;

    for (const auto& b : branches) {
        rows.push_back({
            b.name,
            b.parent.empty() ? "(root)" : b.parent,
            b.gameVersion,
            b.modloader + " " + b.modloaderVersion,
            b.hidden ? "yes" : "no",
            b.description
        });
    }

    CliOutput::table(headers, rows);
    CliOutput::info(std::to_string(branches.size()) + " modpack branches found.");
    return 0;
}

int CliDispatcher::cmdStatus(const CliCommand& cmd)
{
    const std::string repoUrl = cmd.get("repo");
    const std::string modpackBranch = cmd.get("modpack");

    CliOutput::title("Workspace Status");

    if (repoUrl.empty()) {
        CliOutput::error("No repository URL specified. Use --repo <url>.");
        return 2;
    }

    std::string workDir = resolveWorkDir(repoUrl);
    NeoWorkspace::GitOperations gitOps;

    if (!gitOps.isGitRepository(workDir)) {
        if (cmd.json) {
            CliOutput::jsonBlock({{"category", "info"}, {"command", "status"},
                {"data", {{"cloned", false}, {"workdir", workDir}, {"repo", repoUrl}}}});
            return 0;
        }
        CliOutput::info("Repository not cloned locally.");
        CliOutput::info("Run exec build --repo " + repoUrl
            + " --modpack <branch> to clone and build.");
        return 0;
    }

    std::string wsJson = findWorkspaceJson(workDir);
    if (wsJson.empty()) {
        CliOutput::error("workspace.json not found.");
        return 1;
    }

    NeoWorkspace::WorkspaceManager wm;
    if (!wm.loadFromFile(wsJson)) {
        CliOutput::error("Failed to parse workspace.json.");
        return 1;
    }

    nlohmann::json data;
    data["workdir"] = workDir;
    data["workspace"] = wm.workspaceName();
    data["minecraft_version"] = wm.minecraftVersion();
    data["modloader"] = wm.modloader();
    data["git_remote"] = wm.gitRemote();
    data["default_branch"] = wm.defaultBranch();
    data["cloned"] = true;

    auto statusResult = gitOps.status(workDir);
    if (statusResult.exitCode == 0) {
        std::string statusText;
        statusText.reserve(statusResult.stdoutOutput.size());
        for (char c : statusResult.stdoutOutput) {
            statusText.push_back(c == '\0' ? '\n' : c);
        }
        data["git_status"] = statusText;
    }

    auto revResult = gitOps.revParse(workDir, "HEAD");
    if (revResult.exitCode == 0) {
        data["head"] = revResult.stdoutOutput.substr(0,
            revResult.stdoutOutput.find('\n'));
    }

    auto countResult = gitOps.lsFiles(workDir);
    if (countResult.exitCode == 0) {
        std::istringstream iss(countResult.stdoutOutput);
        int fileCount = 0;
        std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty()) ++fileCount;
        }
        data["tracked_files"] = fileCount;
    }

    if (!modpackBranch.empty()) {
        nlohmann::json mb;
        mb["branch"] = modpackBranch;
        auto chain = wm.branchInheritanceChain(modpackBranch);
        mb["inheritance_chain"] = chain;
        auto bcfg = wm.findBranch(modpackBranch);
        if (!bcfg.name.empty()) {
            mb["game_version"] = bcfg.gameVersion;
            mb["modloader"] = bcfg.modloader;
            mb["modloader_version"] = bcfg.modloaderVersion;
        }
        std::string outputDir = findBuildOutputDir(workDir, modpackBranch);
        if (!outputDir.empty() && pathExists(outputDir)) {
            mb["built_output"] = outputDir;
            int fileCount = 0;
            for (const auto& e : fs::recursive_directory_iterator(fs::u8path(outputDir))) {
                if (e.is_regular_file()) ++fileCount;
            }
            mb["output_files"] = fileCount;
        }
        data["modpack"] = mb;
    }

    if (cmd.json) {
        CliOutput::jsonBlock({{"category", "info"}, {"command", "status"}, {"data", data}});
        return 0;
    }

    CliOutput::info("Workspace: " + wm.workspaceName());
    CliOutput::info("Minecraft: " + wm.minecraftVersion());
    CliOutput::info("Modloader: " + wm.modloader());
    CliOutput::info("Remote: " + wm.gitRemote());
    CliOutput::info("Default branch: " + wm.defaultBranch());

    if (data.contains("git_status")) {
        CliOutput::separator();
        CliOutput::info("Git status:");
        CliOutput::info(data["git_status"].get<std::string>());
    }

    if (data.contains("head")) {
        CliOutput::info("HEAD: " + data["head"].get<std::string>());
    }

    if (data.contains("tracked_files")) {
        CliOutput::info("Tracked files: " + std::to_string(data["tracked_files"].get<int>()));
    }

    if (!modpackBranch.empty()) {
        CliOutput::separator();
        CliOutput::info("Modpack branch: " + modpackBranch);

        auto chain = wm.branchInheritanceChain(modpackBranch);
        if (!chain.empty()) {
            std::string chainStr = chain[0];
            for (size_t i = 1; i < chain.size(); ++i)
                chainStr += " -> " + chain[i];
            CliOutput::info("Inheritance chain: " + chainStr);
        }

        auto bcfg = wm.findBranch(modpackBranch);
        if (!bcfg.name.empty()) {
            CliOutput::info("Game version: " + bcfg.gameVersion);
            CliOutput::info("Modloader: " + bcfg.modloader + " " + bcfg.modloaderVersion);
        }

        std::string outputDir = findBuildOutputDir(workDir, modpackBranch);
        if (!outputDir.empty() && pathExists(outputDir)) {
            CliOutput::success("Built output exists: " + outputDir);
            if (data.contains("modpack") && data["modpack"].contains("output_files")) {
                CliOutput::info("Output files: "
                    + std::to_string(data["modpack"]["output_files"].get<int>()));
            }
        } else {
            CliOutput::warning("No built output found. Run build first.");
        }
    }

    return 0;
}

int CliDispatcher::cmdSyncServerConfig(const CliCommand& cmd)
{
    const std::string saveWorld = cmd.get("save");
    const std::string repoUrl = cmd.get("repo");
    const std::string gitBranch = cmd.get("git-branch");

    CliOutput::title("Sync Server Config");

    if (saveWorld.empty()) {
        CliOutput::error("No save world specified. Use --save <world_name>.");
        return 2;
    }

    fs::path savesDir;
    if (!repoUrl.empty()) {
        std::string workDir = resolveWorkDir(repoUrl);
        if (!NeoWorkspace::GitOperations().isGitRepository(workDir)) {
            CliOutput::error("Repository not cloned. Clone first.");
            return 1;
        }
        savesDir = fs::u8path(workDir) / ".minecraft" / "saves";
    } else {
        fs::path cwd = fs::current_path();
        for (const auto& candidate : {
            cwd / ".minecraft" / "saves",
            cwd / "saves",
            cwd.parent_path() / ".minecraft" / "saves"}) {
            if (pathExists(candidate)) {
                savesDir = candidate;
                break;
            }
        }
        if (savesDir.empty()) {
            savesDir = cwd / "saves";
        }
    }

    fs::path worldPath = savesDir / saveWorld;
    if (!pathExists(worldPath)) {
        CliOutput::error("Save world not found: " + worldPath.u8string());
        return 1;
    }

    NeoBuild::ServerConfigSync sync;
    std::string repoConfigPath;
    std::string branchName;
    if (!repoUrl.empty()) {
        repoConfigPath = resolveWorkDir(repoUrl);
        branchName = gitBranch;
        if (branchName.empty()) {
            auto br = NeoWorkspace::GitOperations().currentBranch(repoConfigPath);
            if (br.exitCode == 0) {
                branchName = br.stdoutOutput;
                branchName.erase(
                    std::remove_if(branchName.begin(), branchName.end(),
                        [](char c) { return c == '\r' || c == '\n'; }),
                    branchName.end());
            }
        }
    }

    if (!sync.init(savesDir.u8string(), repoConfigPath, branchName)) {
        CliOutput::error("Failed to initialize server config sync.");
        return 1;
    }

    if (!sync.hasRules()) {
        CliOutput::warning("No serverconfig rules found for branch: "
            + (branchName.empty() ? std::string("(unknown)") : branchName));
        return 0;
    }

    CliOutput::info("Scanning server configs for world: " + saveWorld);
    auto entries = sync.scanServerConfigs();

    std::vector<NeoBuild::ServerConfigEntry> worldEntries;
    for (const auto& e : entries) {
        if (e.worldName == saveWorld) {
            worldEntries.push_back(e);
        }
    }

    if (worldEntries.empty()) {
        CliOutput::info("No server config files found in world: " + saveWorld);
        return 0;
    }

    CliOutput::info("Syncing " + std::to_string(worldEntries.size()) + " config files...");

    int synced = 0;
    int failed = 0;
    for (size_t i = 0; i < worldEntries.size(); ++i) {
        if (cancelToken_.is_cancelled()) {
            CliOutput::warning("Sync cancelled by user.");
            return 0;
        }

        const auto& entry = worldEntries[i];
        int pct = static_cast<int>(((i + 1) * 100) / worldEntries.size());
        CliOutput::progress(pct, entry.relativePath);

        if (sync.syncConfig(entry, &cancelToken_)) {
            ++synced;
        } else {
            ++failed;
            CliOutput::warning("Failed to sync: " + entry.relativePath);
        }
    }

    if (failed > 0) {
        CliOutput::warning(
            "Synced " + std::to_string(synced) + " / " + std::to_string(worldEntries.size())
            + " files. " + std::to_string(failed) + " failed.");
    } else {
        CliOutput::success("All " + std::to_string(synced) + " config files synced.");
    }

    return failed > 0 ? 1 : 0;
}

} // namespace NeoCLI
