+ Platform {
	defaultTempDir { ^this.subclassResponsibility() }
	*defaultTempDir { ^thisProcess.platform.defaultTempDir }
}


+ UnixPlatform {
	defaultTempDir {
		this.deprecated(thisMethod, Platform.findMethod(\tempDir));
		// +/+ "" looks funny but ensures trailing slash
		^["/tmp/", this.userAppSupportDir +/+ ""].detect({ |path|
			File.exists(path);
		});
	}
}
