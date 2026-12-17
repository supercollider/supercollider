/*
 *  Copyright 2003 Maurizio Umberto Puxeddu <umbpux@tin.it>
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

#pragma once

#include <vector>
#include <string>
#include <filesystem>

class SC_LanguageConfig;
extern SC_LanguageConfig* gLanguageConfig;
extern const std::string SCLANG_YAML_CONFIG_FILENAME;

/**
 * \brief Defines what kind of paths get included when parsing sc files as library.
 */
enum class SC_PathsConfig {
    /// load all hardcoded default paths, i.e. standard library and default global and user extension paths
    DEFAULT_PATHS,
    /// excludes all default paths (i.e. also no standard library)
    /// also often refered to as "standalone mode", though it is not necessarily a standalone mode.
    EXCLUDE_DEFAULT_PATHS,
    /// includes standard library, excludes default extension paths
    /// which provides a working but isolated environment.
    /// this can only be set via CLI arguments.
    EXCLUDE_EXTENSION_PATHS,
};

/**
 * \brief Converts boolean flags from YAML or command line to enum
 *
 * \c standalone always wins since it is the strictest.
 */
SC_PathsConfig getPathsConfig(bool excludeDefaultPaths, bool excludeExtensionPaths);

/**
 * \brief Language configuration settings.
 *
 * \c sclang uses a global instance of this class to manage knowledge of
 * compilation paths.
 *
 * \c SC_LanguageConfig also provides services for the global language
 * configuration file and the option for warning on function inlining.
 */
class SC_LanguageConfig {
public:
    typedef std::filesystem::path Path;
    typedef std::vector<Path> DirVector;

    const DirVector& includedDirectories() const { return mIncludedDirectories; }
    const DirVector& excludedDirectories() const { return mExcludedDirectories; }
    const DirVector& defaultClassLibraryDirectories() const { return mDefaultClassLibraryDirectories; }

    void postExcludedDirectories() const;

    bool pathIsExcluded(const Path&) const; // true iff the path is in mExcludedDirectories

    bool addIncludedDirectory(const Path&); // false iff the path was already in the vector
    bool addExcludedDirectory(const Path&);

    bool removeIncludedDirectory(const Path&); // false iff there was nothing to remove
    bool removeExcludedDirectory(const Path&);


    template <typename F> bool forEachIncludedDirectory(F&& f) const {
        for (const auto& it : mDefaultClassLibraryDirectories) {
            if (!pathIsExcluded(it)) {
                if (!f(it))
                    return false;
            }
        }

        for (const auto& it : mIncludedDirectories) {
            if (!pathIsExcluded(it)) {
                if (!f(it))
                    return false;
            }
        }

        return true;
    }

    SC_PathsConfig getPathConfig() const { return mPathsConfig; }
    void setPathConfig(SC_PathsConfig pathConfig);

    static bool readLibraryConfigYAML(const Path&, SC_PathsConfig pathConfigFromCli);
    static bool writeLibraryConfigYAML(const Path&);
    static void freeLibraryConfig();
    static bool defaultLibraryConfig(SC_PathsConfig pathsConfig);
    static bool readLibraryConfig(SC_PathsConfig pathsConfig);

    static bool getPostInlineWarnings() { return gPostInlineWarnings; }
    static void setPostInlineWarnings(bool b) { gPostInlineWarnings = b; }
    static const Path& getConfigPath() { return gConfigFile; }
    static void setConfigPath(const Path& p) { gConfigFile = p; }
    static bool getDisableQuarks() { return gDisableQuarks; }
    static void setDisableQuarks(bool b) { gDisableQuarks = b; }
    static bool getNoYamlConfig() { return gNoYamlConfig; }
    static void setNoYamlConfig(bool b) { gNoYamlConfig = b; }

private:
    static bool findPath(const DirVector&, const Path&);
    static bool addPath(DirVector&, const Path&);
    static bool removePath(DirVector&, const Path&);

    DirVector mIncludedDirectories;
    DirVector mExcludedDirectories;
    DirVector mDefaultClassLibraryDirectories;
    SC_PathsConfig mPathsConfig = SC_PathsConfig::DEFAULT_PATHS;
    static Path gConfigFile;
    static bool gPostInlineWarnings;
    static bool gDisableQuarks;
    static bool gNoYamlConfig;
};
