// neutrino detector
// Bjarni Gunnarsson (2026)

(

Ndef(\l, {
	var p = LocalIn.kr(3, [1, 1, 20]);
	var d = [10 * (p[1] - p[0]), p[0] * (28 - p[2]) - p[1], p[0] * p[1] - (8/3 * p[2])];
	p = p + (d * 0.00003);
	LocalOut.kr(p);
	(p / [40, 54, 50] + [0.5, 0.5, 0]) ++ d.squared.sum.sqrt.explin(40, 120, 0, 1).lag(4)
});

Ndef(\nz, {
	var l = Ndef(\l).kr(4), rt = l[0].linexp(0, 1, 10, 30);
	var env = EnvGen.ar(Env.perc(l[3].linexp(0, 1, 2, 0.3), l[0].linlin(0, 1, 0.2, 0.1), 3, 4),
		Impulse.ar(rt) + Dust.ar(rt), timeScale: 1 / rt);
	HPF.ar(SinOsc.ar([rt / 3, rt], 0, env * 0.5) + BPF.ar(PinkNoise.ar(env), rt * 8, 0.2), 60)
}).play;

Ndef(\fm, {
	var y = Ndef(\l).kr(4)[1];
	SinOsc.ar(LFCub.kr(30 + [0, y.linlin(0, 1, 1, 10)], 0, y.linexp(0, 1, 40, 200), 400), 0, 0.03)
}).play;

Ndef(\dm, {
	var l = Ndef(\l).kr(4), z = l[2];
	var g = (PulseCount.kr(z > 0.6) / 3).min(1).lag(20), gr = z * (1 - g);
	var sig = DemandEnvGen.ar(
		Dseq([-1, 0.1, Dwhite(-0.1, 0.1, 5), Dwhite(-0.2, 0.2, 5)], inf),
		SampleDur.ir * Array.rand(8, 0.3, 1.2), 1, 0, 1, Impulse.ar(10 * [1 + z, 4]));
	sig = sig * l[3].lag(30).linlin(0, 0.3, 0, 0.11) * (1 - gr + BrownNoise.ar(gr * 2));
	sig = BPeakEQ.ar(sig, Array.rand(8, 4000, 10000), 4, -1 - (7 * gr) - (6 * g));
	HPF.ar(Splay.ar(sig), 40)
}).play;

)

