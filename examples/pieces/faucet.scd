//faucet - two clocks' expression - jia liu (2023)
(
n = NetAddr.localAddr;

OSCdef(\post, { |msg|
	var tw, t0, t1, deviation, freq, wait;
	#wait, t0 = msg[1..2];

	{
		wait.wait;

		t1 = Process.elapsedTime;

		deviation = t1 - t0 - wait;
		freq = 1 / deviation;
		[deviation, freq, wait].postln;

		{SinOsc.ar(freq, 0, 0.2).dup * Env.perc(0, 0.02).kr(2)}.play;

		n.sendMsg(\post, wait, Process.elapsedTime);
	}.fork(SystemClock)

}, \post);

)

n.sendMsg(\post, 1, Process.elapsedTime)
