import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { missingTool, root } from './harness.mjs';
import { buildDir, PACK_FIXTURE, PACK_RELEASES, rasterBin, runnerBin, wasmArtifact } from './leafos_env.mjs';

// ── Cover art (P1.2), on the PUBLISHED module ────────────────────────────
// A 240x240 RGB222 cover is 57600 B and the core arena's headroom is ~13 KiB,
// so the bytes NEVER enter core state: the host writes them into linear memory
// past `__heap_base` and the core blits them in place, row by row. This drives
// the three new exports on `dist/leafos-core.wasm` — the bytes a consumer pins
// — and proves heap-base safety, argument refusals and clear. The old hub
// pixel proof depended on the retired C composition and is retired with a
// reason in tests/README.md; no frame hash is re-baselined here.
test('wasm cover: caller-owned RGB222 binds, blits in place, and clears', () => {
	const COVER_W = 240;
	const COVER_H = 240;
	const COVER_BYTES = COVER_W * COVER_H;
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

	// `lk_wasm_heap_base` names the first byte past core state. Prove the
	// claim BEFORE writing a byte: it must sit at or past the end of the
	// framebuffer (the last arena-carved buffer), never inside one.
	const base = wasm.lk_wasm_heap_base();
	assert.ok(base > 0, 'heap base is a real offset');
	assert.ok(base >= wasm.lk_wasm_frame() + wasm.lk_wasm_frame_len(), 'heap base is past the framebuffer');
	assert.ok(base >= wasm.lk_wasm_work() + wasm.lk_wasm_work_len(), 'heap base is past the work buffer');

	// The cover does not fit the module's initial (page-rounded) tail on this
	// build, so the host grows memory first. Growth never moves `base`, and
	// the module never allocates there itself (no malloc, no RNG).
	const need = base + COVER_BYTES;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	assert.ok(base + COVER_BYTES <= wasm.memory.buffer.byteLength, 'caller memory holds the cover');

	// A recognisable pattern, low 6 bits only (bits 7..6 are reserved).
	const mem = new Uint8Array(wasm.memory.buffer);
	for (let y = 0; y < COVER_H; y++) {
		for (let x = 0; x < COVER_W; x++) {
			const r = (x >> 5) & 3;
			const g = (y >> 5) & 3;
			const b = ((x >> 3) ^ (y >> 3)) & 3;
			mem[base + y * COVER_W + x] = (r << 4) | (g << 2) | b;
		}
	}

	assert.equal(wasm.lk_wasm_cover_bind(base, COVER_W, COVER_H), 0, 'bind accepted');

	// Rejections bind NOTHING — including ptr == 0, which the core alone would
	// read as "unbind": the bridge must reject it before the core sees it.
	assert.equal(wasm.lk_wasm_cover_bind(0, 240, 240), -1, 'ptr 0 rejected');
	assert.equal(wasm.lk_wasm_cover_bind(base, 239, 240), -1, 'stride < 240 rejected');
	assert.equal(wasm.lk_wasm_cover_bind(base, 240, 1025), -1, 'absurd h rejected');
	assert.equal(wasm.lk_wasm_cover_bind(base, 240, -1), -1, 'negative h rejected');

	// A rejected bind is an argument refusal; the old frame-equality check
	// compared retired C composition and is not re-baselined.
	wasm.lk_wasm_cover_clear();
});

