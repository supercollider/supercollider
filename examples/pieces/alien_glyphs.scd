(
/*
An alien alphabet comprised of 625 glyphs.
Click on the window to display a random
selection of 25 glyphs.

–– Michele Samarotto (2026)
*/

var w = Window.new("",Rect(0,0,733,749)).front;
w.view.background = Color.black;
w.view.mouseDownAction = { w.refresh };
w.drawFunc = {
	var v = collect(
		((1..5)!4).allTuples,
		_.clump(2)
	).scramble[..24].collect {
		|k|
		var x = {
			|r|
			1024.collect {
				|i|
				sin(2pi*r*i/1024+[0,pi/2])
			}
		};
		x.(k[0]*1.5)-(x.(k[1]*1.5)**3)/2*0.9
	} * 61;
	Pen.strokeColor = Color.cyan;
	25.do {
		|i|
		var q = i%5+1*121;
		var l = div(i+5,5)*125;
		Pen.moveTo((v[i][0][0]+q)@(v[i][0][1]+l));
		v[i].do{|o|Pen.lineTo((o[0]+q)@(o[1]+l))};
		Pen.stroke
	}
}
)
