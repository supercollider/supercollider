TestBasicObjectExperimental : UnitTest {

	test_respondsTo_positives {
		var positives, methods;
		var a = BasicObjectExperimental.new;
		methods = a.class.methods;
		positives = methods.collect { |m| m.name }.collect { |selector| a.respondsTo(selector) };
		this.assert(positives.reduce(\and), "respondsTo should be true for every method implemented in this class:\n%\n%".format(positives, methods));
	}

	test_respondsTo_negatives {
		var negatives, notImplemented;
		var a = BasicObjectExperimental.new;
		notImplemented = [\play, '+', \kjhhkh];
		negatives = notImplemented.collect { |selector| a.respondsTo(selector).not };
		this.assert(negatives.reduce(\and), "respondsTo should be false for every method: %\n%".format(notImplemented, negatives));
	}


}


TestDelegatorExperimental : UnitTest {

	test_pr_class {
		var o = [1, 2, 3];
		var a = DelegatorExperimental(o);
		this.assert(a.pr_class === DelegatorExperimental, "pr_class returns the delegator class");
	}

	test_class {
		var o = [1, 2, 3];
		var a = DelegatorExperimental(o);
		this.assert(a.class === o.class, "delegator mimicks the class of its object");
	}

	test_message_forwarding {
		var o, a, b, c;
		o = [1, 2, 3];
		a = DelegatorExperimental(o);
		b = a.pyramidg(4);
		c = o.pyramidg(4);
		this.assert(b == c, "messages should be forwarded");
	}

	test_message_shadowing {
		var o, a, b, c;
		o = [1, 2, 3];
		a = DelegatorExperimental(o);
		// replace pyramidg by rotate
		a.pr_method_dict[\pyramidg] = { |self, recv, patternType| recv.rotate(patternType) };
		b = a.pyramidg(4);
		c = o.rotate(4);
		this.assert(b == c, "messages should be shadowed");
	}

	test_double_dispatch {
		var o, a, b, c;
		o = [1, 2, 3];
		a = DelegatorExperimental(o);
		b = 1 - a;
		c = 1 - o;
		this.assert(b == c, "double dispatch should pass correctly");
	}

	test_double_dispatch_adverbs {
		var o, a, b, c;
		o = [1, 2, 3];
		a = DelegatorExperimental(o);
		b = [10, 20] -.1 a;
		c = [10, 20] -.1 o;
		this.assert(b == c, "double dispatch should pass adverb correctly");
	}


	test_message_forwarding_with_rewrap {
		var o, a, b, c;
		o = [1, 2, 3];
		a = DelegatorExperimental(o, rewrap:true);
		b = a.pyramidg(4);
		c = o.pyramidg(4);
		this.assert(b.pr_object == c, "messages should be forwarded");
	}

	test_message_shadowing_with_rewrap {
		var o, a, b, c;
		o = [1, 2, 3];
		a = DelegatorExperimental(o, rewrap:true);
		// replace pyramidg by rotate
		a.pr_method_dict[\pyramidg] = { |self, recv, patternType| recv.rotate(patternType) };
		b = a.pyramidg(4);
		c = o.rotate(4);
		this.assert(b.pr_object == c, "messages should be shadowed");
	}

	test_double_dispatch_with_rewrap {
		var o, a, b, c;
		o = [1, 2, 3];
		a = DelegatorExperimental(o, rewrap: true);
		b = 1 - a;
		c = 1 - o;
		this.assert(b.pr_object == c, "double dispatch should pass correctly with rewrap");
	}

	test_rewrap_class {
		var o, a, b;
		o = [1, 2, 3];
		a = DelegatorExperimental(o, rewrap: true);
		b = 1 - a;
		this.assert(b.pr_class === DelegatorExperimental, "rewrap should have the correct class");
	}

	test_rewrap_methods {
		var o, a, b, dict;
		o = [1, 2, 3];
		dict = (foo: { -1 });
		a = DelegatorExperimental(o, dict, rewrap: true);
		b = 1 - a;
		this.assert(b.pr_method_dict == dict, "rewrap should copy given methods");
		this.assert(b.pr_method_dict !== dict, "rewrap should make a copy of method dict");
	}

	test_rewrap_wrapped {
		var o, a, b;
		o = [1, 2, 3];
		a = DelegatorExperimental(o, rewrap: true);
		b = a + a;
		this.assert(b.pr_object.isKindOf(Array), "rewrap should not double wrap");
	}

	test_respondsTo {
		var o, a, b;
		o = [1, 2, 3];
		a = DelegatorExperimental(o, (mumble: { \yes }));
		this.assert(a.respondsTo(\scramble), "delegator should respondTo like its object");
		this.assert(a.respondsTo(\mumble), "delegator should respondTo functions in the dictionary");
		this.assert(a.respondsTo(\jhsahdh).not, "delegator should not respondTo unknown selectors");
	}

	// here we use BasicObjectExperimental.new as an inner object
	// otherwise by default, this would be `nil`, which does undetstand various stuff.

	test_respondsTo_positives {
		var positives, methods;
		var a = DelegatorExperimental(BasicObjectExperimental.new);
		methods = a.class.methods;
		positives = methods.collect { |m| m.name }.collect { |selector| a.respondsTo(selector) };
		this.assert(positives.reduce(\and), "respondsTo should be true for every method implemented in this class:\n%\n%".format(positives, methods));
	}

	test_respondsTo_negatives {
		var negatives, notImplemented;
		var a = DelegatorExperimental(BasicObjectExperimental.new);
		notImplemented = [\play, '+', \mimimunimunity];
		negatives = notImplemented.collect { |selector| a.respondsTo(selector).not };
		this.assert(negatives.reduce(\and), "respondsTo should be false for every method: %\n%".format(notImplemented, negatives));
	}

}

TestLiftExperimental : UnitTest {

	test_noop {
		var o, a, b;
		o = [1, 2, 3];
		a = LiftExperimental(o, { |receiver, func| func.(receiver) });
		this.assertEquals(a.reverse, o.reverse, "noop: messages should just be forwarded");
		this.assertEquals(a.at(1), o.at(1), "noop: messages should just be forwarded");
		this.assertEquals([1, 2] +.x a, [1, 2] +.x o, "noop: messages should just be forwarded, with arguments");
	}

}

TestLoggerExperimental : UnitTest {

	test_function_calls {
		var o, a, b, c;
		var p = 0, q = 0;
		o = [1, 2, 3];
		a = LoggerExperimental(o, before: { p = p + 1 }, after: { q = q + 1 }, rewrap: true);
		b = a.neg;
		this.assertEquals(p, 1, "before function should have been called once");
		this.assertEquals(p, q, "both before and after functions should have been called");
	}

	test_function_calls_rewrapped {
		var o, a, b, c;
		var p = 0, q = 0;
		o = [1, 2, 3];
		a = LoggerExperimental(o, before: { p = p + 1 }, after: { q = q + 1 }, rewrap: true);
		b = a.neg;
		this.assertEquals(p, 1, "before function should have been called once");
		this.assertEquals(p, q, "both before and after functions should have been called");

		c = b.neg;
		this.assertEquals(p, q, "both before and after functions should have been called for the rewrapped result");
	}

	test_rewrap_wrapped {
		var o, a, b;
		o = [1, 2, 3];
		a = LoggerExperimental(o, rewrap: true);
		b = a + a;
		this.assert(b.pr_object.isKindOf(Array), "rewrap should not double wrap");
	}

}

TestDependantsExperimental : UnitTest {

	test_dependant_call_with_args {
		var o, a, b, c;
		var result_args, result_kwargs;
		o = [1, 2, 3];
		a = DependantsExperimental(o);
		b = { |self ... args, kwargs| result_args = args; result_kwargs = kwargs };
		a.addDependant(b);
		a.pyramidg(4);
		this.assertEquals(result_args, [\pyramidg, 4], "dependants should be notified with args");
		a.pyramidg(patternType: 3);
		this.assertEquals(result_kwargs, [\patternType, 3], "dependants should be notified with kwargs");
	}

}
