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
		this.subclassResponsibility(thisMethod)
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

/*

Superclass for all containers that delegate to another object.

*/

AbstractDelegatorExperimental : BasicObjectExperimental {
	var <pr_object;

	// behave like the enclosed object
	class { ^pr_object.class }

	// return the own class only on demand
	pr_class { ^super.class }


	dereferenceDelegator {
		^this.pr_object
	}

	printOn { |stream|
		stream << super.class.name << "(";
		pr_object.printOn(stream);
		stream << ")";
	}

	storeOn { |stream|
		stream << super.class.name << "(";
		pr_object.storeOn(stream);
		stream << ")";
	}
}

/*

A wrapper that contains an object and a set of additional functions called by message calls.
Every message that is not in the pr_method_dict is passed on to the object.

We always call getters for instance variables like this.pr_object, so that subclasses can redirect if necessary.

*/

LoggerExperimental : AbstractDelegatorExperimental {
	var before, after, rewrap;

	*new { | object, before, after, rewrap = (false) |
		^super.newCopyArgs(object, before, after, rewrap)
	}

	doesNotUnderstand { | aSelector ... args, kwargs |
		var return, receiver = this.pr_object;
		before.value(this, aSelector, [receiver] ++ args, kwargs);
		return = receiver.performArgs(aSelector, args, kwargs);
		after.value(this, return);
		^if(rewrap) {
			if(return === receiver) { this } {
				this.pr_class.new(return.dereferenceDelegator, before, after, rewrap)
			}
		} { return }
	}

	reverseDoesNotUnderstand { | aSelector, thing ... args, kwargs |
		var secondOperand = this.pr_object;
		var return;
		before !? { before.value(this, aSelector, [thing, secondOperand] ++ args, kwargs) };
		return = thing.performArgs(aSelector, [secondOperand] ++ args, kwargs);
		after !? { after.value(this, return) };

		^if(rewrap) {
			// why secondOperand? example: a = Logger([1, 2]); b = 10;
			// then, b + a will call a.performBinaryOpOnSimpleNumber('+', b)
			// which will call a.reverseDoesNotUnderstand('+', b)
			// which then brings us here: thing is b
			// if b + a == a, we should just return a
			if(return === secondOperand) { this } {
				this.pr_class.new(return.dereferenceDelegator, before, after, rewrap)
			}
		} { return }
	}

}

/*

A wrapper that contains an object and a set of additional functions called by message calls.
Every message that is not in the pr_method_dict is passed on to the object.

We always call getters for instance variables like this.pr_object, so that subclasses can redirect if necessary.

*/

DelegatorExperimental : AbstractDelegatorExperimental {
	var <>pr_method_dict, rewrap;

	*new { | object, pr_method_dict, rewrap = (false) |
		^super.newCopyArgs(object, pr_method_dict ?? { IdentityDictionary.new }, rewrap)
	}

	respondsTo { |selector|
		^pr_object.respondsTo(selector) or: { pr_method_dict.at(selector).notNil }
	}

	doesNotUnderstand { | aSelector ... args, kwargs |
		var func = this.pr_method_dict[aSelector];
		var receiver = this.pr_object;
		var shouldRewrap = rewrap and: { func.dereference === func };
		var return = if(func.notNil) {
			func.dereference.performArgs(\value, [receiver] ++ args, kwargs)
		} {
			receiver.performArgs(aSelector, args, kwargs)
		};
		^if(shouldRewrap) {
			if(return === receiver) { this } {
				this.pr_class.new(return.dereferenceDelegator, this.pr_method_dict.copy, rewrap)
			}
		} { return }
	}

	reverseDoesNotUnderstand { | aSelector, thing ... args, kwargs |
		var func = this.pr_method_dict[aSelector];
		var secondOperand = this.pr_object;
		var shouldRewrap = rewrap and: { func.dereference === func };
		var return = if(func.notNil) {
			func.dereference.performArgs(\functionPerformList,
				[\value, thing, secondOperand] ++ args,
				kwargs
			)
		} {
			thing.performArgs(aSelector, [secondOperand] ++ args, kwargs)
		};
		^if(shouldRewrap) {
			if(return === secondOperand) { this } {
				this.pr_class.new(return.dereferenceDelegator, this.pr_method_dict.copy, rewrap)
			}
		} { return }
	}


}

/*

A draft for a better dependency mechanism that avoids memory leaks.

Every message to the receiver will cause an update.
This allows us to have a better separation of concerns,
because the receiver doesn't have to know what the dependant is interested in.
So there is no need to implement a "changed" message.

*/

DependantsExperimental : AbstractDelegatorExperimental {
	var <>pr_dependants;

	*new { |object|
		^super.newCopyArgs(object, OrderedIdentitySet.new)
	}

	doesNotUnderstand { | selector ... args, kwargs |
		var receiver = this.pr_object;
		var return = receiver.performArgs(selector, args, kwargs);
		this.pr_dependants.do { |each|
			each.performArgs(\update, [this, selector] ++ args, kwargs)
		};
		^return
	}

	addDependant { |object|
		this.pr_dependants.add(object)
	}

	removeDependant { |object|
		this.pr_dependants.remove(object)
	}

	releaseDependants {
		this.pr_dependants.clear
	}


}
