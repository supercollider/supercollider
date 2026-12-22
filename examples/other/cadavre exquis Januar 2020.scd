// Re: [sc-users] cadavre exquis 1/2020


// Missatge de l'adreça <rohrhuber ...> del dia dc., 20 de maig 2020 a les 12:42:

(
Ndef(\x, {
        var a;
        a = Ndef.ar(\y);
        Blip.ar(a.linexp(-1, 1, 2, 1700), a.linexp(-1, 1, 100, 2))
});

Ndef(\y, {

        LFTri.ar(0.11 * [1, 1.1])

});

Ndef(\x).play
)



// g.roma ... 20.05.2020, 15:45

(
Ndef(\x, {
var a;
a = Ndef.ar(\y);
Blip.ar(a.linexp(-1, 1, 2, 110), a.linexp(-1, 1, 100, 2))
});

Ndef(\y, {
LFTri.ar(0.11 * [1, 1.1, 1.11, 1.111])

});

Ndef(\x).play
)

// f@fredrikolofsson 20.05.2020, 15:53

(
Ndef(\y).clear;
Ndef(\x, {
var a;
a = Ndef.ar(\y);
Blip.ar(a.linexp(-1, 1, 2, 110), a.linexp(-1, 1, 100, 2)).tanh
});

Ndef(\y, {
LFTri.ar(0.11 * [1, 1.1, 1.11, 1.111])

});

Ndef(\x).play
)

// florianzeeh 20.05.2020, 16:35

(
//Ndef(\y).clear;
Ndef(\x, {
    var a, b;
    a = Ndef.ar(\y);
    b = Blip.ar(a.linexp(-1, 1, 2, 110), a.linexp(-1, 1, 100, 2)).tanh;
    BPF.ar(LFPulse.ar(b.linexp(-1, 1, 2.2, 11.1), 0,  b.ceil), 22 + b *
33, a.wrap)
});

Ndef(\y, {
LFTri.ar(0.11 * [1.11, 1.111, 1, 1.1])

});

Ndef(\x).play
)



// alln4tlists 20.05.2020, 18:34

(
Ndef(\y).clear;
Ndef(\x, {
    var a;
    a = Ndef.ar(\y);
    [{Blip.ar(a.curvelin(-1, 1, 2, 142 + 3.rand2), a.curvelin(-1, 1, 37, 1 + 3.rand))}!7].tanh.flat
});
Ndef(\y, {
    LFCub.ar(0.11 * [1, 1.1, 1.11, 1.111, 1.222, 1.333, 2, 3, 7, 17])

});
Ndef(\x).play
)


// tedthetrumpet 20.05.2020, 20:05

(
Ndef(\y).clear;
Ndef(\x, {
   var a;
   a = Ndef.ar(\y);
   [{Blip.ar(a.curvelin(-1, 1, 2, 142 + 3.rand2), a.curvelin(-1, 1,
37, 1 + 3.rand))}!7].tanh.flat
});
Ndef(\y, {
   LFNoise0.ar(0.11 * [1, 1.1, 1.11, 1.111, 1.222, 1.333, 2, 3, 7, 17])
});
Ndef(\x).play
)


// stefanus 20.05.2020

(
Ndef(\y).clear;
Ndef(\x, {
var a,b, i;
a = Ndef.ar(\y);
i = Dust.kr(7);
b = Drand([99, 76, 340, 55, 103, 34], inf);
	Blip.ar(a.linlin(-1, 1, 2, Demand.kr(i, 0, b)), a.linexp(-1, 1, 100,
2)).tanh
});

Ndef(\y, {

	LFSaw.ar(1.1 * [1, 1.1, 1.11, 1.111]).ring1
	(Ndef(\x))
});

Ndef(\x).play
)


// sludgefree 20.05.2020

(
Ndef(\y).clear;
Ndef(\x, {
var a,b, i;
a = Ndef.ar(\y);
i = Dust.kr(7);
b = Drand([99, 76, 340, 55, 103, 34], inf);
b = Blip.ar(a.linlin(-1, 1, 2, Demand.kr(i, 0, b)), a.linexp(-1, 1, 100,
2)).tanh;
b = b / SinOsc.ar(1100, pi * b.softclip);
});

Ndef(\y, {

LFSaw.ar(1.1 * [1, 1.1, 1.11, 1.111]).ring1
(Ndef(\x))
});

Ndef(\x).play
)


// geoffroy.montel 21.05.2020

(
Ndef(\y).clear;
Ndef(\x, {
   var a,b, i;
   a = Ndef.ar(\y);
   i = Dust.kr(7);
   b = Drand([99, 76, 340, 55, 103, 34], inf);
   c = Blip.ar(a.linlin(-1, 1, 2, Demand.kr(i, 0, b)), a.linexp(-1, 1, 1,
       5)).tanh;
   c = c / SinOsc.ar(Demand.kr(i, 0, b), pi * c.softclip);
});

Ndef(\y, {
   LFSaw.ar(1.1 * [1, 1.1, 1.11, 1.111]).ring1(Ndef(\x))
});

Ndef(\x).play
)

// eric 21.05.2020

(
Ndef(\y).clear;
Ndef(\x, {
   var a,b, i;
   a = Ndef.ar(\y);
   i = Dust.kr(7);
	t = Impulse.kr(2);
   b = Drand([99, 76, 340, 55, 103, 34], inf);
   c = Blip.ar(a.linlin(-1, 1, 2, Demand.kr(i, 0, b)), a.linexp(-1, 1, 1,
       5)).tanh;
	c =BPF.ar(c / SinOsc.ar(Demand.kr(i, 0, b), pi * c.softclip), Demand.kr(t, 0, b));
});

Ndef(\y, {
   LFSaw.ar(1.1 * [1, 1.1, 1.11, 1.111]).ring1(Ndef(\x))
});

Ndef(\x).play
)

// scott, 22.05.2020

(
Ndef(\y).clear;
Ndef(\x, {
    var a, b, c, d, i, n;
    a = Ndef.ar(\y);
    i = Dust.kr(7);
    n = (0..20)-10/10;
    b = Drand([99, 76, 340, 55, 103, 34], inf);
    c = Blip.ar(a.linlin(-1, 1, 2, Demand.kr(i, 0, b)), a.linexp(-1, 1, 1, 5)).tanh;

    d = Pluck.ar(c + Ndef(\x).ar(2), c, 1, 1/(60 + (c.abs.lagud(0, 0.05) * 30 * n)).midicps, 4, 0.5);
    d = d - FreqShift.ar(d, n * 0.5);
    d = LeakDC.ar(SelectXFocus.ar(c+LFDNoise3.kr(3), d, 0.2, true)/30);
});

Ndef(\y, {
    LFSaw.ar(1.1 * [1, 1.1, 1.11, 1.111]).ring1(Ndef(\x))
});

Ndef(\x).play
)

