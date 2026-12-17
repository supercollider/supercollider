LanguageConfig {
	*store {|file|
		if(LanguageConfig.noYamlConfig, {
			Error("LanguageConfig could not be stored because sclang was started with --no-yaml-config").throw;
		});
		^LanguageConfig.prStore(file)
	}

	*prStore {|file|
		_LanguageConfig_writeConfigFile
		^MethodError("Could not write to file %".format(file.asCompileString), this).throw
	}

	*currentPath {
		_LanguageConfig_getCurrentConfigPath
		^this.primitiveFailed
	}

	*includePaths {
		_LanguageConfig_getIncludePaths
		^this.primitiveFailed
	}
	*addIncludePath {|aPath|
		_LanguageConfig_addIncludePath
		^this.primitiveFailed
	}
	*removeIncludePath {|aPath|
		_LanguageConfig_removeIncludePath
		^this.primitiveFailed
	}

	*excludePaths {
		_LanguageConfig_getExcludePaths
		^this.primitiveFailed
	}
	*addExcludePath {|aPath|
		_LanguageConfig_addExcludePath
		^this.primitiveFailed
	}
	*removeExcludePath {|aPath|
		_LanguageConfig_removeExcludePath
		^this.primitiveFailed
	}

	*postInlineWarnings {
		_LanguageConfig_getPostInlineWarnings
		^this.primitiveFailed
	}
	*postInlineWarnings_ {|aBoolean|
		_LanguageConfig_setPostInlineWarnings
		^this.primitiveFailed
	}
	*excludeDefaultPaths {
		_LanguageConfig_getExcludeDefaultPaths
		^this.primitiveFailed
	}
	*excludeDefaultPaths_ {|aBoolean|
		_LanguageConfig_setExcludeDefaultPaths
		^this.primitiveFailed
	}

	// can only be set via CLI, not via YAML - therefore no setter
	*excludeExtensionPaths {
		_LanguageConfig_getExcludeExtensionsPaths
		^this.primitiveFailed
	}

	*disableQuarks {
		_LanguageConfig_getDisableQuarks
		^this.primitiveFailed
	}

	*noYamlConfig {
		_LanguageConfig_getNoYamlConfig
		^this.primitiveFailed
	}
}
