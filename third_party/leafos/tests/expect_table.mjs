// expect_table.mjs - the design-goldens switch and the ONE table of committed
// frames (tests/scenes_expect.c). Split out of leafos.test.mjs so the text,
// raster and history gates read the same rows instead of keeping a copy each.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { root } from './harness.mjs';

// ── THE DESIGN-GOLDENS SWITCH (LEAFOS_DESIGN_GOLDENS) ─────────────────────
// A DESIGN golden pins PIXELS of the shipped composition: the four text-bound
// frames below and the committed history fixture image. Those are the pins
// that churn while the UI is being redesigned, so they — and only they — may be
// excused, and RE-BASELINING one is a deliberate act in the commit that
// changes the design. OPT-IN: unset, empty or anything outside 1,true,yes,on
// leaves every pin exactly as enforced as before. The tokens are the same ones
// tests/test_frame_golden.c reads (its C half) and docs/SCREEN.md states the
// convention once, for both halves and for scripts/gate.sh.
//
// USE THE RUNNER'S OWN SKIP PRIMITIVE. node --test's is the `skip` option (or
// t.skip()): it prints `﹣ <name>` and COUNT ITSELF in its summary
// (`ℹ skipped N`), which is the number scripts/gate.sh reads. A skip that is
// just a console.log inside a passing test is not counted by anything — that is
// exactly why the previous attempt was invisible.
//
// Which pins: only the committed HISTORY image's sha256 carries this switch
// now. The scene, bound-face and scrub frame pins were C-page pictures and
// were retired with them. Everything else in this file — wasm parity, byte
// drift (TEXT_GOLDEN_HASH, RASTER_FRAME, RASTER_SHADOW_FRAME), the
// pin/op-surface records, pack and library-purity rows — is enforced in every
// mode. The textAnalyseDiff pixel properties were retired with the C layout.
export const DESIGN_ENV = 'LEAFOS_DESIGN_GOLDENS';
export const DESIGN_ON = ['1', 'true', 'yes', 'on'];
export const designGoldensOn = DESIGN_ON.includes(String(process.env[DESIGN_ENV] ?? '').trim().toLowerCase());
export const DESIGN_SKIP = designGoldensOn
	? `${DESIGN_ENV} is on: a design golden, re-baselined in the commit that changes the design`
	: false;

// ── THE ONE TABLE OF COMMITTED FRAMES (tests/scenes_expect.c) ─────────────
// This file used to keep its OWN copy of every 16-hex number it compares: the
// fourteen scene hashes, the text/raster byte-drift pins and the four Book-face
// frames. A second copy is a second definition that can drift from the C half,
// so the numbers now live in ONE row each — in tests/scenes_expect.c, next to
// the op stream that draws them and one line saying why — and this gate READS
// them. A row that cannot be found is a failure, never a skipped comparison.
//
// The parse is line-anchored ON PURPOSE: each row is one readable line, so the
// table stays diffable and this regex has nothing to be clever about.
const EXPECT_SRC = readFileSync(join(root, 'tests', 'scenes_expect.c'), 'utf8');

export function parseExpectTable() {
	const rows = new Map();
	const scene =
		/^\s*SCE_(SCENE|POLAR)\(\s*(\w+),\s*(SCE_\w+),\s*(0x[0-9a-f]{16})ull,\s*(\d+),\s*(\d+),/gm;
	for (const m of EXPECT_SRC.matchAll(scene)) {
		rows.set(m[2], {
			name: m[2],
			group: m[1] === 'POLAR' ? 'polar' : 'core',
			kind: m[3],
			frame: m[4],
			gfx_ops: Number(m[5]),
			touched_pixels: Number(m[6])
		});
	}
	const pin = /^\s*SCE_PIN\(\s*(\w+),\s*"[^"]+",\s*(SCE_\w+),\s*(0x[0-9a-f]{16})ull,/gm;
	for (const m of EXPECT_SRC.matchAll(pin)) {
		if (rows.has(m[1])) throw new Error(`scenes_expect.c names '${m[1]}' twice`);
		rows.set(m[1], { name: m[1], group: 'pin', kind: m[2], frame: m[3], gfx_ops: -1, touched_pixels: -1 });
	}
	return rows;
}

export const EXPECT = parseExpectTable();

// A row by name. tests/scenes_expect.h is the contract for the fields; the
// `kind` is what decides whether a design switch may excuse it (`SCE_DESIGN`)
// or never may (`SCE_CORRECT`) — the C half asks the same question of the same
// field (sce_row_skippable), so neither side can excuse the other's pin.
export function expectRow(name) {
	const row = EXPECT.get(name);
	assert.ok(row, `tests/scenes_expect.c must carry the row '${name}'`);
	return row;
}
export const expectFrame = (name) => expectRow(name).frame;

// The design switch now only excuses the committed HISTORY image below;
// every frame pin it used to excuse was a retired C-page picture.

const isCI = /^(1|true|yes|on)$/i.test(process.env.CI ?? '');
