#include "boost/program_options.hpp"
#include <iostream>
#include <string>
#include "SC_TerminalClient.h"
#include "SC_CLIOptions.hpp"

#include <SC_Filesystem.hpp>
#include <SC_LanguageConfig.hpp>
#include <SC_Version.hpp>

namespace po = boost::program_options;

namespace {
using namespace SC_CLI;

/** Boost identifies internally flags through their "long-names",
 *  though we need to append short names to certain methods as well,
 *  e.g. \code ide,i\endcode */
std::string cliFlagCombinedName(Flag flag) {
    auto longFlag = cliFlagName(flag);
    if (auto shortFlag = cliFlagShortName(flag); shortFlag.has_value()) {
        std::string result;
        result.reserve(longFlag.size() + 2);
        result += longFlag;
        result += ',';
        result += *shortFlag;
        return result;
    }
    return std::string(longFlag);
}


#ifdef _WIN32
constexpr char pathSeparator = ';';
#else
constexpr char pathSeparator = ':';
#endif

/** Splits paths of env variables, e.g. \c SCLANG_INCLUDE_PATH.
 *  I.e. \c "/foo:/bar" becomes \code ["/foo", "/bar"] \endcode */
std::vector<std::string> splitPathList(std::string_view rawPathList) {
    std::vector<std::string> result;
    size_t start = 0;
    while (start < rawPathList.size()) {
        size_t end = rawPathList.find(pathSeparator, start);
        if (end == std::string_view::npos) {
            end = rawPathList.size();
        }
        if (end > start) {
            result.emplace_back(rawPathList.substr(start, end - start));
        }
        start = end + 1;
    }
    return result;
}

std::vector<std::string> envValueToTokens(Flag flag, const char* envValue) {
    if (envValue == nullptr || envValue[0] == '\0') {
        return {};
    }
    switch (flag) {
    case Flag::IncludePath:
    case Flag::ExcludePath:
        return splitPathList(envValue);
    default:
        return { std::string(envValue) };
    }
}
}

namespace SC_CLI {

/// parses the CLI - if the program should terminate after parsing it will return an exit code.
/// If parsing was successful and the program should continue it will return a std::nullopt .
std::optional<int> CLIOptions::parse(int argc, char* argv[], SC_TerminalClient::Options& terminalOptions) {
    po::options_description description("Interpreter for sclang (SuperCollider language)");

    auto genericDescription = buildGenericDescription();
    auto terminalDescription = buildTerminalDescription(terminalOptions);
    auto languageConfigDescription = buildLanguageConfigDescription(terminalOptions);

    // Hidden options, will be allowed both on command line and
    // in config file, but will not be shown to the user.
    po::options_description hiddenDescription("Hidden options");
    // clang-format off
    hiddenDescription.add_options()
        ("input-file", po::value<std::string>(&mInputFile), "input file")
        ("sc-args", po::value<std::vector<std::string>>(&mScArgs), "sc args")
        ("parent-pid", po::value(&mParentPid), "parent process PID")
    ;
    // clang-format on

    // positional options are declared here but captured via hidden description
    po::positional_options_description positionalOptions;
    positionalOptions.add("input-file", 1);
    positionalOptions.add("sc-args", -1);

    po::options_description cmdLineOptions;
    cmdLineOptions.add(genericDescription)
        .add(terminalDescription)
        .add(hiddenDescription)
        .add(languageConfigDescription);

    // everything after the script path goes to the script as is, even if it starts with a dash
    auto scriptArgsParser = [](std::vector<std::string>& args) {
        std::vector<po::option> result;
        if (!args.front().empty() && args.front()[0] == '-') {
            return result;
        }
        for (const auto& arg : args) {
            po::option opt;
            opt.value.push_back(arg);
            opt.original_tokens.push_back(arg);
            result.push_back(opt);
        }
        args.clear();
        return result;
    };

    po::variables_map vm;
    try {
        store(po::command_line_parser(argc, argv)
                  .options(cmdLineOptions)
                  .positional(positionalOptions)
                  .extra_style_parser(scriptArgsParser)
                  .run(),
              vm);
    } catch (po::error& e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }

    if (!storeEnvironmentVariables(cmdLineOptions, vm)) {
        return 1;
    }

    try {
        po::notify(vm);
    } catch (po::error& e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }


    if (mParsingFailed) {
        return 1;
    }

    if (vm.count("sc-args")) {
        terminalOptions.mArgs = vm["sc-args"].as<std::vector<std::string>>();
    }

    if (mPrintVersion) {
        std::cout << "sclang " << SC_VersionString() << " (" << SC_BuildString() << ")" << std::endl;
        return 0;
    }

    // this is handled here and not in the description declaration b/c we need access to the declarations
    if (mPrintHelp) {
        // construct a options_description w/o hidden positional options
        po::options_description visibleDescription;
        visibleDescription.add(genericDescription).add(terminalDescription).add(languageConfigDescription);

        std::cout
            << "Start a REPL interpreter:           sclang [ -options ]\n"
               "Execute a .scd file:                sclang [ -options ] path_to_sc_file [ args passed to sclang... ]\n"
            << visibleDescription << std::endl;
        return 0;
    }

    if (vm.at(cliFlagName(Flag::NoYamlConfig).data()).as<bool>()
        && vm.count(cliFlagName(Flag::YamlConfig).data()) >= 1) {
        std::cerr << "--" << cliFlagName(Flag::NoYamlConfig) << " can not be combined with --"
                  << cliFlagName(Flag::YamlConfig) << " / -" << *cliFlagShortName(Flag::YamlConfig)
                  << ". Also consider checking your environment variables if they set flags here implicitly."
                  << std::endl;
        return 1;
    }

    if (!mInputFile.empty()) {
        terminalOptions.mDaemon = true;
    }

    // needs to be set before readLibraryConfig b/c it internally branches off to the default config in that case
    SC_LanguageConfig::setNoYamlConfig(vm.at(cliFlagName(Flag::NoYamlConfig).data()).as<bool>());
    SC_LanguageConfig::readLibraryConfig(getPathsConfig(mExcludeDefaultPathsFlag, mExcludeExtensionPathsFlag));

    // for the language config we don't use the notifier of program options because
    // we want to fill the config with a provided yaml file or their default values.
    // as po does not allow to specify the "notify order", we parse the config manually
    parseLanguageConfig(vm);

    return std::nullopt;
}

po::options_description CLIOptions::buildGenericDescription() {
    po::options_description options("Generic options");
    // clang-format off
    options.add_options()
        (cliFlagCombinedName(Flag::Help).data(), po::bool_switch(&mPrintHelp), "Print this message and exit")
        (cliFlagCombinedName(Flag::Version).data(), po::bool_switch(&mPrintVersion), "Print sclang version and exit")
    ;
    // clang-format on
    return options;
}

po::options_description CLIOptions::buildTerminalDescription(SC_TerminalClient::Options& terminalOptions) {
    po::options_description description("sclang options");

    // clang-format off
    description.add_options()
        (
            cliFlagCombinedName(Flag::RuntimeDirectory).data(),
            po::value<std::string>(&terminalOptions.mRuntimeDir),
            "Set runtime directory [env: SCLANG_RUNTIME_DIRECTORY]"
        )
        (
            cliFlagCombinedName(Flag::Daemon).data(),
            po::bool_switch(&terminalOptions.mDaemon)->default_value(terminalOptions.mDaemon),
            "Enter daemon mode [env: SCLANG_DAEMON]"
        )
        (
            cliFlagCombinedName(Flag::HeapGrowth).data(),
            po::value<std::string>()->default_value(convertMemoryInteger(terminalOptions.mMemGrow))->notifier([&](const std::string &heapGrowth) {
                terminalOptions.mMemGrow = parseMemoryString(heapGrowth);
            }),
            "Set heap growth size (allows k, m and g as suffix multipliers) [env: SCLANG_HEAP_GROWTH]"
        )
        (
            cliFlagCombinedName(Flag::YamlConfig).data(),
            po::value<std::string>(&terminalOptions.mLibraryConfigFile)->notifier([&](const std::string &yaml_config) {
                terminalOptions.mLibraryConfigFile = yaml_config;
                SC_LanguageConfig::setConfigPath(yaml_config);
            }),
            "Set yaml config [env: SCLANG_YAML_CONFIG]"
        )
        (
            cliFlagCombinedName(Flag::HeapSize).data(),
            po::value<std::string>()->default_value(convertMemoryInteger(terminalOptions.mMemSpace))->notifier([&](const std::string &heapSize) {
                terminalOptions.mMemSpace = parseMemoryString(heapSize);
            }),
            "Set initial heap size (allows k, m and g as suffix multipliers) [env: SCLANG_HEAP_SIZE]"
        )
        (
            cliFlagCombinedName(Flag::CallRun).data(),
            po::bool_switch(&terminalOptions.mCallRun)->default_value(terminalOptions.mCallRun),
            "Call Main.run on startup [env: SCLANG_CALL_RUN]"
        )
        (
            cliFlagCombinedName(Flag::CallStop).data(),
            po::bool_switch(&terminalOptions.mCallStop)->default_value(terminalOptions.mCallStop),
            "Call Main.stop on shutdown [env: SCLANG_CALL_STOP]"
        )
        (
            cliFlagCombinedName(Flag::Port).data(),
            po::value<int>(&terminalOptions.mPort)->default_value(terminalOptions.mPort)->notifier([&](int port) {
                if (port < 0 || port > 65535) {
                    std::cerr << "UDP port must be in range between 0-65535, but was " << port << std::endl;
                    mParsingFailed = true;
                }
            }),
            "Set UDP listening port [env: SCLANG_PORT]"
        )
        (
            cliFlagCombinedName(Flag::IDE).data(),
            po::value<std::string>()->notifier([&](std::string ide_name) {
                SC_Filesystem::instance().setIdeName(ide_name);
            }),
            "Set IDE name [env: SCLANG_IDE]"
        )
    ;
    // clang-format on

    return description;
}

po::options_description CLIOptions::buildLanguageConfigDescription(SC_TerminalClient::Options& terminalOptions) {
    po::options_description description("Language config options (overwrites provided yaml entries)");

    // clang-format off
    description.add_options()
        (
           cliFlagCombinedName(Flag::IncludePath).data(),
            po::value<std::vector<std::string>>(),
            "Class library path to be included for searching (allows multiple mentions) [env: SCLANG_INCLUDE_PATH]"
        )
        (
            cliFlagCombinedName(Flag::ExcludePath).data(),
            po::value<std::vector<std::string>>(),
            "Class library path to be excluded from searching (overrides includePaths, allows multiple mentions) [env: SCLANG_EXCLUDE_PATH]"
        )
        (
           cliFlagCombinedName(Flag::PostInlineWarnings).data(),
            po::bool_switch()->default_value(false),
            "Boolean flag to turn on warnings about missing inline opportunities. [env: SCLANG_POST_INLINE_WARNINGS]"
        )
        (
            cliFlagCombinedName(Flag::ExcludeDefaultPaths).data(),
            po::bool_switch(&mExcludeDefaultPathsFlag)->default_value(mExcludeDefaultPathsFlag),
            "Exclude default SCClassLibrary and user and system extensions paths (aka 'standalone' mode - "
            "this will still implicitly load your yaml config file - pass --no-yaml-config to avoid this) [env: SCLANG_EXCLUDE_DEFAULT_PATHS]"
        )
        (
            cliFlagCombinedName(Flag::ExcludeExtensionPaths).data(),
            po::bool_switch(&mExcludeExtensionPathsFlag)->default_value(mExcludeExtensionPathsFlag),
            "Excludes all user and global server extensions, but includes the default class library. "
            "--exclude-default-paths will take precedence. [env: SCLANG_EXCLUDE_EXTENSION_PATHS]"
        )
        (
            cliFlagCombinedName(Flag::DisableQuarks).data(),
            po::bool_switch()->default_value(false),
            "Disables management of extensions via Quarks [env: SCLANG_DISABLE_QUARKS]"
        )
        (
            cliFlagCombinedName(Flag::NoYamlConfig).data(),
            po::bool_switch()->default_value(false),
            "Do not read or write a YAML language config (sclang_conf.yaml) [env: SCLANG_NO_YAML_CONFIG]"
        )
    ;
    // clang-format on
    return description;
}

void CLIOptions::parseLanguageConfig(po::variables_map& vm) {
    // standalone / exclude defaults are getting parsed in SC_LanguageConfig::readLibraryConfig
    // no-yaml-config is read in parse

    // see HelpSource/Classes/LanguageConfig.schelp
    if (vm.at(cliFlagName(Flag::PostInlineWarnings).data()).as<bool>()) {
        gLanguageConfig->setPostInlineWarnings(true);
    };
    gLanguageConfig->setDisableQuarks(vm.at(cliFlagName(Flag::DisableQuarks).data()).as<bool>());

    if (vm.count(cliFlagName(Flag::IncludePath).data())) {
        for (auto includePath : vm[cliFlagName(Flag::IncludePath).data()].as<std::vector<std::string>>()) {
            gLanguageConfig->addIncludedDirectory(SC_Codecvt::utf8_str_to_path(includePath));
        }
    }
    if (vm.count(cliFlagName(Flag::ExcludePath).data())) {
        for (auto excludePath : vm[cliFlagName(Flag::ExcludePath).data()].as<std::vector<std::string>>()) {
            gLanguageConfig->addExcludedDirectory(SC_Codecvt::utf8_str_to_path(excludePath));
        }
    }
}

// converts e.g. 1k to 1024
int CLIOptions::parseMemoryString(const std::string& input) {
    if (input.empty()) {
        return 0;
    }

    char suffix = input.back();
    int multiplier = 1;

    if (suffix == 'k' || suffix == 'K') {
        multiplier = 1024;
    } else if (suffix == 'm' || suffix == 'M') {
        multiplier = 1024 * 1024;
    } else if (suffix == 'g' || suffix == 'G') {
        multiplier = 1024 * 1024 * 1024;
    } else if (!isdigit(suffix)) {
        std::cerr << "Couldn't parse memory value '" << input << "': '" << suffix << "' is an unknown modifier"
                  << std::endl;
        exit(1);
    }

    std::string numberPart = std::isdigit(suffix) ? input : input.substr(0, input.size() - 1);
    try {
        int value = boost::lexical_cast<int>(numberPart);
        return value * multiplier;
    } catch (const boost::bad_lexical_cast&) {
        std::cerr << "Couldn't parse memory value '" << input << "'" << std::endl;
        exit(1);
    }
}

// converts e.g. 1024 to 1k
std::string CLIOptions::convertMemoryInteger(int memSize) {
    int rem = memSize;
    int mod = 0;
    std::string modChar;

    while ((rem % 1024) == 0 && (mod < 4)) {
        rem /= 1024;
        mod++;
    }

    switch (mod) {
    case 1:
        modChar = 'k';
        break;
    case 2:
        modChar = 'm';
        break;
    case 3:
        modChar = 'g';
        break;
    default:
        rem = memSize;
        modChar = "";
    }

    return std::to_string(rem) + modChar;
}

bool CLIOptions::storeEnvironmentVariables(const po::options_description& desc, po::variables_map& vm) {
    for (Flag flag : kEnvFlags) {
        const std::string envVar(*envName(flag));
        std::vector<std::string> tokens = envValueToTokens(flag, getenv(envVar.c_str()));
        if (tokens.empty()) {
            continue;
        }

        po::option option;
        option.string_key = std::string(cliFlagName(flag));
        option.value = std::move(tokens);

        po::parsed_options parsed(&desc);
        parsed.options.push_back(std::move(option));
        try {
            po::store(parsed, vm);
        } catch (const po::error& e) {
            std::cerr << "Invalid env variable value for \"" << envVar << "\": " << e.what() << std::endl;
            return false;
        }
    }
    return true;
}
}
