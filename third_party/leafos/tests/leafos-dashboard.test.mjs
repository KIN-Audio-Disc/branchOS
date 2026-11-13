// leafos-dashboard.test.mjs — the v0.7.0 state readbacks the dashboard depends on.
//
// The dashboard is a CONSUMER of the pinned core, not a second implementation:
// every control with a setter must have a readback, or the page has to mirror
// the value in TypeScript and drift from the device. These tests drive the
// committed `dist/leafos-core.wasm` directly (the exact bytes the website
// pins) and assert the read side of each new verb.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import test from 'node:test';

const root = fileURLToPath(new URL('..', import.meta.url));
const wasmPath = join(root, 'dist', 'leafos-core.wasm');
const EV_ROTATE = 1;
const EV_TICK_HOLD = 5;

function load() {
	const mod = new WebAssembly.Module(readFileSync(wasmPath));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
	return wasm;
}

test('dashboard readbacks: tokens and dither', () => {
	const wasm = load();
	assert.equal(wasm.lk_wasm_token_dither_get(), 1, 'dither defaults ON');
	wasm.lk_wasm_token_fg(1, 2, 3, 4);
	wasm.lk_wasm_token_bg(5, 6, 7, 8);
	wasm.lk_wasm_token_ac(9, 10, 11, 12);
	wasm.lk_wasm_token_dither(0);
	assert.equal(wasm.lk_wasm_token_get(0) >>> 0, 0x01020304);
	assert.equal(wasm.lk_wasm_token_get(1) >>> 0, 0x05060708);
	assert.equal(wasm.lk_wasm_token_get(2) >>> 0, 0x090a0b0c);
	assert.equal(wasm.lk_wasm_token_get(99) >>> 0, 0, 'unknown slot answers 0');
	assert.equal(wasm.lk_wasm_token_dither_get(), 0);
});

test('dashboard readbacks: menu, motion, overflow and transition', () => {
	const wasm = load();
	assert.equal(wasm.lk_wasm_menu_polar_get(), 1, 'the pie is the landing screen');
	wasm.lk_wasm_menu_polar(0);
	assert.equal(wasm.lk_wasm_menu_polar_get(), 0);
	wasm.lk_wasm_menu_polar(1);

	wasm.lk_wasm_event(EV_ROTATE, 12, 0, 0);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_motion_pos(), 12, 'the odometer is the core\'s own');

	assert.equal(wasm.lk_wasm_transition(0), 0, 'no transition at rest');
	assert.equal(wasm.lk_wasm_screen_req(1), 0);
	assert.equal(wasm.lk_wasm_transition(0), 1, 'RISE is active');
	assert.equal(wasm.lk_wasm_transition(1), 2, 'screen 1 uses LK_TR_RISE');
	assert.equal(wasm.lk_wasm_transition(2), 0, 'from HOME');
	assert.equal(wasm.lk_wasm_transition(3), 1, 'to LIBRARY');
	for (let i = 0; i < 40; i++) wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_transition(0), 0, 'the sweep settles');

	for (let i = 0; i < 20; i++) wasm.lk_wasm_event(EV_TICK_HOLD, 1, 0, 0);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_overflow(), 1, 'over-drain is sticky');
	wasm.lk_wasm_overflow_clear();
	assert.equal(wasm.lk_wasm_overflow(), 0);
});

test('dashboard readbacks: layers, CD and wheel', () => {
	const wasm = load();
	for (let slot = 0; slot < 4; slot++) assert.equal(wasm.lk_wasm_layer_visible_get(slot), 1);
	assert.equal(wasm.lk_wasm_layer_visible_get(4), -1, 'unknown slot is -1');
	wasm.lk_wasm_layer_visible(2, 0);
	assert.equal(wasm.lk_wasm_layer_visible_get(2), 0);
	wasm.lk_wasm_layer_visible(2, 1);
	assert.equal(wasm.lk_wasm_layer_visible_get(2), 1);

	wasm.lk_wasm_cd_config(1, 12345, 8192, 200, 0x17, 42);
	assert.deepEqual(
		[0, 2, 3, 4, 5, 6].map((f) => wasm.lk_wasm_cd_get(f)),
		[1, 12345, 8192, 200, 0x17, 42],
		'cd readback is the state the setters armed'
	);
	const phase0 = wasm.lk_wasm_cd_get(1);
	wasm.lk_wasm_tick();
	assert.equal(wasm.lk_wasm_cd_get(1), (phase0 + 12345) & 0xffff, 'phase advances while enabled');
	assert.equal(wasm.lk_wasm_cd_get(99), -1, 'unknown CD field is -1');

	wasm.lk_wasm_wheel_cfg(4080, 24, 43);
	assert.equal(wasm.lk_wasm_wheel_period(), 4080);
	assert.equal(wasm.lk_wasm_wheel_detents_cfg(), 24);
	assert.equal(wasm.lk_wasm_wheel_reversal(), 43);
});
