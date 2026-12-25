/*
Audio worklet: plays the samples from the radio worker

The dongle and the sound card run on different clocks, so the playback rate
follows the buffer level to keep it near its target.

Between the samples it interpolates with a windowed sinc. A straight line is a
lowpass whose loss depends on where between two samples it is, up to 5 dB at
15 kHz with 48 kHz, and as the clocks drift, so would the treble.

Copyright 2019 Ahmet Inan <inan@aicodix.de>
*/

// flat to 15 kHz and nothing left of its images, 80 dB down, already at 44.1 kHz
const TAPS = 16, PHASES = 256;
// row p holds the taps for p/PHASES of a sample, one more row to interpolate
const table = new Float32Array((PHASES + 1) * TAPS);
{
		// the modified Bessel function for the Kaiser window
	const bessel = x => {
		let sum = 1, term = 1;
		for (let k = 1; k < 40; ++k)
			sum += term *= (x / (2 * k)) ** 2;
		return sum;
	};
	const beta = 7.857;
	for (let p = 0; p <= PHASES; ++p) {
		let sum = 0;
		for (let k = 0; k < TAPS; ++k) {
			const x = k - (TAPS / 2 - 1) - p / PHASES;
			const u = 2 * x / TAPS;
			const sinc = x == 0 ? 1 : Math.sin(Math.PI * x) / (Math.PI * x);
			sum += table[TAPS * p + k] = sinc * bessel(beta * Math.sqrt(Math.max(0, 1 - u * u)));
		}
		for (let k = 0; k < TAPS; ++k)
			table[TAPS * p + k] /= sum;
	}
}

class RadioOutput extends AudioWorkletProcessor {
	constructor() {
		super();
		this.size = 1 << 16;
		this.mask = this.size - 1;
		this.left = new Float32Array(this.size);
		this.right = new Float32Array(this.size);
		this.write = 0;
		this.read = 0;
		this.target = sampleRate / 10;
		this.level = this.target;
		this.ratio = 1;
		this.playing = false;
		this.underruns = 0;
		this.port.onmessage = e => {
			if (e.data.port)
				e.data.port.onmessage = m => this.push(m.data);
			else if (e.data == "stats")
				this.port.postMessage({
					fill: this.fill(),
					ratio: this.ratio,
					underruns: this.underruns
				});
		};
	}
	fill() {
		return this.write - this.read;
	}
	push(data) {
		const frames = data.length >> 1;
			// drop the oldest samples on overflow
		if (this.fill() + frames > this.size)
			this.read = this.write + frames - this.size;
		for (let i = 0; i < frames; ++i) {
			const k = (this.write + i) & this.mask;
			this.left[k] = data[2 * i];
			this.right[k] = data[2 * i + 1];
		}
		this.write += frames;
	}
	process(inputs, outputs) {
		const left = outputs[0][0];
		const right = outputs[0][1];
		const length = left.length;
		if (!this.playing) {
			if (this.fill() < this.target)
				return true;
			this.playing = true;
			this.level = this.fill();
		}
		this.level += 0.01 * (this.fill() - this.level);
		const error = (this.level - this.target) / this.target;
		this.ratio = 1 + Math.max(-0.005, Math.min(0.005, 0.005 * error));
		if (this.fill() < length * this.ratio + TAPS) {
			this.playing = false;
			++this.underruns;
			return true;
		}
		for (let i = 0; i < length; ++i) {
			const pos = Math.floor(this.read);
			const frac = this.read - pos;
			const phase = Math.floor(frac * PHASES);
			const part = frac * PHASES - phase;
			let l = 0, r = 0;
			for (let k = 0, t = TAPS * phase; k < TAPS; ++k, ++t) {
				const tap = table[t] + part * (table[t + TAPS] - table[t]);
				const j = (pos + k) & this.mask;
				l += tap * this.left[j];
				r += tap * this.right[j];
			}
			left[i] = l;
			right[i] = r;
			this.read += this.ratio;
		}
		return true;
	}
}

registerProcessor("radio-output", RadioOutput);
