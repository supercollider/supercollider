// James McCartney

(
// the "don't laugh at my computer" blues
// or is it the "been livin' in Austin too long" blues?..
b = Ppar([
    Pbind(\octave, 5, \note, [0, 4, 7, 10],
        \dur, Pseq([7/8, 9/8]), \sustain, 3/16, \db, -20),
    Pbind(\octave, 3, \note, Pseq([0,0, -5,-5, -2,-2, -1,-1]),
        \dur, Pseq([2/6, 1/6], inf), \db, -6);
]);

Paddp(
    \ctranspose, Pseq([0,0,0,0,5,5,0,0,7,5,0,0], inf),
    Pbindf(b, \tempo, 1.4)
).play;
)


(
b = Pbind(\note, Pseq([[0,4,7], 4, 7, 10, 12], 1), \dur, 0.25);
Paddp(
    \ctranspose, Pseq([0,0,0,0,5,5,0,0,7,5,0,0], inf),
    b
).play;
)

