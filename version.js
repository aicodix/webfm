/*
Which version of the page is running: a fingerprint of the files it runs from

Copyright 2026 Ahmet Inan <inan@aicodix.de>
*/

/*
GitHub Pages serves the files as they are, without a build step, so the page can't know its commit.
The fingerprint is BLAKE2s over each file's name, length and bytes, in the order page_files lists them,
version.js last, so it names exactly the files the page runs from, this list included.
The page starts its worker and worklet with the fingerprint in their URLs, so the browser never mixes
those files with older ones from its cache.
`node version.mjs` gives the same for a checkout and finds the commits that have it.
*/

import { BLAKE2s } from "./blake2s.js";

/* the files the page runs from, version.js last */
export const page_files = [
	"index.html", "worker.js", "audio.js", "e4000.js", "r820t.js", "rtl2832u.js", "rds.js",
	"webfm.wasm", "blake2s.js", "version.js"
];

/* the first 4 bytes of BLAKE2s-256 over each name, a zero byte, its length as u32 little endian and its bytes, as 8 hex digits */
export function fingerprint(files) {
	const hash = new BLAKE2s(32);
	const text = new TextEncoder();
	for (const [name, bytes] of files) {
		const len = bytes.length;
		hash.update(text.encode(name));
		hash.update(Uint8Array.of(0, len & 255, len >> 8 & 255, len >> 16 & 255, len >>> 24));
		hash.update(bytes);
	}
	return Array.from(hash.digest().subarray(0, 4), byte => byte.toString(16).padStart(2, "0")).join("");
}

/*
The fingerprint of the page: get(name) gives the bytes of a file, by default fetched next to this module.
Never from the browser's HTTP cache unchecked: a cached copy up to ten minutes old, GitHub Pages' max-age,
could differ from what the server has now.
*/
export async function running(get = fetched(new URL("./", import.meta.url))) {
	const files = [];
	for (const name of page_files)
		files.push([name, await get(name)]);
	return fingerprint(files);
}

const fetched = base => async name => {
	const response = await fetch(new URL(name, base), { cache: "no-cache" });
	if (!response.ok)
		throw new Error(name + ": " + response.status);
	return new Uint8Array(await response.arrayBuffer());
};
