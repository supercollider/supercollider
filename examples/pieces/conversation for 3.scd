// conversation for 3 - jia liu / [ _ _ _ ](2021)

(
n = NetAddr.localAddr;

3.do{|i|
	OSCdef(i, {|msg|
		var wait = msg[1].clip(0.001, 3);
		var freq = msg[1].linexp(0, 1, 2000, 50) * (i * 1.5 + 1);

		{
			wait.wait;
			(((" "!(i*5)).join) + "•").postln;

			{
				Pan2.ar(SinOsc.ar(freq), i - 1)
				* 0.1
				* (0.75.coin.if{
					Env.perc(0, wait * 0.5).kr(2)
				}{
					Env.linen(0, wait * 0.5, 0).kr(2)
				})
			}.play;

			0.99.coin.if{
				n.sendMsg(
					[0, 1, 2].choose.asSymbol,
					0.9.coin.if{
						(msg[1] * 1.5).wrap(0.001, 0.5)
				}{[1, 0.8].choose})
			}{":(".postln};
		}.fork

},(("/"++i).asSymbol))}
)

n.sendMsg(\1, 0.9)
