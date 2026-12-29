/*

Daniel Höpfner - eternal deceleration (2026)

See Dan Stowell - Scheduling and composing with Risset eternal accelerando rhythms(2011):
https://quod.lib.umich.edu/i/icmc/bbp2372.2011.096/1

*/

(
SynthDef(\risset, {
	var dir = \dir.kr(1);
	var bufdur = \bufdur.kr(3.0);
	var metabardur = \metabardur.kr(3.0);
	var level = \level.kr(0.0);
	var bandwidth = \bandwidth.kr(1);
	var centerrate = \centerrate.kr(1);
	var out = \out.kr(0);
	var amp = \amp.kr(1);

	var t = Sweep.kr * dir;
	var rate = bufdur * 2.log / metabardur * pow(2, t / metabardur + level);
	var power = (pi * bandwidth * 0.5 * log2(rate / centerrate)).clip2(pi).cos + 1 / 2;
	var snd = Impulse.ar(rate);

	snd = SinOsc.ar(200) * power * Decay2.ar(snd, 0.01, 0.2) * amp;
	snd = snd * EnvGen.kr(Env([0, 1, 1, 0], [0.5, metabardur, 0.5]), doneAction: 2);

	Out.ar(out, snd!2);
}).add;
)

(
Pdef(\risset,
	Pbind(
		instrument: \risset,
		mbdur: 60,
		metabardur: Pkey(\mbdur, inf),
		dur: Pkey(\mbdur, inf),
		bufdur: Pkey(\mbdur, inf),
		level: (0..10),
		bandwidth: 0.5,
		centerrate: 1,
		dir: -1,
		amp: 1/10 * 2,
	)
).play
)
