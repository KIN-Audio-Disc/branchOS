import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { missingTool, root } from './harness.mjs';
import { buildDir, PACK_FIXTURE, PACK_RELEASES, rasterBin, runnerBin, wasmArtifact } from './leafos_env.mjs';

// ── BROWSE IS REACHABLE FROM THE WHEEL (v0.12.5), on the PUBLISHED module ───
//
// The defect this closes is an INPUT defect, so only input can prove it fixed.
// Every BROWSE gate before it SET the cursor (`lk_browse_set`) and read it
// back, which is exactly how a wheel that could not leave the grid's first row
// shipped: `lk_browse_move(&c->browse, steps, 0)` (src/input.c) wrapped inside
// the three columns, so twelve detents measured 1,2,0,1,2,0,… and the grid's
// rows were unreachable (LK_EV_SWIPE was a stub, and a tap can only address the
// three visible rows). With the TEN releases this fixture holds, cell 9 — the
// tenth release — could not be reached by wheel or by finger. GROUNDWORK §10,
// measured, not inferred.
//
// This is the thing a human physically cannot do on the old bytes: with the
// REAL pack mounted, nine LK_EV_ROTATE detents through lk_wasm_event /
// lk_wasm_tick must land the cursor on 9, and one more wraps to 0. The readback is `lk_wasm_browse_cursor()` — the same number the
// page draws its cursor tile from, so a green here is a green on the page.
const EV_ROTATE = 1; // leafos_core_events.h LK_EV_ROTATE
test('wasm browse: nine wheel detents reach the tenth release', () => {
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	const pack = readFileSync(PACK_FIXTURE);

	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

	// Mount the fixture through the published bind, exactly as a page does.
	const base = wasm.lk_wasm_heap_base();
	const need = base + pack.length + 64;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	new Uint8Array(wasm.memory.buffer).set(pack, base);
	assert.equal(wasm.lk_wasm_pack_bind(base, pack.length), 0, 'the pack mounts');
	assert.equal(wasm.lk_wasm_pack_count(), PACK_RELEASES, 'the shipped catalogue is ten releases');

	wasm.lk_wasm_screen_req(1); // LK_SCREEN_BROWSE
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_screen(), 1, 'the module is on BROWSE');
	assert.equal(wasm.lk_wasm_browse_cursor(), 0, 'the cursor parks on the first release');

	// Nine detents, one tick each: the cursor must walk the LINEAR cells and
	// be read back after every one — 1,2,3,…,9. The old bytes walk 1,2,0,1,2,…
	const walked = [];
	for (let i = 1; i < PACK_RELEASES; i++) {
		wasm.lk_wasm_event(EV_ROTATE, 1, 0, 0);
		wasm.lk_wasm_tick();
		walked.push(wasm.lk_wasm_browse_cursor());
	}
	assert.deepEqual(
		walked,
		Array.from({ length: PACK_RELEASES - 1 }, (_, i) => i + 1),
		`one detent is one cell in row-major order (read: ${walked.join(',')})`,
	);
	assert.equal(walked.at(-1), PACK_RELEASES - 1, 'the LAST release (cell 9) is reached');

	// The last cell is a SEAM, not a stop: the cursor wraps modulo the count (the infinite strip).
	// wrap to 0, so a fast wheel cannot fly off the end of the catalogue.
	wasm.lk_wasm_event(EV_ROTATE, 1, 0, 0);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_browse_cursor(), 0, 'a detent at the last release wraps to 0');

	// From the wrap point it walks back, so every cell is reachable from both directions.
	wasm.lk_wasm_event(EV_ROTATE, -1, 0, 0);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_browse_cursor(), PACK_RELEASES - 1, 'returning from the wrap lands back on the last release');
	for (let i = PACK_RELEASES - 2; i >= 0; i--) {
		wasm.lk_wasm_event(EV_ROTATE, -1, 0, 0);
		wasm.lk_wasm_tick();
		assert.equal(wasm.lk_wasm_browse_cursor(), i, `a -1 detent lands on cell ${i}`);
	}
	wasm.lk_wasm_event(EV_ROTATE, -1, 0, 0);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_browse_cursor(), PACK_RELEASES - 1, 'a -1 detent at cell 0 wraps to the last release');
});

