#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include <cli_dispatcher.h>
#include <cli_output.h>
#include <git_operations.h>
#include <logger.h>

#include "install_config.h"

#include <csignal>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <execinfo.h>
#endif

namespace fs = std::filesystem;

static char g_crashDir[4096] = {0};

static void crashSignalHandler(int sig)
{
    char path[4300];
    std::snprintf(path, sizeof(path), "%s/crash-%d.txt", g_crashDir, static_cast<int>(getpid()));
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        const char* name = "UNKNOWN";
        switch (sig) {
        case SIGSEGV: name = "SIGSEGV"; break;
        case SIGABRT: name = "SIGABRT"; break;
        case SIGBUS:  name = "SIGBUS"; break;
        case SIGFPE:  name = "SIGFPE"; break;
        case SIGILL:  name = "SIGILL"; break;
        default: break;
        }
        const char* text = "NSUM Linux CLI crash\nsignal: ";
        (void)!write(fd, text, std::strlen(text));
        (void)!write(fd, name, std::strlen(name));
        (void)!write(fd, "\n", 1);
#ifdef __linux__
        void* frames[64];
        int count = backtrace(frames, 64);
        backtrace_symbols_fd(frames, count, fd);
#endif
        close(fd);
    }
    _exit(128 + sig);
}

static void installCrashHandler()
{
    std::string dir = QCoreApplication::applicationDirPath().toUtf8().toStdString() + "/crash-report";
    std::snprintf(g_crashDir, sizeof(g_crashDir), "%s", dir.c_str());
    mkdir(g_crashDir, 0755);
    struct sigaction action;
    std::memset(&action, 0, sizeof(action));
    action.sa_handler = crashSignalHandler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESETHAND;
    for (int sig : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL}) {
        sigaction(sig, &action, nullptr);
    }
}

static void printBanner(std::ostream& os = std::cout)
{
    os << "    _   _______ __  ____  ___\n";
    os << "   / | / / ___// / / /  |/  /\n";
    os << "  /  |/ /\\__ \\/ / / / /|_/ /\n";
    os << " / /|  /___/ / /_/ / /  / /\n";
    os << "/_/ |_//____/\\____/_/  /_/ \n";
    os << "NeoServerUpdateModpack [" << NSUM_EXTERNAL_VERSION << "]"
       << "\uff08\u5185\u90e8\u7248\u672c\u53f7\uff1a" << NSUM_INTERNAL_VERSION << "\uff09"
       << " build=" << NSUM_FULL_VERSION << "\n\n";
}

static bool verifyRuntimeEnvironment(bool quiet)
{
    std::vector<std::string> missing;
    const std::string exeDir = QCoreApplication::applicationDirPath().toUtf8().toStdString();
    auto checkDir = [&](const std::string& dir, const std::string& desc) {
        if (!fs::exists(fs::u8path(dir)) || !fs::is_directory(fs::u8path(dir))) {
            missing.push_back("[" + desc + "] Directory not found: " + dir);
        }
    };
    checkDir(exeDir + "/parsers", "Config Parsers");
    checkDir(exeDir + "/pointers", "Pointer Resolvers");
    checkDir(exeDir + "/exporters", "Modpack Exporters");
    for (const auto& message : missing) {
        CLogger::Warn("{}", message);
        if (!quiet) std::cerr << "[WARN] " << message << std::endl;
    }
    return missing.empty();
}

int main(int argc, char* argv[])
{
    bool jsonMode = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--json") {
            jsonMode = true;
            break;
        }
    }
    std::ostream& cliOut = jsonMode ? std::cerr : std::cout;

    NeoCLI::ArgParser parser;
    NeoCLI::CliCommand cmd = parser.parse(argc, argv);

    if (!cmd.error.empty()) {
        std::cerr << "Unknown command: '" << cmd.error << "'. Use --help for usage." << std::endl;
        return 2;
    }
    if (cmd.category == NeoCLI::CliCategory::Version) {
        parser.printVersion();
        return 0;
    }
    if (cmd.category == NeoCLI::CliCategory::Help
        || (cmd.help && cmd.category == NeoCLI::CliCategory::None)) {
        parser.printHelp();
        return 0;
    }
    if (cmd.help) {
        parser.printHelp(cmd.category);
        return 0;
    }
    if (cmd.category == NeoCLI::CliCategory::Flow && cmd.verb == "gui") {
        std::cerr << "flow gui is not available in the Linux CLI build. Use 'flow console'." << std::endl;
        return 2;
    }

    QCoreApplication app(argc, argv);
    app.setApplicationName("NeoServerUpdateModpack");
    installCrashHandler();

    CLogger::Init("builder.log", "builder");
    CLogger::Info("NSUM build info: mode=linux-cli external={} internal={} full={} git={}",
        NSUM_EXTERNAL_VERSION, NSUM_INTERNAL_VERSION, NSUM_FULL_VERSION, NSUM_GIT_COMMIT);

    auto cfg = InstallConfig::load();
    if (!cfg.valid) {
        std::cerr << cfg.errorMsg << std::endl;
        CLogger::Error("{}", cfg.errorMsg);
        return 1;
    }
    NeoWorkspace::GitOperations::SetDefaultGitPath(cfg.gitPath);

    cliOut << "[INIT] NSUM [" << NSUM_EXTERNAL_VERSION << "]"
           << "\uff08\u5185\u90e8\u7248\u672c\u53f7\uff1a" << NSUM_INTERNAL_VERSION
           << "\uff09 git=" << NSUM_GIT_COMMIT << std::endl;
    cliOut << "[INIT] Git: " << cfg.gitPath << " ("
           << (cfg.useSystemGit ? "system" : "bundled") << ")" << std::endl;
    cliOut << "[INIT] Working directory: "
           << QCoreApplication::applicationDirPath().toUtf8().toStdString() << std::endl;

    verifyRuntimeEnvironment(false);

    if (!cmd.silent) {
        printBanner(jsonMode ? std::cerr : std::cout);
    }

    NeoCLI::CliDispatcher dispatcher;
    dispatcher.setGitConfig(cfg.gitPath, cfg.useSystemGit);
    cliOut << "[EXEC] Starting " << NeoCLI::ArgParser::categoryName(cmd.category)
           << " " << cmd.verb << "..." << std::endl;
    return dispatcher.dispatch(cmd);
}
