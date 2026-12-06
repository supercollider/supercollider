TestBufUGens : UnitTest {

	var server;

	setUp {
		server = Server(this.class.name);
		server.bootSync;
	}

	tearDown {
		Buffer.freeAll(server);
		server.quit;
		server.remove;
	}

	assertSynthOutput { |server, synthFn, expected, message, period=1, timeout=1|
			var cond = CondVar();
			var out = nil;
			synthFn.loadToFloatArray(period, server) { |v|
					out = v;
					cond.signalOne;
			};
			cond.waitFor(timeout){ out.notNil };

			if (out.isNil) {
					this.assert(false, "timeout while expecting values from server")
			} {
					this.assertArrayFloatEquals(out, expected, message, 1e-5)
			};
	}

	assertSynthBufOutput { |server, buffer, synthFn, expected, message, period=1, timeout=1|
			var cond = CondVar();
			var out = nil;
			synthFn.loadToFloatArray(period, server) {
					buffer.loadToFloatArray(0, -1) { |v|
						// de-interleave output to match buffer data
						if (buffer.numChannels > 1) {
							v = v.clump(buffer.numChannels).flop
						};
						out = v;
						cond.signalOne;
					}
			};
			cond.waitFor(timeout){ out.notNil };

			if (out.isNil) {
					this.assert(false, "timeout while expecting values from server")
			} {
					this.assertArrayFloatEquals(out.flat, expected.flat, message, 1e-5)
			};
	}

  assertBufRdArrayOutput { |data, message, numSamples(data.shape.last), channel=0, startFrame=0, expected(data), timeout=1|
		var bufChannels = if (data.rank > 1) { data.shape[0] } { 1 };
		// interlace multi-dimensional arrays for multi-channel buffers
		var buffer = Buffer.sendCollection(server, data.lace, bufChannels);
		server.sync;
		[\ar, \kr].do { |method|
				var period = if (method === \ar) { 1 } { server.options.blockSize } / server.sampleRate;
				this.assertSynthOutput(server,
					{ BufRdArray.perform(method, numSamples, buffer, channel, startFrame) },
					expected,
					message + " (%)".format(method),
					period, timeout
				)
		};

		server.sync; // make sure synths are freed before freeing buffer
		buffer.free;
		server.sync; // make sure buf is freed before moving on
  }

	assertBufWrArrayOutput { |data, message, bufShape, channel=0, startFrame=0, expected(data), timeout=1|
		var bufChannels, bufFrames;
		if (bufShape.isNil) {
			bufShape = if (data.rank > 1) { data.shape } { [1, data.size] };
		};
		# bufChannels, bufFrames = bufShape;
		[\ar, \kr].do { |method|
			var buffer = Buffer.alloc(server, bufFrames, bufChannels);
			var period = if (method === \ar) { 1 } { server.options.blockSize } / server.sampleRate;
			var synthFn = {
				var input = DC.perform(method, data);
				BufWrArray.perform(method, input, buffer, channel, startFrame);
			};
			server.sync;
			this.assertSynthBufOutput(server, buffer, synthFn,
					expected,
					message + " (%)".format(method),
					period, timeout
			);
			server.sync; // make sure synths are freed before freeing buffer
			buffer.free;
			server.sync; // make sure buf is freed before moving on
		};
  }

	test_BufRdArray_readCorrectValues {
		var data = [89, -2.0, 12345678, -0.1];
		this.assertBufRdArrayOutput(data,  "should output correct values of a mono buffer");

		data = [[-4, 19, 34], [-0.5, 1234678, 21]];
		this.assertBufRdArrayOutput(data,
		 		"should default to reading channel 0 of a multi-channel buffer",
				numSamples: data[0].size,
		 		expected: data[0],
		);

		data = [[19, -4.0, 55], [1234678, -0.5, 8]];
		this.assertBufRdArrayOutput(data,
				"should read correct channel of a multi-channel buffer",
				channel: 1,
				numSamples: data[1].size,
				expected: data[1]
		);

		//data = [[1, 1.5], [-10, -15]];
		//this.assertBufRdArrayOutput(data,
		//		"should output zeros when reading an exceeding channel of a multi-channel buffer",
		//		channel: 10,
		//		expected: data.lace.collect(0)
		//);

		data = [[1, 1.5], [-10, -15]];
		this.assertBufRdArrayOutput(data,
				"should wrap when reading an exceeding channel of a multi-channel buffer",
				channel: 10,
				expected: data.wrapAt(10)
		);

		// TODO: test for multi-channel expansion of channels?
	}

	test_BufRdArray_readCorrectValues_flatten {
		var data = [[41, -38.0], [467812, -0.15]];
		this.assertBufRdArrayOutput(data,
				"should output interleaved buffer values (channel: -1)",
				channel: -1,
				numSamples: data.lace.size,
				expected: data.lace
		);

		data = [[41, -38.0, 123], [467812, -0.15, 456]];
		this.assertBufRdArrayOutput(data,
				"should output arbitrary slice of a buffer regardless its channel layout (channel: -1)",
				channel: -1,
				numSamples: 4,
				startFrame: 2,
				expected: data.lace[(2..5)]
		);
	}

	test_BufRdArray_readCorrectValues_numOutputs {
		//var data = [123, -456];
		//this.assertBufRdArrayOutput(data,
		//		"should output correct buffer values followed by zeros for exceeding frames",
		//		numSamples: 4,
		//		expected: data.extend(4, 0)
		//);
		//
		//data = [[41, -38.0], [467812, -0.15]];
		//this.assertBufRdArrayOutput(data,
		//		"should output correct buffer values followed by zeros for exceeding frames of a multi-channel buffer",
		//		numSamples: 4,
		//		expected: data[0].extend(4, 0)
		//);

		var data = [123, -456];
		this.assertBufRdArrayOutput(data,
				"should wrap for exceeding frames",
				numSamples: 4,
				expected: data.wrapExtend(4)
		);

		data = [[41, -38.0], [467812, -0.15]];
		this.assertBufRdArrayOutput(data,
				"should wrap for exceeding frames of a multi-channel buffer",
				numSamples: 4,
				expected: data[0].wrapExtend(4)
		);

		data = [456, -789, 123, -456];
		this.assertBufRdArrayOutput(data,
				"should output correct buffer values when reading fewer frames",
				numSamples: 2,
				expected: [456, -789]
		);
	}

	test_BufRdArray_readCorrectValues_offsets {
		var data = [56, -12, 0.5, 1];
		this.assertBufRdArrayOutput(data,
				"should output correct buffer values when given a valid offset",
				numSamples: 2, startFrame: 2,
				expected: [0.5, 1]
		);

		//data = [456, -123, 891];
		//this.assertBufRdArrayOutput(data,
		//		"should start from 0 when given offset is negative",
		//		startFrame: -2,
		//);

		//data = [4567, -3123, 817];
		//this.assertBufRdArrayOutput(data,
		//		"should output zeros when given offset is too big",
		//		startFrame: 4,
		//		expected: [0, 0, 0]
		//);

		data = [456, -123, 891];
		this.assertBufRdArrayOutput(data,
				"should wrap when given startFrame is negative",
				startFrame: -2,
				expected: [-123, 891, 456]
		);

		data = [4567, -3123, 817];
		this.assertBufRdArrayOutput(data,
				"should wrap when given startFrame is too big",
				startFrame: 4,
				expected: [-3123, 817, 4567]
		);

		data = [46, -23, 54];
		this.assertBufRdArrayOutput(data,
				"should output correct buffer values when given a float offset (truncated)",
				startFrame: 1.95,
				numSamples: 2,
				expected: [-23, 54]
		);
	}

	test_BufWrArray_writeCorrectValues {
		var data = [89, -2.0, 12345678, -0.1];
		this.assertBufWrArrayOutput(data,  "should write correct values to mono buffer");

		data = [19, -4.0];
		this.assertBufWrArrayOutput(data,
				"should write to correct channel of a multi-channel buffer",
				bufShape: [3, 2],
				channel: 1,
				expected: [[0,0], [19, -4], [0,0]]
		);

		data = [-4, 19];
		this.assertBufWrArrayOutput(data,
		 		"should default to writing channel 0 of a multi-channel buffer",
				bufShape: [3, 2],
		 		expected: [[-4, 19], [0,0], [0,0]],
		);

		data = [1, 1.5];
		this.assertBufWrArrayOutput(data,
				"should wrap when writing an exceeding channel of a multi-channel buffer",
				bufShape: [3, 2],
				channel: 10,
				expected: [[1, 1.5], [0,0], [0,0]].rotate(10)
		);
	}

	test_BufWrArray_writeCorrectValues_flatten {
		var data = [[41, -38.0], [467812, -0.15]];
		this.assertBufWrArrayOutput(data.flat,
				"should write interleaved buffer values for a multi-channel buffer",
				bufShape: data.shape,
				channel: -1,
				expected: data.lace
		);

		data = [1,2,3];
		this.assertBufWrArrayOutput(data,
				"should write to an arbitrary slice of a buffer regardless its channel layout (channel: -1)",
				bufShape: [2, 3],
				channel: -1,
				startFrame: 2,
				expected: [0,0,1,2,3,0].unlace // [[0,1,3], [0,2,0]]
		);
	}

	test_BufWrArray_writeCorrectValues_offsets {
		var data = [56, -12, 0.5, 1];
		//this.assertBufWrArrayOutput(data,
		//		"should write correct buffer values when given a valid offset",
		//		bufShape: [1,10],
		//		startFrame: 2,
		//		expected: data.extend(10, 0).rotate(2)
		//);

		this.assertBufWrArrayOutput(data,
				"should write correct buffer values when given a valid offset in a multi-channel buffer",
				bufShape: [2,10],
				startFrame: 2,
				expected: [data.extend(10, 0).rotate(2), 0!10]
		);

		data = [456, -123, 891];
		//this.assertBufWrArrayOutput(data,
		//		"should wrap when given startFrame is negative",
		//		startFrame: -2,
		//		expected: [891, 456, -123]
		//);
		this.assertBufWrArrayOutput(data,
				"should wrap when given startFrame is negative in multi-channel buffer",
				bufShape: [2, 3],
				startFrame: -2,
				expected: [[891, 456,-123], [0,0,0]]
		);

		data = [4567, -3123, 817];
		//this.assertBufWrArrayOutput(data,
		//		"should wrap when given startFrame is too big",
		//		startFrame: 4,
		//		expected: [817, 4567, -3123]
		//);
		this.assertBufWrArrayOutput(data,
				"should wrap when given startFrame is too big in multi-channel buffer",
				bufShape: [2,3],
				startFrame: 4,
				expected: [[817, 4567, -3123], [0,0,0]]
		);

		data = [46, -23];
		this.assertBufWrArrayOutput(data,
				"should output correct buffer values when given a float offset (truncated)",
				bufShape: [1, 4],
				startFrame: 1.95,
				expected: [0, 46, -23, 0]
		);
	}
}
