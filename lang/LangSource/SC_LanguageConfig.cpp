/*
 *  Copyright 2003 Maurizio Umberto Puxeddu
 *  Copyright 2011 Jakob Leben
 *
 *  This file is part of SuperCollider.
 *
 *  This program is free software; you can redistribute it and/or
 *  modify it under the terms of the GNU General Public License as
 *  published by the Free Software Foundation; either version 2 of the
 *  License, or (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful, but
 *  WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 *  General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301
 *  USA
 *
 */

#include "SC_LanguageConfig.hpp"
#include "SC_Filesystem.hpp" // getDirectory

#include "SCBase.h" // postfl

#include <algorithm> // std::find
#include <functional> // std::function

#include <filesystem>
#include <fstream>
#include <yaml-cpp/yaml.h> // YAML

SC_LanguageConfig::Path SC_LanguageConfig::gConfigFile;
bool SC_LanguageConfig::gPostInlineWarnings = false;
bool SC_LanguageConfig::gDisableQuarks = false;
bool SC_LanguageConfig::gNoYamlConfig = false;

SC_LanguageConfig* gLanguageConfig;

static const std::string INCLUDE_PATHS = "includePaths";
static const std::string EXCLUDE_PATHS = "excludePaths";
static const std::string POST_INLINE_WARNINGS = "postInlineWarnings";
static const std::string CLASS_LIB_DIR_NAME = "SCClassLibrary";
const std::string SCLANG_YAML_CONFIG_FILENAME = "sclang_conf.yaml";
static const std::string EXCLUDE_DEFAULT_PATHS = "excludeDefaultPaths";

using DirName = SC_Filesystem::DirName;
namespace fs = std::filesystem;

SC_PathsConfig getPathsConfig(const bool excludeDefaultPaths, const bool excludeExtensionPaths) {
    if (excludeDefaultPaths)
        return SC_PathsConfig::EXCLUDE_DEFAULT_PATHS;
    if (excludeExtensionPaths)
        return SC_PathsConfig::EXCLUDE_EXTENSION_PATHS;
    return SC_PathsConfig::DEFAULT_PATHS;
}

void SC_LanguageConfig::setPathConfig(const SC_PathsConfig pathConfig) {
    const Path& classLibraryDir = SC_Filesystem::instance().getDirectory(DirName::Resource) / CLASS_LIB_DIR_NAME;
    mDefaultClassLibraryDirectories.clear();
    switch (pathConfig) {
    case SC_PathsConfig::DEFAULT_PATHS: {
        addPath(mDefaultClassLibraryDirectories, classLibraryDir);

        const Path& systemExtensionDir = SC_Filesystem::instance().getDirectory(DirName::SystemExtension);
        addPath(mDefaultClassLibraryDirectories, systemExtensionDir);

        const Path& userExtensionDir = SC_Filesystem::instance().getDirectory(DirName::UserExtension);
        addPath(mDefaultClassLibraryDirectories, userExtensionDir);
        break;
    }
    case SC_PathsConfig::EXCLUDE_DEFAULT_PATHS:
        break;
    case SC_PathsConfig::EXCLUDE_EXTENSION_PATHS:
        addPath(mDefaultClassLibraryDirectories, classLibraryDir);
        break;
    }
    mPathsConfig = pathConfig;
}


void SC_LanguageConfig::postExcludedDirectories() const {
    for (auto it : mExcludedDirectories) {
        post("\texcluding dir: '%s'\n", it.c_str());
    }
}


bool SC_LanguageConfig::pathIsExcluded(const Path& path) const { return findPath(mExcludedDirectories, path); }

bool SC_LanguageConfig::addIncludedDirectory(const Path& path) { return addPath(mIncludedDirectories, path); }

bool SC_LanguageConfig::addExcludedDirectory(const Path& path) { return addPath(mExcludedDirectories, path); }

bool SC_LanguageConfig::removeIncludedDirectory(const Path& path) { return removePath(mIncludedDirectories, path); }

bool SC_LanguageConfig::removeExcludedDirectory(const Path& path) { return removePath(mExcludedDirectories, path); }

static void processPathList(const std::string& nodeName, YAML::Node& doc,
                            const std::function<void(const std::filesystem::path&)>& func) {
    const YAML::Node& items = doc[nodeName];
    if (items && items.IsSequence()) {
        for (auto const& item : items) {
            const std::string& path = item.as<std::string>("");
            if (!path.empty()) {
                const std::filesystem::path& native_path = SC_Codecvt::utf8_str_to_path(path);
                func(native_path);
            }
        }
    }
}

static void processBool(const std::string& nodeName, YAML::Node& doc, const std::function<void(bool)>& successFunc,
                        const std::function<void()>& failFunc = nullptr) {
    const YAML::Node& item = doc[nodeName];
    if (item) {
        try {
            if (successFunc)
                successFunc(item.as<bool>());
        } catch (...) {
            postfl("WARNING: Cannot parse config file entry \"%s\"\n", nodeName.c_str());
            if (failFunc)
                failFunc();
        }
    } else {
        if (failFunc)
            failFunc(); // call failFunc if item is not found
    }
}

bool SC_LanguageConfig::readLibraryConfigYAML(const Path& fileName, const SC_PathsConfig pathConfigFromCli) {
    freeLibraryConfig();
    gLanguageConfig = new SC_LanguageConfig();

    using namespace YAML;
    try {
        // we use an enum to specify which paths should be included in the lib,
        // but since the language config yaml does not provide any kind of backwards compatibility and versioning,
        // only the no default paths mode is stored in the yaml - which is called standalone
        bool excludeDefaultPathsParsed = false;

        std::ifstream fin(fileName);
        Node doc = Load(fin);
        if (doc) {
            processBool(POST_INLINE_WARNINGS, doc, [](bool b) { gPostInlineWarnings = b; });
            processBool(EXCLUDE_DEFAULT_PATHS, doc,
                        [&excludeDefaultPathsParsed](bool b) { excludeDefaultPathsParsed = b; });

            processPathList(INCLUDE_PATHS, doc, [](const Path& p) { gLanguageConfig->addIncludedDirectory(p); });
            processPathList(EXCLUDE_PATHS, doc, [](const Path& p) { gLanguageConfig->addExcludedDirectory(p); });
        }
        // cli flags always should be included and take precedence over yaml config
        gLanguageConfig->setPathConfig(
            getPathsConfig(pathConfigFromCli == SC_PathsConfig::EXCLUDE_DEFAULT_PATHS || excludeDefaultPathsParsed,
                           pathConfigFromCli == SC_PathsConfig::EXCLUDE_EXTENSION_PATHS));
        return true;
    } catch (std::exception& e) {
        postfl("Exception while parsing YAML config file: %s\n", e.what());
        freeLibraryConfig();
        return false;
    }
}

bool SC_LanguageConfig::writeLibraryConfigYAML(const Path& fileName) {
    if (!fs::exists(fileName.parent_path()))
        return false;

    using namespace YAML;
    Emitter out;
    out.SetIndent(4);
    out.SetMapFormat(Block);
    out.SetSeqFormat(Block);
    out.SetBoolFormat(TrueFalseBool);

    out << BeginMap;

    out << Key << INCLUDE_PATHS;
    out << Value << BeginSeq;
    for (const fs::path& it : gLanguageConfig->mIncludedDirectories)
        out << SC_Codecvt::path_to_utf8_str(it);
    out << EndSeq;

    out << Key << EXCLUDE_PATHS;
    out << Value << BeginSeq;
    for (const fs::path& it : gLanguageConfig->mExcludedDirectories)
        out << SC_Codecvt::path_to_utf8_str(it);
    out << EndSeq;

    out << Key << POST_INLINE_WARNINGS;
    out << Value << gPostInlineWarnings;

    out << Key << EXCLUDE_DEFAULT_PATHS;
    out << Value << (gLanguageConfig->mPathsConfig == SC_PathsConfig::EXCLUDE_DEFAULT_PATHS);

    out << EndMap;

    std::ofstream fout(fileName);
    fout << out.c_str();
    return fout.good();
}

bool SC_LanguageConfig::defaultLibraryConfig(const SC_PathsConfig pathsConfig) {
    freeLibraryConfig();
    gLanguageConfig = new SC_LanguageConfig();
    gLanguageConfig->setPathConfig(pathsConfig);
    return true;
}

bool SC_LanguageConfig::readLibraryConfig(const SC_PathsConfig pathsConfig) {
    if (getNoYamlConfig()) {
        return defaultLibraryConfig(pathsConfig);
    }
    bool configured = false;

    if (fs::exists(gConfigFile))
        configured = readLibraryConfigYAML(gConfigFile, pathsConfig);

    if (!configured && pathsConfig == SC_PathsConfig::DEFAULT_PATHS) {
        const Path userYamlConfigFile =
            SC_Filesystem::instance().getDirectory(DirName::UserConfig) / SCLANG_YAML_CONFIG_FILENAME;

        if (fs::exists(userYamlConfigFile))
            configured = readLibraryConfigYAML(userYamlConfigFile, pathsConfig);

        if (!configured) {
            const Path globalYamlConfigFile = Path("/etc") / SCLANG_YAML_CONFIG_FILENAME;

            if (fs::exists(globalYamlConfigFile))
                configured = readLibraryConfigYAML(globalYamlConfigFile, pathsConfig);
        }
    }

    if (!configured)
        configured = defaultLibraryConfig(pathsConfig);

    return configured;
}

void SC_LanguageConfig::freeLibraryConfig() {
    if (gLanguageConfig) {
        delete gLanguageConfig;
        gLanguageConfig = nullptr;
    }
}

bool SC_LanguageConfig::findPath(const DirVector& vec, const Path& path) {
    return std::find(vec.begin(), vec.end(), path) != vec.end();
}

bool SC_LanguageConfig::addPath(DirVector& vec, const Path& path) {
    if (!findPath(vec, path)) {
        vec.push_back(path);
        return true;
    } else {
        return false;
    }
}

bool SC_LanguageConfig::removePath(DirVector& vec, const Path& path) {
    const DirVector::iterator& end = std::remove(vec.begin(), vec.end(), path);
    const bool removed = end != vec.end();
    vec.erase(end, vec.end());
    return removed;
}
