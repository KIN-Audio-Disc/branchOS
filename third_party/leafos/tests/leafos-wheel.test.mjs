import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { missingTool, root } from './harness.mjs';
import { buildDir, PACK_FIXTURE, PACK_RELEASES, rasterBin, runnerBin, wasmArtifact } from './leafos_env.mjs';

// ── Wheel (the /kin ring), on the PUBLISHED module ────────────────────────
// The Touch Ring is a 4-fang capacitive ring configured as a 4-element
// self-capacitive slider: the IQS7222A reports an ABSOLUTE position
// (0..Slider Resolution), and the core now owns the unwrap, detent
// quantisation, hysteresis and velocity that the page used to compute in
// TypeScript (nautilus/nt_wheel, linked into the module).
//
// This gate drives the four wheel exports on `dist/leafos-core.wasm` — the
// exact bytes a consumer pins — and asserts the two things that would be
// invisible from the outside if they broke: an UNCONFIGURED wheel is inert
// (period 0 is never divided by), and one full turn of absolute position at
// the datasheet's maximum resolution (255 * 16 = 4080, which is NOT a divisor
// of nt_wheel's 98304-unit turn) comes out as exactly 96 grid steps and 96
// detent clicks, through BOTH entry points.
test('wasm wheel: one absolute turn is 96 grid steps and 96 detent edges', () => {
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	// LK_EV_WHEEL_POS: the absolute-slider event (leafos_core_events.h). The
	// literal pins the wire value the page encodes.
	const EV_WHEEL_POS = 6;
	const PERIOD = 4080;
	const sweep = Array.from({ length: 17 }, (_, i) => i * 255); // 0 .. 4080

	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

	// 1. Unconfigured (the sensor resolution was never supplied) is INERT.
	assert.equal(wasm.lk_wasm_wheel_pos(2000, 1), 0, 'unconfigured wheel emits nothing');
	assert.equal(wasm.lk_wasm_wheel_detents(), 0, 'unconfigured wheel clicks nothing');
	assert.equal(wasm.lk_wasm_wheel_vel(), 0, 'unconfigured wheel has no velocity');

	// 2. Direct path: one sample per call, summing the returned grid steps.
	wasm.lk_wasm_wheel_cfg(PERIOD, 96, 0);
	let direct = 0;
	for (const pos of sweep) direct += wasm.lk_wasm_wheel_pos(pos, 1);
	assert.equal(direct, 96, 'one absolute turn is +96 grid steps (direct path)');
	assert.ok(wasm.lk_wasm_wheel_vel() > 0, 'a moving sweep has positive velocity');
	assert.equal(wasm.lk_wasm_wheel_detents(), 96, 'one absolute turn is 96 detent edges (direct)');
	assert.equal(wasm.lk_wasm_wheel_detents(), 0, 'detent read is read-and-clear');

	// 3. Event path: the same sweep as LK_EV_WHEEL_POS through the queue.
	wasm.lk_wasm_wheel_cfg(PERIOD, 96, 0);
	for (const pos of sweep) {
		wasm.lk_wasm_event(EV_WHEEL_POS, pos, 1, 0);
		wasm.lk_wasm_tick();
	}
	assert.equal(wasm.lk_wasm_wheel_detents(), 96, 'the int16 event path reaches the same 96 clicks');

	// 4. Release: velocity drops to 0 and nothing more is emitted.
	wasm.lk_wasm_event(EV_WHEEL_POS, sweep[sweep.length - 1], 0, 0);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_wheel_vel(), 0, 'release zeroes velocity');
	assert.equal(wasm.lk_wasm_wheel_detents(), 0, 'release emits no click');
});

