// abstract class that dispatches assignment / reference in environments.

EnvironmentRedirect {

	var <envir;
	var <dispatch;

	*new { arg envir;
		^super.newCopyArgs(envir ?? { Environment.new(32, Environment.new) })
	}
	*make { arg function;
		^this.new.make(function)
	}
	*use { arg function;
		^this.new.use(function)
	}
	*newFrom { arg aCollection;
		var newCollection = this.new;
		aCollection.keysValuesDo({ arg k,v, i; newCollection.put(k,v) });
		^newCollection
	}

	// override in subclasses

	at { arg key;
		^envir.at(key)
	}

	put { arg key, obj;
		var allNil = obj.isNil and: { envir.at(key).isNil };
		if(allNil.not) {
			envir.put(key, obj);
			dispatch.value(key, obj);
		}
	}

	removeAt { arg key;
		var result = envir.removeAt(key);
		if (result.notNil) { dispatch.value(key, nil) };
		^result
	}

	// if used in a distributed system, these local methods act without
	// calling the dispatch and thereby redistributing the data recursively

	localPut { arg key, obj;
		envir.put(key, obj)
	}

	localRemoveAt { arg key;
		^envir.removeAt(key)
	}

	// behave like environment


	*push {
		^this.new.push;
	}

	*pop {
		^Environment.pop;
	}

	pop {
		^Environment.pop
	}

	push {
		if(currentEnvironment !== this) {
			Environment.push(this)
		} { "this environment is already current".warn }
	}


	make { arg function;
		// pushes the Envir, executes function, returns the Envir
		// usually used to create an environment by adding new variables to it.
		var result, saveEnvir;

		saveEnvir = currentEnvironment;
		currentEnvironment = this;
		protect {
			function.value(this);
		}{
			currentEnvironment = saveEnvir;
		};
	}

	use { arg function;
		// temporarily replaces the currentEnvironment with this,
		// executes function, returns the result of the function
		var result, saveEnvir;

		saveEnvir = currentEnvironment;
		currentEnvironment = this;
		protect {
			result = function.value(this);
		}{
			currentEnvironment = saveEnvir;
		};
		^result
	}

	do { arg function;
		envir.do(function)
	}

	keysValuesDo { arg function;
		envir.keysValuesDo(function);
	}

	keysValuesArrayDo { arg argArray, function;
		envir.keysValuesArrayDo(argArray, function);
	}

	findKeyForValue { arg val;
		^envir.findKeyForValue(val)
	}

	sortedKeysValuesDo { arg function;
		envir.sortedKeysValuesDo(function);
	}

	putAll { arg ... dictionaries;
		dictionaries.do {|dict|
			dict.keysValuesDo { arg key, value;
				this.put(key, value)
			}
		}
	}

	add { arg anAssociation;
		this.put(anAssociation.key, anAssociation.value);
	}

	choose {
		^envir.choose
	}

	clear { envir.clear }

	keys { arg species(Set);
		^envir.keys(species)
	}

	values {
		^envir.values
	}

	know_ { arg flag; envir.know = flag }
	know { ^envir.know }

	doesNotUnderstand { arg selector ... args;
		var func;
		if (this.know) {
			if (selector.isSetter) {
				selector = selector.asGetter;
				^this[selector] = args[0];
			};
			^this.doFunctionPerform(selector, args)

		};
		^this.superPerformList(\doesNotUnderstand, selector, args);
	}

	doFunctionPerform { arg selector, args;
		envir[\forward] !? {
			if(envir[selector].isNil) {
				^envir[\forward].functionPerformList(\value, this, selector, args);
			}
		};
		^this[selector].functionPerformList(\value, this, args);
	}

	printOn { arg stream;
		if (stream.atLimit) { ^this };
		stream << this.class.name << "[" ;
		envir.printItemsOn(stream);
		stream << "]" ;
	}

	linkDoc { arg doc;
		doc = doc ? Document.current;
		doc.envir_(this);
	}

	unlinkDoc { arg doc;
		doc = doc ? Document.current;
		if(doc.envir === this) { doc.envir_(nil) };
	}

	// networking
	dispatch_ { arg disp;
		dispatch = disp;
		if(disp.respondsTo(\envir_)) { disp.envir_(this) };
	}
	envir_ { arg argEnvir;
		envir = argEnvir;
		if(dispatch.notNil) { this.dispatch = dispatch };
	}

}




LazyEnvir : EnvironmentRedirect {
	var <>proxyClass=\Maybe;
	var <>proxyFunction;

	makeProxy { |key|
		^if(proxyFunction.isNil) {
			proxyClass.asClass.new
		} {
			proxyFunction.value(key, this)
		}
	}

	at { arg key;
		var proxy;
		proxy = super.at(key);
		if(proxy.isNil) {
			proxy = this.makeProxy(key);
			envir.put(key, proxy);
		};
		^proxy

	}

	put { arg key, obj;
		var proxy = this.at(key);
		var allNil = obj.isNil and: { proxy.source.isNil };
		if(allNil.not) {
			this.at(key).source_(obj);
			dispatch.value(key, obj)
		}
	}

	removeAt { arg key;
		var proxy;
		proxy = envir.removeAt(key);
		if (proxy.notNil and: { proxy.source.notNil }) {
			proxy.clear;
			dispatch.value(key, nil)
		};
		^proxy
	}

	// if used in a distributed system, these local methods act without
	// calling the dispatch and thereby redistributing the data recursively

	localRemoveAt { arg key;
		var proxy;
		proxy = envir.removeAt(key);
		if(proxy.notNil) { proxy.clear };
		^proxy
	}

	localPut { arg key, obj;
		this.at(key).source_(obj);
	}

	copy {
		var result = this.class.new;
		dispatch !? { result.dispatch = dispatch };
		proxyFunction !? { result.proxyFunction = proxyFunction };
		envir.keysValuesDo { |key, val|
			result.envir[key] = val.copy;
		};
		^result
	}

	storeOn { arg stream;
		if (stream.atLimit) { ^this };
		stream << this.class.name << ".newFrom([" ;
		stream <<<* envir.getPairs.collect { |x, i| if(i.even) { x } { x.source } };
		stream << "])";
	}

}
