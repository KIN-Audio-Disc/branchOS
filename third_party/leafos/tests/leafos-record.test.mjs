import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { missingTool, root } from './harness.mjs';
import { buildDir, PACK_FIXTURE, PACK_RELEASES, rasterBin, runnerBin, wasmArtifact } from './leafos_env.mjs';

// ── WHICH RECORD IS PLAYING, from the module (v0.12.4), PUBLISHED bytes ─────
//
// The PLAYING like is written to the USER IMAGE's bit for a RECORD index, and a
// host only knows a transport entry (release, track). Before this export a page
// could bind only by ASSUMING a numbering — release index == record ordinal —
// which is a coincidence of a one-song-per-release fixture and a lie for any
// real track list. `lk_wasm_record_current()` removes the guess: the catalog
// owner answers with the record's index, and the host binds THAT.
//
// The proof is the round trip, end to end on the committed module: mount the
// real pack, read the ordinal, bind it, read the name back, and the like the
// hold would take lands on that record's bit.
test('wasm record: lk_wasm_record_current names the playing record, and the bind reads it back', () => {
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	const pack = readFileSync(PACK_FIXTURE);
	assert.equal(typeof wasm.lk_wasm_record_current, 'function', 'lk_wasm_record_current is EXPORTED');
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	assert.equal(wasm.lk_wasm_record_current(), -1, 'no mount: no ordinal (-1, never record 0)');
	assert.equal(wasm.lk_wasm_record(), -1, 'and nothing is named yet');

	// Bind the pack at the first byte past core state, exactly as a page does.
	const base = wasm.lk_wasm_heap_base();
	const need = base + pack.length + 64;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	new Uint8Array(wasm.memory.buffer).set(pack, base);
	assert.equal(wasm.lk_wasm_pack_bind(base, pack.length), 0, 'the pack mounts');
	wasm.lk_wasm_tick();

	// The mount loads the current release into the transport, so an entry is
	// playing and it HAS a record ordinal — inside the LIKED bitset's 256.
	const ordinal = wasm.lk_wasm_record_current();
	assert.ok(ordinal >= 0, `the playing record has an ordinal (${ordinal})`);
	assert.ok(ordinal < 256, 'and the bind can address it (the LIKED bitset holds 256)');
	console.log(`RECORD current ordinal=${ordinal}`);

	// A pure read: a second call, and a tick, answer the same number.
	assert.equal(wasm.lk_wasm_record_current(), ordinal, 'a second read is the same answer');
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_record_current(), ordinal, 'and a tick does not move it (state-only)');

	// THE HOST HALF OF THE LIKE, proven: bind what the module reported and read
	// the SAME number back. No guessed index, and the name validates against the
	// transport entry on every read.
	assert.equal(wasm.lk_wasm_record_bind(ordinal), 0, `the host binds the ordinal the module reported (${ordinal})`);
	assert.equal(wasm.lk_wasm_record(), ordinal, `lk_wasm_record() reads ${ordinal} back`);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_record(), ordinal, 'and the name survives a tick (the entry did not move)');

	// The name is a RECORD, not a release: it addresses the image's bit, and the
	// PLAYING like readback is that same bit.
	const wasLiked = wasm.lk_wasm_liked(ordinal);
	assert.equal(wasm.lk_wasm_playing_liked(ordinal), wasLiked, 'the PLAYING readback is the image bit for that record');
	assert.equal(wasm.lk_wasm_liked_toggle(ordinal), 0, 'the bit is addressable (the ordinal is a real record)');
	assert.notEqual(wasm.lk_wasm_liked(ordinal), wasLiked, 'and toggling it moved that record\'s bit');
	wasm.lk_wasm_liked_toggle(ordinal);
	assert.equal(wasm.lk_wasm_liked(ordinal), wasLiked, 'a second toggle restores it');

	// Nothing named after a clear, and no ordinal: an unmount cannot leave a
	// stale number behind for the next bind.
	assert.equal(wasm.lk_wasm_record_bind(-1), 0, 'the host clears the name');
	assert.equal(wasm.lk_wasm_record(), -1, 'and it reads -1');
	wasm.lk_wasm_pack_clear();
	assert.equal(wasm.lk_wasm_record_current(), -1, 'a cleared pack has no ordinal');
});

