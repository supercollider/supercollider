/*

These classes are experimental, in the following sense: they may be removed or completely changed,
and they serve the purpose of exploration to get an idea of how best make use of AbstractObject.
Do not rely on them.

Note that implementing doesNotUnderstand requires some care, because when there is an error in its implementation, it may call itself.

*/


BasicObjectExperimental : AbstractObjectExperimental {

	// the methods below need to be added for a basic interoperability with the rest of the class library
	// it is a minimal set that may need extension in cleaning up.
	// they can always overridden in subclassses if a different behavior is needed

	// introspection.

	class { _ObjectClass; ^this.primitiveFailed }

	subclassResponsibility { |method|
		SubclassResponsibilityError(this, method, this.class).throw
	}

	// double dispatch

	performBinaryOpOnSomething { | aSelector, thing, adverb |
		^this.reverseDoesNotUnderstand(aSelector, thing, adverb)
	}

	performBinaryOpOnSimpleNumber {  | aSelector, number, adverb |
		^this.reverseDoesNotUnderstand(aSelector, number, adverb)
	}

	performBinaryOpOnSignal { | aSelector, thing, adverb |
		^this.reverseDoesNotUnderstand(aSelector, thing, adverb)
	}

	performBinaryOpOnComplex { | aSelector, thing, adverb |
		^this.reverseDoesNotUnderstand(aSelector, thing, adverb)
	}

	performBinaryOpOnSeqColl { | aSelector, thing, adverb |
		^this.reverseDoesNotUnderstand(aSelector, thing, adverb)
	}

	performBinaryOpOnUGen { | aSelector, thing, adverb |
		^this.reverseDoesNotUnderstand(aSelector, thing, adverb)
	}

	reverseDoesNotUnderstand { | aSelector, what ... args, kwargs |
		^this.subclassResponsibility(thisMethod)
	}


	// printing

	asString { |limit = 512|
		var string = String.streamContentsLimit({ |stream| this.printOn(stream) }, limit);
		if (string.size >= limit, { ^(string ++ "...etc...") });
		^string
	}

	asCompileString {
		^String.streamContents({ |stream| this.storeOn(stream) });
	}

	printOn { |stream|
		this.subclassResponsibility(thisMethod)
	}

	storeOn { |stream|
		this.subclassResponsibility(thisMethod)
	}

}
