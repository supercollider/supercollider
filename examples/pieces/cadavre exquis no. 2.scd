// cadavre exquis no. 2
// some more curry
// Julian Rohrhuber 31 Oct 2005

(
z = { var x = 1.0.rand;
	{ |i|
		{ |j| (x * i) + (x * j) % 5 }
	}
};

y = { |q=0.1|

	var a, f;
	var  distance, pitchRatio, amp;    // see hypot help
	distance = hypot(9, LFSaw.kr(1/6, 0.5, 100));
	pitchRatio = (344 - Slope.kr(distance)) / 344;
	amp = 300 / distance.squared;
	f = q * pitchRatio * 1000 + 200;
	a = SinOsc.ar(f + { LFNoise2.ar(q * q + 0.45, 9) }.dup) * amp * 0.1;
	RHPF.ar(
		CombC.ar(a, 1, Lag.kr(q, q.squared), q * 808) * 0.25,
		Lag.kr(q, q.squared) * 808 + 50,
		(q + 1).reciprocal.squared,
		0.1,
		a
	)
};

fork {
	var d = y.play;
	var q, b;
	(1.0.rand + 0.1).wait;
	3.do {
		b = z.value;
		3.do {|i|
			q = b.(i);
			3.do {|j|
				d.set(\q, q.(j));
				2.wait
			}
		}
	};
	d.free;
}
)

