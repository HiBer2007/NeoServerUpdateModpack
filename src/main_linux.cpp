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

namespace fs = std::filesystem;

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
    const std::string exeDir = QCoreApplication::applicationDirPath().toStdString();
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
           << QCoreApplication::applicationDirPath().toStdString() << std::endl;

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
