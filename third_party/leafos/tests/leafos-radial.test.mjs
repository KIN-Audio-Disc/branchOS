import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { missingTool, root } from './harness.mjs';
import { buildDir, PACK_FIXTURE, PACK_RELEASES, rasterBin, runnerBin, wasmArtifact } from './leafos_env.mjs';

// ── Absolute ring selection (v0.9.0), on the PUBLISHED module ─────────────
// The /kin ring is an ABSOLUTE slider: the sectors are fixed in panel space,
// so the host maps the finger's angle to a sector index and calls
// `lk_wasm_radial_select(index)`. This drives that export on the bytes a
// consumer pins — the exact symbol `panelHost.radialSelect` requires — and
// asserts the two things that would otherwise only show up as a page bug: the
// index that goes in is the index the core selects every time, and the wheel's
// step path cannot leave a residue that shifts a later absolute tap (the
// selection is SET from the distance to the index, never accumulated beside
// it).
// The shipped HOME ring is SIX sectors since the kestrel cut (back, browse,
// play, playlist, history, settings — lk_nav_sector_angles, 60 degrees each).
// It was TWO (PLAY/LIBRARY, v0.12.0); the grid replaced the crate ring and the
// table replaced the count macro. An out-of-range select is the documented
// refusal, which is why the scramble below covers every legal index instead.
const RING_ITEMS = 6;

test('wasm radial: an absolute index selects that sector; steps leave no residue', () => {
	const mod = new WebAssembly.Module(readFileSync(wasmArtifact));
	const wasm = new WebAssembly.Instance(mod, {}).exports;
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

	// The ring is armed on HOME at init, parked on the play sector, so
	// lk_wasm_selection IS the HOME sector (tick.c: lk_selection).
	assert.equal(wasm.lk_wasm_screen(), 0, 'the boot screen is HOME');
	assert.equal(wasm.lk_wasm_radial_select(2), 2, 'select(play) at init is idempotent');
	assert.equal(wasm.lk_wasm_radial_count(), 6, 'the ring reports six sectors');

	// Every index of the shipped ring, in a scrambled order: the answer must be
	// the index that was asked for.
	for (const i of [5, 0, 3, 1, 4, 2, 0, 5]) {
		assert.equal(wasm.lk_wasm_radial_select(i), i, `select(${i}) returns ${i}`);
		assert.equal(wasm.lk_wasm_selection(), i, `the core reports selection ${i}`);
	}

	// STEPS ARE NOT SELECTION (kestrel era): rotation is the context parameter
	// (volume on HOME), so a step push leaves the sector put — and the NEXT
	// absolute tap still lands exactly where the finger pointed.
	wasm.lk_wasm_radial_select(4);
	wasm.lk_wasm_radial_steps(-5);
	const afterSteps = wasm.lk_wasm_selection();
	assert.equal(afterSteps, 4, 'steps keep the parked sector');
	for (let i = 0; i < RING_ITEMS; i++) {
		assert.equal(wasm.lk_wasm_radial_select(i), i, 'an absolute select is not a step delta');
		assert.equal(wasm.lk_wasm_selection(), i, 'the selection is exactly the index');
	}

	// An out-of-range index is a REFUSAL: nothing moves, and the current
	// selection comes back (a host off-by-one must not look like a gesture).
	assert.equal(wasm.lk_wasm_radial_select(1), 1, 'park on 1');
	assert.equal(wasm.lk_wasm_radial_select(RING_ITEMS), 1, 'select(n) refuses');
	assert.equal(wasm.lk_wasm_radial_select(-1), 1, 'select(-1) refuses');
	assert.equal(wasm.lk_wasm_selection(), 1, 'a refusal moves nothing');
});

