/*
RDS decoder: block sync, error correction and groups, from the bits of the module

Copyright 2026 Ahmet Inan <inan@aicodix.de>
*/

function RDS(update) {

	// the generator polynomial of the shortened cyclic code, x^10+x^8+x^7+x^5+x^4+x^3+1
	const POLY = 0x5B9;
	// the offset words of blocks A, B, C, C' and D
	const OFFSETS = [0x0FC, 0x198, 0x168, 0x350, 0x1B4];
	const A = 0, B = 1, C = 2, CP = 3, D = 4;
	// the block that follows each
	const NEXT = [B, C, D, D, A];
	// the position of each in a group
	const POSITION = [0, 1, 2, 2, 3];

	// the check word of 16 data bits, before adding the offset
	function check(data) {
		let reg = data << 10;
		for (let bit = 25; bit >= 10; --bit)
			if (reg & (1 << bit))
				reg ^= POLY << (bit - 10);
		return reg & 0x3FF;
	}

	function syndrome(word) {
		return (word & 0x3FF) ^ check(word >>> 10);
	}

	// error bursts of up to 5 bits by their syndrome, for the code corrects them
	const BURSTS = new Map();
	for (let length = 1; length <= 5; ++length)
		for (let start = 0; start + length <= 26; ++start)
			for (let inner = 0; inner < 1 << Math.max(length - 2, 0); ++inner) {
				let pattern = 1 << start;
				if (length > 1)
					pattern |= (1 << (start + length - 1)) | (inner << (start + 1));
				const s = syndrome(pattern);
				if (!BURSTS.has(s))
					BURSTS.set(s, pattern);
			}

	// the characters of RDS, as EN 50067 has them, ASCII where it agrees
	const CHARS = (
		"áàéèíìóòúùÑÇŞßĳĲ" + "âäêëîïôöûüñçşğıĳ" + "ªα©‰Ğěňőπ€£$←↑→↓" + "º¹²³±İńűµ¿÷°¼½¾§" +
		"ÁÀÉÈÍÌÓÒÚÙŘČŠŽÐĿ" + "ÂÄÊËÎÏÔÖÛÜřčšžđŀ" + "ÃÅÆŒŷÝÕØÞŊŔĆŚŹŦð" + "ãåæœŵýõøþŋŕćśźŧ ");

	function char(code) {
		if (code >= 0x20 && code < 0x7F)
			return String.fromCharCode(code);
		if (code >= 0x80)
			return CHARS[code - 0x80];
		return " ";
	}

	var word = 0, bits = 0;
	var synced = false, expected = A;
	var history = [];
	var group = [], valid = [];
	// a character from a corrected block counts once it arrives the same way again
	var ps_maybe, rt_maybe;
	var ps, ps_seen, rt, rt_ab, rt_seen;
	var state;

	function reset() {
		word = 0;
		bits = 0;
		synced = false;
		history = [];
		group = [0, 0, 0, 0];
		valid = [0, 0, 0, 0];
		ps = new Array(8).fill(" ");
		ps_maybe = new Array(8).fill(null);
		rt_maybe = new Array(64).fill(null);
		ps_seen = 0;
		rt = new Array(64).fill(" ");
		rt_ab = -1;
		rt_seen = 0;
		state = { synced: false, ok: 0, pi: null, ps: "", rt: "", pty: null, tp: false, ta: false, ms: null, time: null };
		update(Object.assign({}, state));
	}

	function changed() {
		update(Object.assign({}, state));
	}

	function block_type(word) {
		const s = syndrome(word);
		return OFFSETS.indexOf(s);
	}

	// the share of good blocks over the last 50
	function count(good) {
		history.push(good);
		if (history.length > 50)
			history.shift();
		const ok = history.filter(x => x).length;
		state.ok = Math.round(100 * ok / history.length);
		return history.length - ok;
	}

	// a character at pos of text, from a block that was clean, or corrected
	function put(text, maybe, pos, code, clean) {
		const c = code == 0x0D ? "\r" : char(code);
		if (clean || maybe[pos] === c)
			text[pos] = c;
		maybe[pos] = c;
	}

	// valid: 0 for a block not received, 1 for a corrected one, 2 for a clean one
	function parse() {
		if (!valid[1])
			return;
		const b = group[1];
		const type = b >> 12, version = (b >> 11) & 1;
		state.tp = !!(b & 0x400);
		state.pty = (b >> 5) & 31;
		if (valid[0] == 2)
			state.pi = group[0];
		else if (version && valid[2] == 2)
			state.pi = group[2];
		if (type == 0 && valid[3]) {
			const addr = b & 3;
			state.ta = !!(b & 0x10);
			state.ms = (b & 8) ? "music" : "speech";
			put(ps, ps_maybe, 2 * addr, group[3] >> 8, valid[3] == 2);
			put(ps, ps_maybe, 2 * addr + 1, group[3] & 255, valid[3] == 2);
			ps_seen |= 1 << addr;
				// the name once all four parts arrived
			if (ps_seen == 15)
				state.ps = ps.join("");
		} else if (type == 2) {
			const ab = (b >> 4) & 1, addr = b & 15;
			if (ab != rt_ab) {
					// the A/B flag changes with a new text
				rt.fill(" ");
				rt_maybe.fill(null);
				rt_seen = 0;
				rt_ab = ab;
			}
			if (!version && valid[2] && valid[3]) {
				put(rt, rt_maybe, 4 * addr, group[2] >> 8, valid[2] == 2);
				put(rt, rt_maybe, 4 * addr + 1, group[2] & 255, valid[2] == 2);
				put(rt, rt_maybe, 4 * addr + 2, group[3] >> 8, valid[3] == 2);
				put(rt, rt_maybe, 4 * addr + 3, group[3] & 255, valid[3] == 2);
				rt_seen |= 1 << addr;
			} else if (version && valid[3]) {
				put(rt, rt_maybe, 2 * addr, group[3] >> 8, valid[3] == 2);
				put(rt, rt_maybe, 2 * addr + 1, group[3] & 255, valid[3] == 2);
				rt_seen |= 1 << addr;
			}
				// the text up to its end or the first part not seen yet
			let text = "";
			for (let i = 0; i < 64; ++i) {
				if (rt[i] == "\r" || !(rt_seen & (1 << (version ? i >> 1 : i >> 2))))
					break;
				text += rt[i];
			}
			state.rt = text.trimEnd();
		} else if (type == 4 && !version && valid[1] == 2 && valid[2] == 2 && valid[3] == 2) {
			const mjd = ((b & 3) << 15) | (group[2] >> 1);
			const hour = ((group[2] & 1) << 4) | (group[3] >> 12);
			const minute = (group[3] >> 6) & 63;
			const offset = (group[3] & 31) * (group[3] & 32 ? -30 : 30);
			if (hour < 24 && minute < 60)
				state.time = { utc: Date.UTC(1858, 10, 17) + mjd * 86400000 + (hour * 60 + minute) * 60000, offset: offset };
		}
		changed();
	}

	function block(type, data, clean) {
		const pos = POSITION[type];
		group[pos] = data;
		valid[pos] = clean ? 2 : 1;
		if (pos == 3) {
			parse();
			valid.fill(0);
		}
	}

	function bit(b) {
		word = ((word << 1) | b) & 0x3FFFFFF;
		++bits;
		if (!synced) {
				// two good blocks in a row, 26 bits apart and in order
			const type = block_type(word);
			if (type < 0)
				return;
			if (bits == 26 && (type == expected || (expected == C && type == CP))) {
				synced = true;
				history = [];
				state.synced = true;
				valid.fill(0);
				block(type, word >>> 10, true);
				expected = NEXT[type];
				bits = 0;
				changed();
			} else {
				expected = NEXT[type];
				bits = 0;
			}
			return;
		}
		if (bits < 26)
			return;
		bits = 0;
		let type = block_type(word);
		let data = word >>> 10;
		const fits = type == expected || (expected == C && type == CP);
		const clean = fits;
		if (!fits) {
				// try to correct a burst, for the block we expect
			type = -1;
			for (const want of expected == C ? [C, CP] : [expected]) {
				const pattern = BURSTS.get(syndrome(word) ^ OFFSETS[want]);
				if (pattern !== undefined) {
					data = (word ^ pattern) >>> 10;
					type = want;
					break;
				}
			}
		}
		const bad = count(type >= 0);
		if (type >= 0)
			block(type, data, clean);
		else if (POSITION[expected] == 3)
			valid.fill(0);
		expected = type >= 0 ? NEXT[type] : NEXT[expected];
		if (bad > 20) {
				// lost: start looking for the blocks again
			synced = false;
			state.synced = false;
			bits = 0;
			changed();
		}
	}

	reset();

	return {
		bit: bit,
		reset: reset
	};
}
