/*
Radio worker: owns the dongle, the WebAssembly module and the canvases

Copyright 2019 Ahmet Inan <inan@aicodix.de>
*/

	// load the files the page fingerprinted, not older ones from the cache
const version = location.search;

importScripts("e4000.js" + version, "r820t.js" + version, "rtl2832u.js" + version);

const sample_rate = 2400000;
const transfers = 10;
const filters = [
	{ vendorId: 0x0bda, productId: 0x2832 },
	{ vendorId: 0x0bda, productId: 0x2838 },
];

var wasm, input, audio;
var rtl, device;
var connected = false;
var session = 0;
var current_freq = 106400000;
	// the frequency the RF spectrum shows, moved in steps of its bins
var spectrum_freq;
var gains = [];

function post(type, value) {
	postMessage({type: type, value: value});
}

function update_status(e) {
	console.log(String(e));
	post("status", String(e));
}

function handle_error(e) {
	console.error(String(e));
	post("status", String(e));
}

	// revalidate, as an old cached module would not match this worker
const ready = WebAssembly.instantiateStreaming(fetch("webfm.wasm" + version, {cache: "no-cache"}))
	.then(obj => {
		wasm = obj.instance.exports;
		if (typeof wasm.output_count != "function")
			throw "Old webfm.wasm, please rebuild it";
		wasm.__wasm_call_ctors();
		wasm._start();
		wasm.change_irate(sample_rate);
		input = new Uint8Array(wasm.memory.buffer, wasm.input_pointer(), 2 * wasm.input_length());
	});

function init(value) {
	audio = value.port;
	wasm.change_orate(value.rate);
	const draws = [
		image(value.scope, wasm.scope_pointer(), wasm.scope_width(), wasm.scope_height()),
		image(value.spectrum, wasm.spectrum_pointer(), wasm.spectrum_width(), wasm.spectrum_height()),
		image(value.spectrogram, wasm.spectrogram_pointer(), wasm.spectrogram_width(), wasm.spectrogram_height()),
		image(value.stereo, wasm.stereo_pointer(), wasm.stereo_width(), wasm.stereo_height()),
		image(value.multiplex, wasm.multiplex_pointer(), wasm.multiplex_width(), wasm.multiplex_height())
	];
	const frame = self.requestAnimationFrame ?
		f => self.requestAnimationFrame(f) : f => setTimeout(f, 16);
	const animate = () => {
		draws.forEach(draw => draw());
		frame(animate);
	};
	frame(animate);
}

function image(canvas, pointer, width, height) {
	canvas.width = 32 + width;
	canvas.height = 32 + height;
	const ctx = canvas.getContext("2d");
	const rgba = new Uint8ClampedArray(wasm.memory.buffer, pointer, 4 * width * height);
	const img = new ImageData(rgba, width, height);
	return () => ctx.putImageData(img, 16, 16);
}

// keep several transfers in flight, so the dongle always has a buffer to fill
function feed(id) {
	rtl.readSamples(input.length / 2).then(buf => {
		if (id != session)
			return;
		try {
			input.set(new Uint8Array(buf, 0, Math.min(buf.byteLength, input.length)));
			if (agc)
				measure();
			wasm.process_input();
			send_audio();
		} catch (e) {
			handle_error(e);
		}
		feed(id);
	}, () => {
		if (id == session)
			setTimeout(() => feed(id), 20);
	});
}

function send_audio() {
	const count = wasm.output_count();
	if (!count)
		return;
	const out = new Float32Array(wasm.memory.buffer, wasm.output_pointer(), 2 * count).slice();
	wasm.consumed_output(count);
	if (audio)
		audio.postMessage(out, [out.buffer]);
}

function connect(manual) {
	if (connected)
		return;
	if (!navigator.usb) {
		handle_error("WebUSB not available in workers");
		return;
	}
	return navigator.usb.getDevices()
		.then(devices => {
			device = devices.find(d => filters.some(f =>
				d.vendorId == f.vendorId && d.productId == f.productId));
			if (device == undefined) {
				if (manual)
					handle_error("Device not found");
				return;
			}
			rtl = new RTL2832U(device);
			return rtl.powerUp()
				.then(update_status)
				.then(() => rtl.setSampleRate(sample_rate))
				.then(actual => console.log("rate: " + actual))
				.then(() => rtl.resetBuffer())
				.then(() => {
					connected = true;
					post("connected", true);
					tune(current_freq);
					gains = rtl.getGains();
					agc_index = gains.length >> 1;
					post("gains", gains);
					const id = ++session;
					for (let i = 0; i < transfers; ++i)
						feed(id);
				});
		})
		.catch(handle_error);
}

function stop(text) {
	connected = false;
	++session;
	freq_next = gain_next = undefined;
	post("connected", false);
	update_status(text);
}

function disconnect() {
	if (!connected)
		return;
	stop("Disconnected");
	return rtl.shutDown().catch(handle_error);
}

if (navigator.usb) {
	navigator.usb.addEventListener("disconnect", e => {
		if (connected && e.device === device)
			stop("Dongle unplugged");
	});
}

var freq_busy = false;
var freq_next;

function tune(freq) {
	current_freq = freq;
	if (!connected)
		return;
	if (freq_busy) {
		freq_next = freq;
		return;
	}
	freq_busy = true;
	rtl.setCenterFrequency(freq)
		.then(actual => {
			current_freq = actual;
			const bin = sample_rate / wasm.spectrum_width();
			if (spectrum_freq == undefined)
				spectrum_freq = actual;
			const bins = Math.round((actual - spectrum_freq) / bin);
			wasm.shift_spectrum(bins, transfers + 2);
			spectrum_freq += bins * bin;
			post("freq", actual);
		}, handle_error)
		.then(() => {
			freq_busy = false;
			if (freq_next != undefined) {
				let next = freq_next;
				freq_next = undefined;
				tune(next);
			}
		});
}

// The tuner AGC only protects the tuner and nothing watches the ADC,
// so we look for clipped samples and adjust the manual gain ourselves.
var agc = false;
var agc_index = 0;
var agc_blocks = 0;
var agc_clips = 0;
var agc_peak = 0;
var agc_quiet = 0;
var agc_hold = 0;
const agc_limit = 115;
	// the gain table is only a guess for the real tuner: a gain that clipped
	// stays out of reach for a while, longer each time it clips again
var agc_ceiling = Infinity;
var agc_until = 0;
var agc_backoff = 10000;
var agc_last_clip = -Infinity;

function measure() {
	if (agc_hold > 0) {
			// skip data that was still in flight while changing the gain
		--agc_hold;
		return;
	}
	let clips = 0, low = 255, high = 0;
	for (let i = 0; i < input.length; ++i) {
		const v = input[i];
		if (v == 0 || v == 255)
			++clips;
		low = Math.min(low, v);
		high = Math.max(high, v);
	}
	agc_clips += clips;
	agc_peak = Math.max(agc_peak, high - 127.5, 127.5 - low);
	if (++agc_blocks < 8)
		return;
	const samples = agc_blocks * input.length;
	let index = agc_index;
	const now = performance.now();
	if (now > agc_until)
		agc_ceiling = Infinity;
	if (agc_clips > samples * 1e-4) {
			// clipping again soon after the last time means the guess is still wrong
		if (now - agc_last_clip < 2 * agc_backoff)
			agc_backoff = Math.min(2 * agc_backoff, 80000);
		else
			agc_backoff = 10000;
		agc_last_clip = now;
		agc_ceiling = agc_index - 1;
		agc_until = now + agc_backoff;
		index -= agc_clips > samples * 1e-2 ? 3 : 1;
		agc_quiet = 0;
	} else {
			// Schmitt trigger: only raise as far as the peak after
			// the step still stays below the clipping threshold
		let next = index;
		while (next + 1 < gains.length && next + 1 <= agc_ceiling && next - index < 6 &&
			agc_peak * Math.pow(10, (gains[next + 1] - gains[index]) / 20) < agc_limit)
			++next;
		if (next > index && ++agc_quiet >= 2) {
			index = next;
			agc_quiet = 0;
		} else if (next == index) {
			agc_quiet = 0;
		}
	}
	agc_blocks = agc_clips = agc_peak = 0;
	index = Math.min(Math.max(index, 0), gains.length - 1);
	if (index != agc_index) {
		agc_index = index;
		agc_hold = 2 * transfers;
		set_gain(index);
		post("agc", index);
	}
}

// negative index means auto gain
function gain(index) {
	agc = index < 0;
	if (!connected)
		return;
	if (agc) {
		agc_blocks = agc_clips = agc_peak = agc_quiet = 0;
		agc_ceiling = Infinity;
		agc_backoff = 10000;
		agc_last_clip = -Infinity;
		agc_hold = 2 * transfers;
		post("agc", agc_index);
		index = agc_index;
	} else {
		agc_index = index;
	}
	set_gain(index);
}

var gain_busy = false;
var gain_next;

function set_gain(index) {
	if (!connected)
		return;
	if (gain_busy) {
		gain_next = index;
		return;
	}
	gain_busy = true;
	rtl.setManualGain(index)
		.catch(handle_error)
		.then(() => {
			gain_busy = false;
			if (gain_next != undefined) {
				let next = gain_next;
				gain_next = undefined;
				set_gain(next);
			}
		});
}

ready.catch(handle_error);

const handlers = {
	init: init,
	connect: connect,
	disconnect: disconnect,
	tune: tune,
	gain: gain,
	type: v => wasm.change_type(v),
	region: v => wasm.change_region(v),
	color: v => wasm.change_color(v),
	rainbow: () => wasm.toggle_rainbow(),
	rf_top: v => wasm.change_rf_top(v),
	mpx_top: v => wasm.change_mpx_top(v)
};

onmessage = e => {
	const msg = e.data;
	const handler = handlers[msg.type];
	if (handler)
		ready.then(() => handler(msg.value)).catch(handle_error);
};
