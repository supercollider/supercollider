#pragma once

#include "boost/program_options.hpp"
#include <string>
#include <string_view>
#include <array>
#include <optional>
#include "SC_TerminalClient.h"

namespace po = boost::program_options;

namespace SC_CLI {

enum class Flag {
    // generic options
    Help,
    Version,

    // sclang options
    RuntimeDirectory,
    Daemon,
    HeapGrowth,
    YamlConfig,
    HeapSize,
    CallRun,
    CallStop,
    Port,
    IDE,

    // language config options
    IncludePath,
    ExcludePath,
    PostInlineWarnings,
    ExcludeDefaultPaths,
    ExcludeExtensionPaths,
    DisableQuarks,
    NoYamlConfig,
};

constexpr std::optional<char> cliFlagShortName(Flag flag) {
    switch (flag) {
    case Flag::Help:
        return 'h';
    case Flag::Version:
        return 'v';
    case Flag::RuntimeDirectory:
        return 'd';
    case Flag::Daemon:
        return 'D';
    case Flag::HeapGrowth:
        return 'g';
    case Flag::YamlConfig:
        return 'l';
    case Flag::HeapSize:
        return 'm';
    case Flag::CallRun:
        return 'r';
    case Flag::CallStop:
        return 's';
    case Flag::Port:
        return 'u';
    case Flag::IDE:
        return 'i';

    case Flag::ExcludeDefaultPaths:
        return 'a';
    default:
        return {};
    }
}

/** Translates a flag to its cli flag name */
constexpr std::string_view cliFlagName(Flag flag) {
    switch (flag) {
    case Flag::Help:
        return "help";
    case Flag::Version:
        return "version";

    case Flag::RuntimeDirectory:
        return "runtime-directory";
    case Flag::Daemon:
        return "daemon";
    case Flag::HeapGrowth:
        return "heap-growth";
    case Flag::YamlConfig:
        return "yaml-config";
    case Flag::HeapSize:
        return "heap-size";
    case Flag::CallRun:
        return "call-run";
    case Flag::CallStop:
        return "call-stop";
    case Flag::Port:
        return "port";
    case Flag::IDE:
        return "ide";

    case Flag::IncludePath:
        return "include-path";
    case Flag::ExcludePath:
        return "exclude-path";
    case Flag::PostInlineWarnings:
        return "post-inline-warnings";
    case Flag::ExcludeDefaultPaths:
        return "exclude-default-paths";
    case Flag::ExcludeExtensionPaths:
        return "exclude-extension-paths";
    case Flag::DisableQuarks:
        return "disable-quarks";
    case Flag::NoYamlConfig:
        return "no-yaml-config";

        // no default in order to break compilation if option is added w/o a string translation
    }
    return {};
}

/** Translates a flag to its ENV name. */
constexpr std::optional<std::string_view> envName(Flag flag) {
    switch (flag) {
    case Flag::RuntimeDirectory:
        return "SCLANG_RUNTIME_DIRECTORY";
    case Flag::Daemon:
        return "SCLANG_DAEMON";
    case Flag::HeapGrowth:
        return "SCLANG_HEAP_GROWTH";
    case Flag::YamlConfig:
        return "SCLANG_YAML_CONFIG";
    case Flag::HeapSize:
        return "SCLANG_HEAP_SIZE";
    case Flag::CallRun:
        return "SCLANG_CALL_RUN";
    case Flag::CallStop:
        return "SCLANG_CALL_STOP";
    case Flag::Port:
        return "SCLANG_PORT";
    case Flag::IDE:
        return "SCLANG_IDE";

    case Flag::IncludePath:
        return "SCLANG_INCLUDE_PATH";
    case Flag::ExcludePath:
        return "SCLANG_EXCLUDE_PATH";
    case Flag::PostInlineWarnings:
        return "SCLANG_POST_INLINE_WARNINGS";
    case Flag::ExcludeDefaultPaths:
        return "SCLANG_EXCLUDE_DEFAULT_PATHS";
    case Flag::ExcludeExtensionPaths:
        return "SCLANG_EXCLUDE_EXTENSION_PATHS";
    case Flag::DisableQuarks:
        return "SCLANG_DISABLE_QUARKS";
    case Flag::NoYamlConfig:
        return "SCLANG_NO_YAML_CONFIG";

        // help and version are not represented via env flag
    case Flag::Help:
        return {};
    case Flag::Version:
        return {};
    }
    return {};
}

/** All flags which can be set via env variables */
constexpr std::array kEnvFlags = {
    Flag::RuntimeDirectory,
    Flag::Daemon,
    Flag::HeapGrowth,
    Flag::YamlConfig,
    Flag::HeapSize,
    Flag::CallRun,
    Flag::CallStop,
    Flag::Port,
    Flag::IDE,

    Flag::IncludePath,
    Flag::ExcludePath,
    Flag::PostInlineWarnings,
    Flag::ExcludeDefaultPaths,
    Flag::ExcludeExtensionPaths,
    Flag::DisableQuarks,
    Flag::NoYamlConfig,
};

static_assert(
    []() {
        for (auto flag : kEnvFlags) {
            if (!envName(flag).has_value()) {
                return false;
            }
        }
        return true;
    }(),
    "every flag in kEnvFlags needs to provide an envName");

class CLIOptions {
public:
    std::optional<int> parse(int argc, char* argv[], SC_TerminalClient::Options& terminalOptions);

    std::string mInputFile;
    std::vector<std::string> mScArgs;
    int mParentPid = 0;

private:
    bool mParsingFailed = false;
    bool mPrintHelp = false;
    bool mPrintVersion = false;

    po::options_description buildGenericDescription();
    po::options_description buildTerminalDescription(SC_TerminalClient::Options& terminalOptions);
    po::options_description buildLanguageConfigDescription(SC_TerminalClient::Options& terminalOptions);

    static void parseLanguageConfig(po::variables_map& vm);

    static int parseMemoryString(const std::string& input);
    static std::string convertMemoryInteger(int memSize);
    static bool storeEnvironmentVariables(const po::options_description& desc, po::variables_map& vm);

    bool mExcludeDefaultPathsFlag = false;
    bool mExcludeExtensionPathsFlag = false;
};
}
