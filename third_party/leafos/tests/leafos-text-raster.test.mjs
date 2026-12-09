import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { missingTool, root } from './harness.mjs';
import { buildDir, PACK_FIXTURE, PACK_RELEASES, rasterBin, runnerBin, wasmArtifact } from './leafos_env.mjs';

import { expectFrame } from './expect_table.mjs';
import { GLYPH_BYTES } from './text_run_abi.mjs';

const TEXT_SKIP = missingTool('cmake') || missingTool('clang')
  ? 'cmake + clang are required to build the native leafos runner'
  : false;

function runRasterGate(name) {
  return execFileSync(rasterBin, ['--gate', name], { encoding: 'utf8' });
}

// ── The sampler: pixels, not runs (docs/GLYPH_RUN.md §1.1) ────────────────
// text-run-parity proves the RUN array is identical native vs wasm. This gate
// proves the PIXELS are: the same metrics, the same atlas bytes and the same
// draw produce a byte-identical working plane on both. If a float sneaks into
// the scale, if a second sincos table appears, or if the sampler rounds
// differently per target, this is the gate that goes red — the run array would
// still match.
//
// The atlas is SYNTHETIC and generated from one formula on both sides
// (tests/test_text_raster.c documents it): the real 232x232 atlas is 161 KB of
// licence-encumbered baked data that a clean checkout does not have, and a
// gate that needs a font is not a gate. `A(x, y) = (x*16 + y*3 + 7) & 0xFF`,
// all three channels, 32x32, row-major, top-down.
const RASTER_ATLAS_W = 32;
const RASTER_ATLAS_H = 32;
const RASTER_TEXT = 'LEAF S';
// tests/scenes_expect.c, row `text_raster_golden` — the same row the C gate
// text-raster-golden prints, so the two halves cannot hold different numbers.
const RASTER_FRAME = expectFrame('text_raster_golden');

function syntheticAtlasValue(x, y) {
	return (x * 16 + y * 3 + 7) & 0xff;
}

// The synthetic face of tests/test_text_raster.c, sorted by codepoint (the
// layout binary search requires it): cp, adv, bear_x, bear_y, ax, ay, w, h,
// atlas, flags.
const RASTER_GLYPHS = [
	[0x0020, 500, 0, 0, 0, 0, 0, 0, 0, 0], // space: no ink
	[0x0041, 500, 0, -250, 0, 8, 8, 8, 1, 1], // A
	[0x0045, 500, 0, -250, 8, 0, 8, 8, 2, 1], // E
	[0x0046, 500, 0, -250, 8, 8, 8, 8, 3, 1], // F
	[0x004C, 500, 0, -250, 0, 0, 8, 8, 4, 1], // L
	[0x004F, 500, 0, -250, 0, 0, 8, 8, 5, 1], // O (cell 0 again)
	[0x0053, 500, 0, -250, 8, 0, 8, 8, 6, 1] // S (cell 1 again)
];
const RASTER_FACE = { upm: 1000, ascender: 958, descender: -242, pxrange: 1024, bake: 32, linegap: 0 };

test('text-raster-determinism: native and wasm rasterise one draw to identical pixels', { skip: TEXT_SKIP }, () => {
	const out = runRasterGate('text-raster-determinism');
	const m = out.match(/TRDET frame=(0x[0-9a-f]{16})/);
	assert.ok(m, 'the native raster gate must print its frame hash');
	assert.equal(m[1], RASTER_FRAME, 'the pinned native frame hash moved');
	assert.match(out, /text-raster-determinism: PASS/, 'the native half must pass on its own');

	const wasm = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmArtifact)), {}).exports;
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

	// Scratch space above the core's own state (lk_wasm_heap_base is the first
	// writable byte past it).
	let base = wasm.lk_wasm_heap_base();
	const atlasBytes = RASTER_ATLAS_W * RASTER_ATLAS_H * 3;
	const glyphBytes = RASTER_GLYPHS.length * GLYPH_BYTES;
	const need = base + atlasBytes + glyphBytes + 1024;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	let dv = new DataView(wasm.memory.buffer);
	let bytes = new Uint8Array(wasm.memory.buffer);

	// The atlas: one formula, three channels, row-major, top-down.
	for (let y = 0; y < RASTER_ATLAS_H; y++) {
		for (let x = 0; x < RASTER_ATLAS_W; x++) {
			// red/green carry v, blue is 255: median(v, v, 255) == v, so the
			// expected coverage stays derivable while median and mean are
			// different pictures (a swap is caught, see the C fixture's note).
			const v = syntheticAtlasValue(x, y);
			const p = base + (y * RASTER_ATLAS_W + x) * 3;
			bytes[p] = v;
			bytes[p + 1] = v;
			bytes[p + 2] = 255;
		}
	}
	const atlasPtr = base;
	const glyphPtr = base + atlasBytes;

	// The 16 B records, field by field (the offsets lk_text_metrics.h asserts).
	RASTER_GLYPHS.forEach((g, i) => {
		const p = glyphPtr + i * GLYPH_BYTES;
		dv.setUint16(p + 0, g[0], true); // codepoint
		dv.setInt16(p + 2, g[1], true); // adv_fu
		dv.setInt16(p + 4, g[2], true); // bear_x_fu
		dv.setInt16(p + 6, g[3], true); // bear_y_fu
		dv.setUint8(p + 8, g[4]); // atlas_x
		dv.setUint8(p + 9, g[5]); // atlas_y
		dv.setUint8(p + 10, g[6]); // w_px
		dv.setUint8(p + 11, g[7]); // h_px
		dv.setUint16(p + 12, g[8], true); // atlas_index
		dv.setUint8(p + 14, g[9]); // flags
		dv.setUint8(p + 15, 0); // reserved
	});

	assert.equal(
		wasm.lk_wasm_text_bind(glyphPtr, RASTER_GLYPHS.length, 0, 0, RASTER_FACE.upm, RASTER_FACE.ascender, RASTER_FACE.descender, RASTER_FACE.pxrange, RASTER_FACE.bake, RASTER_FACE.linegap),
		0,
		'the synthetic table binds'
	);
	// An atlas smaller than one baked em is refused, and a refusal binds nothing.
	assert.equal(wasm.lk_wasm_atlas_bind(atlasPtr, 8, 8), -1, 'an extent below bake_px is refused');
	assert.equal(wasm.lk_wasm_atlas_bind(atlasPtr, RASTER_ATLAS_W, RASTER_ATLAS_H), 0, 'the 32x32 plane binds');

	// The native gate starts from a ZEROED working plane (its fixtures clear
	// it); the module starts with lk_init's backdrop wash. Same start.
	const workPtr = wasm.lk_wasm_work();
	const workLen = wasm.lk_wasm_work_len();
	assert.equal(workLen, 240 * 240 * 3, 'the working plane is 240x240 RGB888');
	bytes.fill(0, workPtr, workPtr + workLen);

	const strPtr = glyphPtr + glyphBytes;
	const text = Buffer.from(RASTER_TEXT, 'utf8');
	bytes.set(text, strPtr);
	const drawn = wasm.lk_wasm_text_draw(strPtr, text.length, 30, 120, 32, 0, 0);
	// "LEAF S" is 6 characters: the SPACE is a run with flags bit0 clear, so
	// the sampler draws nothing for it and it is not counted as drawn.
	assert.equal(drawn, RASTER_TEXT.length - 1, 'five inked glyphs draw (the space has no ink)');

	// FNV-1a 64 over the plane — the same function the C side uses.
	const plane = new Uint8Array(wasm.memory.buffer, workPtr, workLen);
	let h = 14695981039346656037n;
	const prime = 1099511628211n;
	const mask = (1n << 64n) - 1n;
	for (let i = 0; i < workLen; i++) {
		h = ((h ^ BigInt(plane[i])) * prime) & mask;
	}
	const wasmFrame = '0x' + h.toString(16).padStart(16, '0');
	assert.equal(wasmFrame, RASTER_FRAME, `wasm and native disagree on the pixels (${wasmFrame} != ${RASTER_FRAME})`);
	// And the drawn pixels are not a blank frame (a hash of zeros would match
	// trivially if both sides refused to draw).
	assert.notEqual(wasmFrame, fnvZeroHash(workLen), 'the golden draw actually inked pixels');
});

// FNV-1a of a zero plane, computed here so "no ink" cannot pass as a match.
function fnvZeroHash(n) {
	let h = 14695981039346656037n;
	const prime = 1099511628211n;
	const mask = (1n << 64n) - 1n;
	for (let i = 0; i < n; i++) h = (h * prime) & mask;
	return '0x' + h.toString(16).padStart(16, '0');
}

// ── The drop shadow (v0.10.0): native == wasm pixels ──────────────────────
// text-shadow-offset/spread/ramp prove the shadow's SHAPE on the host. This is
// the cross-backend gate: the same synthetic face, the same atlas formula and
// the same shadowed draw must produce a byte-identical working plane in the
// module, and the shadow-OFF path must still be the pre-shadow golden. It is
// the one gate that would catch a float (or a second sincos table) sneaking
// into the shadow's offset or ramp.
// tests/scenes_expect.c, row `text_raster_shadow_frame` (SCE_CORRECT).
const RASTER_SHADOW_FRAME = expectFrame('text_raster_shadow_frame');

// The shadow the C gate's text-shadow-determinism draws: a diagonal offset
// (8192 = 45 degrees), grow, blur, partial opacity and the accent token — one
// value in every field, so a field the module ignored would show up here.
const RASTER_SHADOW = { enable: 1, angle: 8192, distance: 4 * 256, blur: 256, grow: 128, opacity: 200, colour: 2 };

function fnvPlane(plane) {
	let h = 14695981039346656037n;
	const prime = 1099511628211n;
	const mask = (1n << 64n) - 1n;
	for (let i = 0; i < plane.length; i++) h = ((h ^ BigInt(plane[i])) * prime) & mask;
	return '0x' + h.toString(16).padStart(16, '0');
}

test('text-shadow-determinism: native and wasm rasterise one shadowed draw to identical pixels', { skip: TEXT_SKIP }, () => {
	const out = runRasterGate('text-shadow-determinism');
	const m = out.match(/TRSHADOW frame=(0x[0-9a-f]{16})/);
	assert.ok(m, 'the native shadow gate must print its frame hash');
	assert.equal(m[1], RASTER_SHADOW_FRAME, 'the pinned native shadow frame moved');
	assert.match(out, /text-shadow-determinism: PASS/, 'the native half must pass on its own');

	const wasm = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmArtifact)), {}).exports;
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

	// Scratch above the core's own state (lk_wasm_heap_base).
	const base = wasm.lk_wasm_heap_base();
	const atlasBytes = RASTER_ATLAS_W * RASTER_ATLAS_H * 3;
	const glyphBytes = RASTER_GLYPHS.length * GLYPH_BYTES;
	const need = base + atlasBytes + glyphBytes + 1024;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	const dv = new DataView(wasm.memory.buffer);
	const bytes = new Uint8Array(wasm.memory.buffer);
	for (let y = 0; y < RASTER_ATLAS_H; y++) {
		for (let x = 0; x < RASTER_ATLAS_W; x++) {
			const v = syntheticAtlasValue(x, y);
			const p = base + (y * RASTER_ATLAS_W + x) * 3;
			bytes[p] = v;
			bytes[p + 1] = v;
			bytes[p + 2] = 255;
		}
	}
	const atlasPtr = base;
	const glyphPtr = base + atlasBytes;
	RASTER_GLYPHS.forEach((g, i) => {
		const p = glyphPtr + i * GLYPH_BYTES;
		dv.setUint16(p + 0, g[0], true);
		dv.setInt16(p + 2, g[1], true);
		dv.setInt16(p + 4, g[2], true);
		dv.setInt16(p + 6, g[3], true);
		dv.setUint8(p + 8, g[4]);
		dv.setUint8(p + 9, g[5]);
		dv.setUint8(p + 10, g[6]);
		dv.setUint8(p + 11, g[7]);
		dv.setUint16(p + 12, g[8], true);
		dv.setUint8(p + 14, g[9]);
		dv.setUint8(p + 15, 0);
	});
	assert.equal(
		wasm.lk_wasm_text_bind(glyphPtr, RASTER_GLYPHS.length, 0, 0, RASTER_FACE.upm, RASTER_FACE.ascender, RASTER_FACE.descender, RASTER_FACE.pxrange, RASTER_FACE.bake, RASTER_FACE.linegap),
		0,
		'the synthetic table binds'
	);
	assert.equal(wasm.lk_wasm_atlas_bind(atlasPtr, RASTER_ATLAS_W, RASTER_ATLAS_H), 0, 'the 32x32 plane binds');

	const workPtr = wasm.lk_wasm_work();
	const workLen = wasm.lk_wasm_work_len();
	const strPtr = glyphPtr + glyphBytes;
	const text = Buffer.from(RASTER_TEXT, 'utf8');
	bytes.set(text, strPtr);

	// The record is SCALARS on the wire, and its readback is the module's own
	// value — the page never mirrors it.
	assert.equal(
		wasm.lk_wasm_text_shadow_set(RASTER_SHADOW.enable, RASTER_SHADOW.angle, RASTER_SHADOW.distance, RASTER_SHADOW.blur, RASTER_SHADOW.grow, RASTER_SHADOW.opacity, RASTER_SHADOW.colour),
		0,
		'the shadow record is set from scalars'
	);
	const FIELDS = ['enable', 'angle', 'distance', 'blur', 'grow', 'opacity', 'colour'];
	FIELDS.forEach((name, i) => {
		assert.equal(wasm.lk_wasm_text_shadow_get(i), RASTER_SHADOW[name], `readback field ${i} (${name}) is the value that was set`);
	});
	assert.equal(wasm.lk_wasm_text_shadow_get(7), -1, 'an unknown field is -1, never a plausible number');
	// RANGES ARE REFUSALS: a value the record cannot hold leaves it untouched.
	assert.equal(wasm.lk_wasm_text_shadow_set(1, 70000, 0, 0, 0, 255, 0), -1, 'angle 70000 refused');
	assert.equal(wasm.lk_wasm_text_shadow_set(1, 0, 40000, 0, 0, 255, 0), -1, 'distance 40000 refused');
	assert.equal(wasm.lk_wasm_text_shadow_set(1, 0, 0, 0, 0, 300, 0), -1, 'opacity 300 refused');
	assert.equal(wasm.lk_wasm_text_shadow_get(1), RASTER_SHADOW.angle, 'a refusal left the record intact');

	// Shadow OFF first: the module must reproduce the PRE-SHADOW golden through
	// the shadowed entry (the "off is byte-identical" claim, on the other side).
	bytes.fill(0, workPtr, workPtr + workLen);
	assert.equal(
		wasm.lk_wasm_text_shadow_set(0, 0, 0, 0, 0, 0, 0),
		0,
		'shadow off'
	);
	assert.equal(wasm.lk_wasm_text_draw_shadowed(strPtr, text.length, 30, 120, 32, 0, 0, 0, 0, 0, 0), RASTER_TEXT.length - 1, 'five inked glyphs draw');
	const offFrame = fnvPlane(new Uint8Array(wasm.memory.buffer, workPtr, workLen));
	assert.equal(offFrame, RASTER_FRAME, 'shadow off in wasm is the pre-shadow native golden');

	// And the shadowed draw matches the native one, byte for byte.
	assert.equal(
		wasm.lk_wasm_text_shadow_set(RASTER_SHADOW.enable, RASTER_SHADOW.angle, RASTER_SHADOW.distance, RASTER_SHADOW.blur, RASTER_SHADOW.grow, RASTER_SHADOW.opacity, RASTER_SHADOW.colour),
		0,
		'shadow armed'
	);
	bytes.fill(0, workPtr, workPtr + workLen);
	assert.equal(wasm.lk_wasm_text_draw_shadowed(strPtr, text.length, 30, 120, 32, 0, 0, 0, 0, 0, 0), RASTER_TEXT.length - 1, 'the shadowed draw still returns the GLYPH runs drawn');
	const wasmFrame = fnvPlane(new Uint8Array(wasm.memory.buffer, workPtr, workLen));
	assert.equal(wasmFrame, RASTER_SHADOW_FRAME, `wasm and native disagree on the shadowed pixels (${wasmFrame} != ${RASTER_SHADOW_FRAME})`);
	assert.notEqual(wasmFrame, offFrame, 'the shadow changes the plane (the gate has teeth)');

	// The radial labels' shadow is a state write on the DEVICE's own record, so
	// the next frame the ring draws carries it. Off is the default, which is
	// why the polar goldens are untouched (radial-shadow-off-golden pins them).
	assert.equal(wasm.lk_wasm_radial_shadow_get(0), 0, 'the radial shadow starts OFF');
	assert.equal(wasm.lk_wasm_radial_shadow(1, 8192, 512, 256, 128, 200, 2), 0, 'the radial shadow is armed');
	assert.equal(wasm.lk_wasm_radial_shadow_get(0), 1, 'and reads back armed');
	assert.equal(wasm.lk_wasm_radial_shadow_get(2), 512, 'its distance reads back');
	assert.equal(wasm.lk_wasm_radial_shadow(1, -1, 0, 0, 0, 255, 0), -1, 'a negative angle is refused');
	assert.equal(wasm.lk_wasm_radial_shadow(0, 0, 0, 0, 0, 0, 0), 0, 'and it can be turned off again');
	assert.equal(wasm.lk_wasm_radial_shadow_get(0), 0, 'off reads back off');
});

