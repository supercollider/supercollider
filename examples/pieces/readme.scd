// readme (luiiuuuiiiii 2021)

(
{
	Document.current.string.do{ |str|
		0.09.wait;
		str.post;
		{
			SinOsc.ar(33*(3**(str.ascii/33))).dup
			*
			0.2
			*
			Env.linen(0,0.03,0).kr(2)
		}.play
	}
}.fork
)

////////////                          :)
