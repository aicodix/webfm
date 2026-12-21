/*
Audio worklet: plays the samples from the radio worker

The dongle and the sound card run on different clocks, so the playback rate
follows the buffer level to keep it near its target.

Copyright 2019 Ahmet Inan <inan@aicodix.de>
*/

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
		if (this.fill() < length * this.ratio + 2) {
			this.playing = false;
			++this.underruns;
			return true;
		}
		for (let i = 0; i < length; ++i) {
			const pos = Math.floor(this.read);
			const frac = this.read - pos;
			const a = pos & this.mask, b = (pos + 1) & this.mask;
			left[i] = this.left[a] + frac * (this.left[b] - this.left[a]);
			right[i] = this.right[a] + frac * (this.right[b] - this.right[a]);
			this.read += this.ratio;
		}
		return true;
	}
}

registerProcessor("radio-output", RadioOutput);
