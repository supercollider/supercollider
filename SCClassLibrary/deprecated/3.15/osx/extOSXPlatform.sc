+ OSXPlatform {
	defaultTempDir {
		var dir;
		this.deprecated(thisMethod, Platform.findMethod(\tempDir));
		// ensure trailing slash due to backwards compatibility
		// see discussion at https://github.com/supercollider/supercollider/pull/4221
		dir = Platform.userAppSupportDir +/+ "tmp/";
		if(File.exists(dir).not) { dir.mkdir };
		^dir;
	}
}
