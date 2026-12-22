+ WindowsPlatform {
	defaultTempDir {
		var tmp;
		this.deprecated(thisMethod, Platform.findMethod(\tempDir));
		// +/+ "" looks funny but ensures trailing slash
		tmp = this.userAppSupportDir +/+ "";
		^if(File.exists(tmp)) { tmp }
	}
}
