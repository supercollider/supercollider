/*

These classes are experimental, in the following sense: they may be removed or completely changed,
and they serve the purpose of exploration to get an idea of how best make use of AbstractObject.
Do not rely on them.

Note that implementing doesNotUnderstand requires some care, because when there is an error in its implementation, it may call itself.

*/


/*

Superclass for all containers that delegate to another object.
We always call getters for instance variables like this.pr_object, so that subclasses can redirect if necessary.

*/

AbstractDelegatorExperimental : BasicObjectExperimental {
	var <>pr_object;

	// behave like the enclosed object
	class { ^pr_object.class }

	// return the own class only on demand
	pr_class { ^super.class }


	// subclasses only have to implement this
	pr_respond { | aSelector, receiver, args, kwargs |
		^this.subclassResponsibility(thisMethod)
	}

	dereferenceDelegator {
		^this.pr_object
	}

	respondsTo { | aSelector |
		^super.respondsTo(aSelector) or: { this.pr_object.respondsTo(aSelector) }
	}

	isKindOf { |class|
		^pr_object.isKindOf(class)
	}

	doesNotUnderstand { | aSelector ... args, kwargs |
		var receiver = this.pr_object;
		^this.pr_respond(aSelector, receiver, args, kwargs)
	}

	reverseDoesNotUnderstand { | aSelector, receiver ... args, kwargs |
		var secondOperand = this.pr_object;
		^this.pr_respond(aSelector, receiver, [secondOperand] ++ args, kwargs)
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

Multi-purpose delegator.
It effectively lifts an object into a different domain, passes messages there, and then maps back.
The function takes the receiver and an inner function as arguments.
By consequence, the receiver can be modified before it is passed on to the inner function,
and its result van be modified before it is returned.

*/


LiftExperimental : AbstractDelegatorExperimental {
	var <>pr_function, rewrap;

	*new { | object, function, rewrap = (false) |
		^super.newCopyArgs(object, function, rewrap)
	}

	// the receiver here will typically be the internal pr_object,
	// for double dispatch it may be the receiver of the method called.
	pr_respond { | selector, receiver, args, kwargs |
		var return, innerFunction;
		var outerFunction = this.pr_function;
		if(outerFunction.isNil) { Error("no lift without a function").throw };

		innerFunction = { |receiver, messageSelector, messageArgs, messageKwargs|
			// we unlift all arguments like in a functor
			messageArgs = (messageArgs ? args).collect(_.dereferenceDelegator);
			messageKwargs = (messageKwargs ? kwargs).collect(_.dereferenceDelegator);
			receiver.performArgs(messageSelector ? selector, messageArgs, messageKwargs)
		}; // for result we call this function with the intended (possibly changed) receiver as an argument

		return = outerFunction.value(receiver, innerFunction, selector, args, kwargs)


		^if(rewrap) {
			if(return === receiver) { this } {
				this.pr_class.new(return.dereferenceDelegator, pr_function, rewrap)
			}
		} { return }
	}

}


/*

A wrapper that calls functions before and after each message that was called.

*/

LoggerExperimental : LiftExperimental {
	var before, after;

	*new { | object, before, after, rewrap = (false) |
		var func = { |receiver, innerFunction, selector, args, kwargs|
			var return;
			before.value(this, selector, [receiver] ++ args, kwargs);
			return = innerFunction.value(receiver);
			after.value(this, return);
			return
		};
		^super.new(object, func, rewrap)
	}

}

/*

A wrapper that contains an object and a set of additional functions called by message calls.
These functions are called with the delegator, the receiver, and the rest of the arguments.
Every message that is not in the pr_method_dict is passed on to the object.

*/

DelegatorExperimental : AbstractDelegatorExperimental {
	var <>pr_method_dict, rewrap;

	*new { | object, pr_method_dict, rewrap = (false) |
		^super.newCopyArgs(object, pr_method_dict ?? { IdentityDictionary.new }, rewrap)
	}

	respondsTo { |selector|
		^pr_object.respondsTo(selector) or: { pr_method_dict.at(selector).notNil }
	}

	// the receiver here will typically be the internal pr_object,
	// for double dispatch it may be the receiver of the method called.
	pr_respond { | aSelector receiver, args, kwargs |
		var func = this.pr_method_dict[aSelector];
		var shouldRewrap = rewrap and: { func.dereference === func };
		var return = if(func.notNil) {
			func.dereference.performArgs(\value, [this, receiver] ++ args, kwargs)
		} {
			receiver.performArgs(aSelector, args, kwargs)
		};
		^if(shouldRewrap) {
			if(return === receiver) { this } {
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

	// the receiver here will typically be the internal pr_object,
	// for double dispatch it may be the receiver of the method called.
	pr_respond { | selector, receiver, args, kwargs |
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
