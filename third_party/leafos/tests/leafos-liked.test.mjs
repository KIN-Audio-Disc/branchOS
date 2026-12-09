import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { missingTool, root } from './harness.mjs';
import { buildDir, PACK_FIXTURE, PACK_RELEASES, rasterBin, runnerBin, wasmArtifact } from './leafos_env.mjs';

// ── ONE LIKED, NOT TWO (v0.16.1) ──────────────────────────────────────────
// The PLAYING hold XORed a crate-row bitset in the core while the PLAYLIST
// screen counted the user image's record-index bitset, so a like on the
// transport screen never reached the LIKED row. The bridge now reports the ONE
// store in both directions: whatever the host toggles shows up in
// `lk_wasm_playing_liked` / `_mask`, and whatever a hold writes shows up in
// `lk_wasm_liked` / `lk_wasm_liked_count` / the LIKED row. The export list is
// unchanged by this release — the two readbacks kept their names, arity and pin
// entry, and only the bytes behind them moved.
test('wasm liked: the toggle, the row and the readbacks are ONE bitset', () => {
	const wasm = new WebAssembly.Instance(
		new WebAssembly.Module(readFileSync(wasmArtifact)),
		{}
	).exports;
	assert.equal(wasm.lk_wasm_init(), 1, 'a fresh core');
	assert.equal(wasm.lk_wasm_screen_req(2), 0, 'PLAYING requested');
	wasm.lk_wasm_tick();
	wasm.lk_wasm_tick();

	// 1. THE DIRECT VERB IS THE ONE STORE. With the wedge band gone, no input
	//    radius silently likes a record: the host names the record and calls the
	//    toggle. Every readback must agree, which is the contract's condition
	//    that the state is SHOWN through the same bitset.
	assert.equal(wasm.lk_wasm_playing_liked_mask() >>> 0, 0, 'nothing is liked');
	assert.equal(wasm.lk_wasm_liked_count(), 0, 'the image agrees');
	assert.equal(wasm.lk_wasm_record(), -1, 'nothing is named yet');
	assert.equal(wasm.lk_wasm_record_bind(5), 0, 'the host names record 5');
	assert.equal(wasm.lk_wasm_record(), 5, 'and reads it back');
	assert.equal(wasm.lk_wasm_record_bind(256), -4, 'a name past the bitset refuses');
	assert.equal(wasm.lk_wasm_record(), 5, 'and the refusal kept the old name');
	assert.equal(wasm.lk_wasm_liked_toggle(5), 0, 'the host likes record 5');
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_liked(5), 1, 'the toggle likes the NAMED record');
	assert.equal(wasm.lk_wasm_playing_liked(5), 1, 'the PLAYING readback reports it');
	assert.equal(wasm.lk_wasm_liked_count(), 1, 'one like');
	assert.equal(wasm.lk_wasm_playlist_row_len(0), 1, 'and the LIKED row counts it');
	assert.equal(wasm.lk_wasm_record_bind(-1), 0, 'the host clears the name');
	assert.equal(wasm.lk_wasm_record(), -1, 'and it reads -1');
	assert.equal(wasm.lk_wasm_liked_toggle(5), 0, 'unlike record 5');
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_liked(5), 0, 'the bit is clear after the toggle');
	assert.equal(wasm.lk_wasm_liked_count(), 0, 'and the image is empty again');

	// 2. THE HOST'S TOGGLE IS THE SAME STORE. Every reader of the old core
	//    bitset now reads the image, so one host call moves all of them.
	assert.equal(wasm.lk_wasm_liked_toggle(3), 0, 'the host likes record 3');
	assert.equal(wasm.lk_wasm_liked(3), 1, 'lk_wasm_liked reads it');
	assert.equal(wasm.lk_wasm_playing_liked(3), 1, 'lk_wasm_playing_liked reads the same bit');
	assert.equal(
		wasm.lk_wasm_playing_liked_mask() >>> 0,
		1 << 3,
		'and the mask packs it (word 0 = records 0..31)'
	);
	assert.equal(wasm.lk_wasm_liked_count(), 1, 'the count is 1');
	assert.equal(wasm.lk_wasm_playlist_row_len(0), 1, 'and the PLAYLIST LIKED row counts it');
	// The mask is a 32-bit WINDOW on a 256-bit set: bit 40 is liked, invisible to
	// the mask, still counted — which is exactly the old export's documented
	// shape, now over records instead of crate rows.
	assert.equal(wasm.lk_wasm_liked_toggle(40), 0, 'the host likes record 40');
	assert.equal(wasm.lk_wasm_playing_liked(40), 1, 'which the per-index readback sees');
	assert.equal(wasm.lk_wasm_playing_liked_mask() >>> 0, 1 << 3, 'the mask cannot: 40 is word 1');
	assert.equal(wasm.lk_wasm_liked_count(), 2, 'the count can: two records');
	// 3. BOUNDED, AND TWICE IS THE ORIGINAL.
	assert.equal(wasm.lk_wasm_liked_toggle(256), -4, 'record 256 refuses (the bound is 256)');
	assert.equal(wasm.lk_wasm_liked_count(), 2, 'and wrote nothing');
	assert.equal(wasm.lk_wasm_liked_toggle(3), 0, 'unlike 3');
	assert.equal(wasm.lk_wasm_liked_toggle(40), 0, 'unlike 40');
	assert.equal(wasm.lk_wasm_liked_count(), 0, 'back to an empty image');
	assert.equal(wasm.lk_wasm_playing_liked_mask() >>> 0, 0, 'and an empty mask');
	assert.equal(wasm.lk_wasm_playlist_row_len(0), 0, 'and an empty LIKED row');
	// No record is named, so there is nothing for a pip to mark. The pip pixel
	// count belonged to the retired C PLAYING layout; the surviving claim is the
	// readback: no name, no liked bits, empty LIKED row.
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_record(), -1, 'no record is named');

	// 4. THE SAVE CARRIES IT — the persistence half of "one store".
	assert.equal(wasm.lk_wasm_liked_toggle(9), 0, 'like record 9');
	assert.equal(wasm.lk_wasm_user_save(), 4814, 'the image saves');
	const saved = new Uint8Array(
		new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_user_blob(), 4814)
	).slice();
	assert.equal(wasm.lk_wasm_init(), 1, 're-init: a fresh, empty image');
	assert.equal(wasm.lk_wasm_playing_liked(9), 0, 'no like');
	new Uint8Array(wasm.memory.buffer).set(saved, wasm.lk_wasm_user_blob());
	assert.equal(wasm.lk_wasm_user_load(4814), 0, 'the image loads');
	assert.equal(wasm.lk_wasm_liked(9), 1, 'the like is back');
	assert.equal(wasm.lk_wasm_playing_liked(9), 1, 'and the PLAYING readback agrees');
	assert.equal(wasm.lk_wasm_playing_liked_mask() >>> 0, 1 << 9, 'and so does the mask');
	assert.equal(wasm.lk_wasm_liked_count(), 1, 'one like, one store');
});

