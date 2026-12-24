/*
RDS decoder: block sync and groups, from the soft bits of the module, which decodes every block

Copyright 2026 Ahmet Inan <inan@aicodix.de>
*/

// decode(soft, first, second, first_known, second_known): the 26 soft bits of a block, the offsets it could
// have, second -1 for none, and what is known of the data for each, the mask in the high 16 bits and the
// values in the low, 0 for nothing, gives the data in the low 16 bits, then a bit for the second offset,
// 8 bits for the margin of the best codeword over the next, 6 bits for the cost, the soft weight the best
// had to flip, and a bit for a whole known word found among the best
function RDS(update, log, decode) {

	// the generator polynomial of the shortened cyclic code, x^10+x^8+x^7+x^5+x^4+x^3+1
	const POLY = 0x5B9;
	// the offset words of blocks A, B, C, C' and D
	const OFFSETS = [0x0FC, 0x198, 0x168, 0x350, 0x1B4];
	const A = 0, B = 1, C = 2, CP = 3, D = 4;
	// the block that follows each
	const NEXT = [B, C, D, D, A];
	// the position of each in a group
	const POSITION = [0, 1, 2, 2, 3];
	// by the margin of the best codeword over the next and its cost, 32 being about one clean bit:
	// a block that costs more than COST, or has a margin below LOST, looks like noise or a slip,
	// below USE it is too unsure to read, and from SURE on, at no more than SURE_COST,
	// it is sure enough for the flags, lists and numbers, and from FAIR on, at no more than SURE_COST,
	// for the characters of the name and the texts, which are seen and come again
	const COST = 32, LOST = 8, USE = 16, FAIR = 48, SURE = 96, SURE_COST = 16;

	// the check word of 16 data bits, before adding the offset, for finding the blocks before sync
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
	// the soft bits of the last 26, oldest first once in order
	const softs = new Int8Array(26), block_soft = new Int8Array(26);
	var soft_pos = 0;
	var synced = false, expected = A;
	var history = [];
	var group = [], valid = [];
	// a character from an unsure block counts once it arrives the same way again
	var ps_maybe, rt_maybe;
	// which characters of the RadioText arrived, as a space can also mean not yet
	var rt_known, ps_known, rt_complete = false;
	var ps, ps_seen, rt, rt_ab, rt_seen;
	var ptyn, ptyn_maybe, ptyn_ab, ptyn_seen;
	var lps, lps_seen;
	// the applications that announced their group in 3A, by group number, A as 2*type, B as 2*type+1
	var oda;
	// RT+: the tags for the current RadioText
	var rtp;
	// the other networks of EON, by their PI
	var eon;
	var state;
	// what twice arrived in fair blocks: the PI, and TP and PTY of block B, which help decode the blocks after
	var known_pi, pi_guess, pi_times, known_b, b_guess, b_times;
	const B_KNOWN = 0x07E0;
	// the soft bits of each segment of the name and the text, added up over its repeats, by the A/B flag
	// too, as long as the blocks fit what was added up: at most SUM_MAX, then halved, as if older ones
	// faded, and started afresh when a block fits it worse by CHANGED, about two clean bits, than its own best
	var sums;
	const SUM_MAX = 16, CHANGED = 64;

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
		rt_known = new Array(64).fill(false);
		ps_known = new Array(8).fill(false);
		ps_seen = 0;
		rt = new Array(64).fill(" ");
		rt_ab = -1;
		rt_seen = 0;
		ptyn = new Array(8).fill(" ");
		ptyn_maybe = new Array(8).fill(null);
		ptyn_ab = -1;
		ptyn_seen = 0;
		lps = new Uint8Array(32);
		lps_seen = 0;
		oda = new Map();
		rtp = [];
		eon = new Map();
		known_pi = null;
		pi_guess = null;
		pi_times = 0;
		known_b = null;
		b_guess = null;
		b_times = 0;
		sums = new Map();
		state = { synced: false, ok: 0, pi: null, ps: "", ps_view: "", rt: "", rt_view: "", rt_done: false, pty: null, tp: false, ta: false, ms: null, time: null,
			af: [], ptyn: "", lps: "", ecc: null, lang: null, stereo: null, apps: [], tags: [], running: false, others: [] };
		changed();
		if (log)
			log({ event: "reset" });
	}

	function changed() {
		update(JSON.parse(JSON.stringify(state)));
	}

	function hex(x) {
		return x.toString(16).toUpperCase().padStart(4, "0");
	}

	function quote(codes) {
		return '"' + codes.map(c => c == 0x0D ? "\\r" : char(c)).join("") + '"';
	}

	// the AF codes from 1 to 204 are 87.6 to 107.9 MHz
	function frequency(code) {
		return (87.5 + code / 10).toFixed(1);
	}

	// the list only from sure blocks, for an unsure one might add a frequency that is not there
	function alternatives(c, clean, notes) {
		const one = c >> 8, two = c & 255, said = [];
		for (const code of [one, two]) {
			if (code >= 1 && code <= 204) {
				const f = frequency(code);
				said.push(f);
				if (clean && !state.af.includes(f))
					state.af.push(f);
			} else if (code >= 224 && code <= 249) {
				said.push((code - 224) + " follow");
			} else if (code == 250) {
				said.push("LF/MF next");
				break;
			}
		}
		state.af.sort((a, b) => a - b);
		if (said.length)
			notes.push("AF " + said.join(" "));
	}

	// the applications of ODA that I know, by their AID
	const APPS = new Map([
		[0x4BD7, "RadioText Plus"], [0x4BD8, "RadioText Plus for eRT"], [0x6552, "enhanced RadioText"],
		[0xCD46, "traffic messages (TMC)"], [0xCD47, "traffic messages (TMC)"], [0x0093, "DAB cross-referencing"]]);
	// what the groups without an application carry
	const GROUPS = new Map([
		["5A", "transparent data"], ["5B", "transparent data"], ["6A", "in-house data"], ["6B", "in-house data"],
		["7A", "radio paging"], ["9A", "emergency warning"], ["13A", "enhanced paging"], ["15B", "fast basic tuning"]]);
	// the content types of RT+
	const TAGS = ["dummy", "title", "album", "track number", "artist", "composition", "movement", "conductor",
		"composer", "band", "comment", "genre", "news", "local news", "stock market", "sport", "lottery",
		"horoscope", "daily diversion", "health", "event", "scene", "cinema", "stupidity machine", "date and time",
		"weather", "traffic", "alarm", "advertisement", "URL", "other info", "short station name",
		"long station name", "programme now", "programme next", "programme part", "host", "editorial staff",
		"frequency", "homepage", "subchannel", "hotline phone", "studio phone", "other phone", "studio SMS",
		"other SMS", "hotline email", "studio email", "other email", "other MMS", "chat", "chat centre",
		"vote question", "vote centre", "reserved", "reserved", "private", "private", "private", "place",
		"appointment", "identifier", "purchase", "get data"];

	// a letter or digit, of any script
	const WORD = /[\p{L}\p{N}]/u;

	// the RT+ tags with their part of the RadioText, once it arrived. Only those
	// that start and end at a word boundary, all their characters and those around
	// them arrived: when the text changes, a tag can land for a moment on the text
	// before, and then almost always in the middle of a word
	function tagged() {
		state.tags = [];
		for (const [type, start, length] of rtp) {
			const end = start + length + 1;
			if (!type || end > state.rt.length)
				continue;
			if (start > 0 && (!rt_known[start - 1] || WORD.test(state.rt[start - 1])))
				continue;
			if (end < state.rt.length ? !rt_known[end] || WORD.test(state.rt[end]) : !rt_complete)
				continue;
			if (!rt_known.slice(start, end).every(k => k))
				continue;
			const text = state.rt.substr(start, length + 1).trim();
			if (text)
				state.tags.push({ type: type, name: TAGS[type], text: text });
		}
	}

	function radiotext_plus(b, c, d, clean, notes) {
		const tags = [
			[((b & 7) << 3) | (c >> 13), (c >> 7) & 63, (c >> 1) & 63],
			[((c & 1) << 5) | (d >> 11), (d >> 5) & 63, d & 31]];
		if (clean) {
			state.running = !!(b & 8);
			rtp = tags;
		}
		for (const [type, start, length] of tags)
			if (type)
				notes.push(TAGS[type] + " at " + start + "+" + (length + 1));
		notes.push(b & 8 ? "item running" : "no item running");
		notes.push("toggle " + ((b >> 4) & 1));
		tagged();
	}

	function other_network(b, c, d, version, clean, notes) {
		const pi = d;
		notes.push("other network PI " + hex(pi));
		// only sure groups count, for an unsure one might make up a network
		if (!clean)
			return;
		if (!eon.has(pi))
			eon.set(pi, { pi: pi, ps: new Array(8).fill(" "), seen: 0 });
		const other = eon.get(pi);
		if (version) {
			notes.push(b & 16 ? "traffic" : "no traffic");
			notes.push(b & 8 ? "traffic now" : "no traffic now");
			return;
		}
		const variant = b & 15;
		if (variant < 4) {
			other.ps[2 * variant] = char(c >> 8);
			other.ps[2 * variant + 1] = char(c & 255);
			other.seen |= 1 << variant;
			notes.push("name " + variant + " " + quote([c >> 8, c & 255]));
		} else if (variant == 4) {
			const said = [];
			for (const code of [c >> 8, c & 255])
				if (code >= 1 && code <= 204)
					said.push(frequency(code));
				else if (code >= 224 && code <= 249)
					said.push((code - 224) + " follow");
			notes.push("AF " + said.join(" "));
		} else if (variant <= 8) {
			notes.push("mapped " + ((c >> 8) >= 1 && (c >> 8) <= 204 ? frequency(c >> 8) : c >> 8) +
				" to " + ((c & 255) >= 1 && (c & 255) <= 204 ? frequency(c & 255) : c & 255));
		} else if (variant == 12) {
			notes.push("linkage " + hex(c));
		} else if (variant == 13) {
			notes.push("PTY " + (c >> 11) + (c & 1 ? " · traffic now" : ""));
		} else if (variant == 14) {
			notes.push("PIN " + hex(c));
		} else {
			notes.push("variant " + variant + " " + hex(c));
		}
		state.others = [...eon.values()].map(o => ({ pi: o.pi, ps: o.seen == 15 ? o.ps.join("") : "" }));
	}

	function block_type(word) {
		const s = syndrome(word);
		return OFFSETS.indexOf(s);
	}

	// the last 50 blocks: the share fit to read, and how many looked like noise
	function count(readable, lost) {
		history.push(lost ? 0 : readable ? 2 : 1);
		if (history.length > 50)
			history.shift();
		state.ok = Math.round(100 * history.filter(x => x == 2).length / history.length);
		return history.filter(x => x == 0).length;
	}

	// a character at pos of text, from sure blocks, or unsure ones
	function put(text, maybe, pos, code, clean, known) {
		const c = code == 0x0D ? "\r" : char(code);
		if (clean || maybe[pos] === c) {
			text[pos] = c;
			if (known)
				known[pos] = true;
		}
		maybe[pos] = c;
	}

	// valid: 0 for a block not received, 1 for one fit to read, 2 for a fair one, 3 for a sure one
	function parse() {
		const entry = { blocks: group.slice(), valid: valid.slice(), name: "", notes: [] };
		if (!valid[1]) {
			if (log)
				log(entry);
			return;
		}
		const notes = entry.notes;
		const b = group[1];
		const type = b >> 12, version = (b >> 11) & 1;
		const name = type + (version ? "B" : "A");
		entry.name = name;
		const clean = valid[1] == 3, fair = valid[1] >= 2;
			// block B says what the group is and where its parts go, so a sure one for the flags,
			// and a fair one for characters to count at once
		if (clean) {
			state.tp = !!(b & 0x400);
			state.pty = (b >> 5) & 31;
		}
		if (valid[0] == 3)
			state.pi = group[0];
		else if (clean && version && valid[2] == 3)
			state.pi = group[2];
		const app = oda.get(2 * type + version);
		if (type == 0 && valid[3]) {
			const addr = b & 3;
			if (clean) {
				state.ta = !!(b & 0x10);
				state.ms = (b & 8) ? "music" : "speech";
			}
			put(ps, ps_maybe, 2 * addr, group[3] >> 8, fair && valid[3] >= 2, ps_known);
			put(ps, ps_maybe, 2 * addr + 1, group[3] & 255, fair && valid[3] >= 2, ps_known);
			ps_seen |= 1 << addr;
				// as far as known, with a NUL for each character not known yet
			state.ps_view = ps.map((c, i) => ps_known[i] ? c : "\0").join("");
				// the name once all four parts arrived
			if (ps_seen == 15)
				state.ps = ps.join("");
			notes.push("name " + addr + " " + quote([group[3] >> 8, group[3] & 255]));
			notes.push(b & 0x10 ? "traffic now" : "no traffic now");
			notes.push(b & 8 ? "music" : "speech");
				// the decoder identification, one bit with each part, d3 first and stereo as d0 last
			const di = ["stereo", "artificial head", "compressed", "dynamic PTY"][3 - addr];
			notes.push(di + " " + (b & 4 ? "yes" : "no"));
			if (addr == 3 && clean)
				state.stereo = !!(b & 4);
			if (!version && valid[2])
				alternatives(group[2], clean && valid[2] == 3, notes);
		} else if (type == 1 && !version && valid[2]) {
			const variant = (group[2] >> 12) & 7;
			if (variant == 0) {
				if (clean && valid[2] == 3)
					state.ecc = group[2] & 255;
				notes.push("country code " + (group[2] & 255).toString(16).toUpperCase().padStart(2, "0"));
			} else if (variant == 3) {
				if (clean && valid[2] == 3)
					state.lang = group[2] & 0xFFF;
				notes.push("language " + (group[2] & 0xFFF).toString(16).toUpperCase());
			} else {
				notes.push("variant " + variant + " " + hex(group[2] & 0xFFF));
			}
			if (valid[3] && group[3])
				notes.push("programme item " + (group[3] >> 11) + ". " + ((group[3] >> 6) & 31) + ":" +
					String(group[3] & 63).padStart(2, "0"));
		} else if (type == 2) {
			const ab = (b >> 4) & 1, addr = b & 15;
			if (ab != rt_ab && fair) {
					// the A/B flag changes with a new text
				rt.fill(" ");
				rt_maybe.fill(null);
				rt_known.fill(false);
				rt_seen = 0;
				rt_ab = ab;
			}
			if (!version && valid[2] && valid[3]) {
				put(rt, rt_maybe, 4 * addr, group[2] >> 8, fair && valid[2] >= 2, rt_known);
				put(rt, rt_maybe, 4 * addr + 1, group[2] & 255, fair && valid[2] >= 2, rt_known);
				put(rt, rt_maybe, 4 * addr + 2, group[3] >> 8, fair && valid[3] >= 2, rt_known);
				put(rt, rt_maybe, 4 * addr + 3, group[3] & 255, fair && valid[3] >= 2, rt_known);
				rt_seen |= 1 << addr;
				notes.push("text " + 4 * addr + " " + quote([group[2] >> 8, group[2] & 255, group[3] >> 8, group[3] & 255]));
			} else if (version && valid[3]) {
				put(rt, rt_maybe, 2 * addr, group[3] >> 8, fair && valid[3] >= 2, rt_known);
				put(rt, rt_maybe, 2 * addr + 1, group[3] & 255, fair && valid[3] >= 2, rt_known);
				rt_seen |= 1 << addr;
				notes.push("text " + 2 * addr + " " + quote([group[3] >> 8, group[3] & 255]));
			}
			notes.push("A/B " + "AB"[ab]);
				// the text up to its end or the first part not seen yet
			let text = "";
			rt_complete = true;
			for (let i = 0; i < 64; ++i) {
				if (rt[i] == "\r")
					break;
				if (!(rt_seen & (1 << (version ? i >> 1 : i >> 2)))) {
					rt_complete = false;
					break;
				}
				text += rt[i];
			}
			state.rt = text.trimEnd();
				// as far as any part arrived, with a NUL for each character not known yet
			const size = version ? 2 : 4;
			let view = "";
			for (let i = 0; i < 64 && rt_seen >> Math.floor(i / size); ++i) {
				if (rt_known[i] && rt[i] == "\r")
					break;
				view += rt_known[i] ? rt[i] : "\0";
			}
			state.rt_view = rt_complete ? view.trimEnd() : view;
				// all of it arrived, and every character for sure
			state.rt_done = rt_complete && rt_known.slice(0, text.length).every(k => k);
			tagged();
		} else if (type == 3 && !version && valid[2] && valid[3]) {
			const target = b & 31;
			const target_name = (target >> 1) + (target & 1 ? "B" : "A");
			const aid = group[3];
			const what = APPS.get(aid) || "application " + hex(aid);
			if (clean && valid[3] == 3 && target) {
				oda.set(target, aid);
				state.apps = [...new Set([...oda.values()].map(a => APPS.get(a) || "AID " + hex(a)))];
			}
			notes.push(what + (target ? " in group " + target_name : " in 3A only") + ", message " + hex(group[2]));
		} else if (type == 4 && !version && clean && valid[2] == 3 && valid[3] == 3) {
			const mjd = ((b & 3) << 15) | (group[2] >> 1);
			const hour = ((group[2] & 1) << 4) | (group[3] >> 12);
			const minute = (group[3] >> 6) & 63;
			const offset = (group[3] & 31) * (group[3] & 32 ? -30 : 30);
			if (hour < 24 && minute < 60) {
				state.time = { utc: Date.UTC(1858, 10, 17) + mjd * 86400000 + (hour * 60 + minute) * 60000, offset: offset };
				notes.push("clock " + new Date(state.time.utc).toISOString().slice(0, 16).replace("T", " ") +
					" UTC, local " + (offset < 0 ? "\u2212" : "+") + Math.abs(offset / 60) + " h");
			}
		} else if (type == 10 && !version && valid[2] && valid[3]) {
			const ab = (b >> 4) & 1, addr = b & 1;
			if (ab != ptyn_ab && fair) {
				ptyn.fill(" ");
				ptyn_maybe.fill(null);
				ptyn_seen = 0;
				ptyn_ab = ab;
			}
			const codes = [group[2] >> 8, group[2] & 255, group[3] >> 8, group[3] & 255];
			codes.forEach((code, i) => put(ptyn, ptyn_maybe, 4 * addr + i, code, fair && valid[i < 2 ? 2 : 3] >= 2));
			ptyn_seen |= 1 << addr;
			if (ptyn_seen == 3)
				state.ptyn = ptyn.join("").trim();
			notes.push("programme type name " + addr + " " + quote(codes));
		} else if (type == 14 && valid[3]) {
			other_network(b, group[2], group[3], version, clean && valid[2] == 3 && valid[3] == 3, notes);
		} else if (type == 15 && !version && !app && valid[2] && valid[3]) {
				// the long name, 32 bytes of UTF-8, only from sure blocks
			const addr = b & 7;
			const bytes = [group[2] >> 8, group[2] & 255, group[3] >> 8, group[3] & 255];
			if (clean && valid[2] == 3 && valid[3] == 3) {
				lps.set(bytes, 4 * addr);
				lps_seen |= 1 << addr;
				let end = lps.indexOf(0x0D);
				if (end < 0)
					end = 32;
				if ((lps_seen & ((1 << Math.ceil(end / 4)) - 1)) == (1 << Math.ceil(end / 4)) - 1)
					state.lps = new TextDecoder().decode(lps.subarray(0, end)).trim();
			}
			notes.push("long name " + 4 * addr + " " + bytes.map(x => x.toString(16).toUpperCase().padStart(2, "0")).join(" "));
		}
		if (app) {
			notes.push(APPS.get(app) || "application " + hex(app));
			if (app == 0x4BD7 && valid[2] && valid[3])
				radiotext_plus(b, group[2], group[3], clean && valid[2] == 3 && valid[3] == 3, notes);
		} else if (GROUPS.has(name)) {
			notes.push(GROUPS.get(name));
		}
		if (log)
			log(entry);
		changed();
	}

	function block(type, data, clean, fair) {
		const pos = POSITION[type];
		group[pos] = data;
		valid[pos] = clean ? 3 : fair ? 2 : 1;
		if (pos == 3) {
			parse();
			valid.fill(0);
		}
	}

	// what is known of a block of this type, as decode takes it
	function known(type) {
		if ((type == A || type == CP) && known_pi !== null)
			return 0xFFFF << 16 | known_pi;
		if (type == B && known_b !== null)
			return B_KNOWN << 16 | known_b;
		return 0;
	}

	// a fair block: the PI or TP and PTY it has, once twice the same, help from then on
	function learn(type, data) {
		if (type == A || type == CP) {
			pi_times = data === pi_guess ? pi_times + 1 : 1;
			pi_guess = data;
			if (pi_times >= 2) {
				if (known_pi !== null && known_pi !== data)
					sums.clear();
				known_pi = data;
			}
		} else if (type == B) {
			const b = data & B_KNOWN;
			b_times = b === b_guess ? b_times + 1 : 1;
			b_guess = b;
			if (b_times >= 2)
				known_b = b;
		}
	}

	function decode_block(first, second) {
		for (let i = 0; i < 26; ++i)
			block_soft[i] = softs[(soft_pos + i) % 26];
		return decode(block_soft, OFFSETS[first], second < 0 ? -1 : OFFSETS[second], known(first), second < 0 ? 0 : known(second));
	}

	// the segment a block of the name or the text carries, as a fair block B said, or null
	function segment(type) {
		if (valid[1] < 2)
			return null;
		const b = group[1], kind = b >> 12, version = (b >> 11) & 1;
		if (kind == 0 && type == D)
			return "ps" + (b & 3);
		if (kind == 2 && (type == D || type == C && !version))
			return "rt" + version + ((b >> 4) & 1) + (b & 15) + (type == C ? "c" : "d");
		return null;
	}

	// the soft weight that disagrees with the codeword of data as a block of type
	function cost_of(data, type, soft) {
		const codeword = (data << 10 | check(data)) ^ OFFSETS[type];
		let cost = 0;
		for (let i = 0; i < 26; ++i)
			if (((codeword >> (25 - i)) & 1) != (soft[i] < 0))
				cost += Math.abs(soft[i]);
		return cost;
	}

	// the block decoded from its repeats added up, if it fits them, and itself added
	function repeated(key, type, result) {
		let sum = sums.get(key);
		if (!sum)
			sums.set(key, sum = { soft: new Int32Array(26), n: 0 });
		if (sum.n) {
				// what the repeats so far say, against what this block says alone
			const mean = new Int8Array(26);
			for (let i = 0; i < 26; ++i)
				mean[i] = Math.max(-127, Math.min(127, Math.round(sum.soft[i] / sum.n)));
			const before = decode(mean, OFFSETS[type], -1, 0, 0) & 0xFFFF;
			if (cost_of(before, type, block_soft) - cost_of(result & 0xFFFF, type, block_soft) > CHANGED) {
				sum.soft.fill(0);
				sum.n = 0;
			} else {
				for (let i = 0; i < 26; ++i)
					mean[i] = Math.max(-127, Math.min(127, Math.round((sum.soft[i] + block_soft[i]) / (sum.n + 1))));
				result = decode(mean, OFFSETS[type], -1, 0, 0);
			}
		}
		for (let i = 0; i < 26; ++i)
			sum.soft[i] += block_soft[i];
		if (++sum.n >= SUM_MAX) {
			for (let i = 0; i < 26; ++i)
				sum.soft[i] = Math.round(sum.soft[i] / 2);
			sum.n /= 2;
		}
		return result;
	}

	// before sync, with the PI known: the last 26 bits as block A or C' of it, if they cost at most COST
	// to fit and no more than an eighth of their soft weight, as weak noise could fit it cheaply
	function known_block() {
		if (known_pi === null)
			return -1;
		let total = 0;
		for (let i = 0; i < 26; ++i)
			total += Math.abs(softs[i]);
		for (const type of [A, CP]) {
			const codeword = (known_pi << 10 | check(known_pi)) ^ OFFSETS[type];
			let cost = 0;
			for (let i = 0; i < 26; ++i)
				if (((codeword ^ word) >> (25 - i)) & 1)
					cost += Math.abs(softs[(soft_pos + i) % 26]);
			if (cost <= COST && 8 * cost <= total)
				return type;
		}
		return -1;
	}

	// soft: positive for a zero, negative for a one
	function bit(soft) {
		const b = soft < 0 ? 1 : 0;
		softs[soft_pos] = soft;
		soft_pos = (soft_pos + 1) % 26;
		word = ((word << 1) | b) & 0x3FFFFFF;
		++bits;
		if (!synced) {
				// two good blocks in a row, 26 bits apart and in order
			let type = block_type(word), data = word >>> 10;
			if (type < 0) {
				type = known_block();
				if (type < 0)
					return;
				data = known_pi;
			}
			if (bits == 26 && (type == expected || (expected == C && type == CP))) {
				synced = true;
				history = [];
				state.synced = true;
				if (log)
					log({ event: "synced" });
				valid.fill(0);
				const result = decode_block(type, -1);
				const margin = (result >>> 17) & 255, cost = (result >>> 25) & 63, known = data === known_pi;
				block(type, data, known || margin >= SURE && cost <= SURE_COST, known || margin >= FAIR && cost <= SURE_COST);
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
			// every block through the ordered statistics in the module, for the block we expect,
			// block C or C' as a fair block B said, or both if it was not fair
		let first = expected, second = expected == C ? CP : -1;
		if (expected == C && valid[1] >= 2) {
			first = (group[1] >> 11) & 1 ? CP : C;
			second = -1;
		}
		let result = decode_block(first, second);
		const key = second < 0 ? segment(first) : null;
		if (key !== null)
			result = repeated(key, first, result);
		const margin = (result >>> 17) & 255, cost = (result >>> 25) & 63, found = result >>> 31;
		const data = result & 0xFFFF;
		const lost = !found && (cost > COST || margin < LOST);
		const type = lost || !found && margin < USE ? -1 : result & 0x10000 ? second : first;
		const clean = found || margin >= SURE && cost <= SURE_COST;
		const fair = found || margin >= FAIR && cost <= SURE_COST;
		if (fair && !found)
			learn(type, data);
		const bad = count(type >= 0, lost);
		if (type >= 0)
			block(type, data, clean, fair);
		else if (POSITION[expected] == 3) {
			if (valid.some(v => v))
				parse();
			valid.fill(0);
		}
		expected = type >= 0 ? NEXT[type] : NEXT[expected];
		if (bad > 20) {
				// lost: start looking for the blocks again
			synced = false;
			state.synced = false;
			if (log)
				log({ event: "lost" });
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
