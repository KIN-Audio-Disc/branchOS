import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { missingTool, root } from './harness.mjs';
import { buildDir, PACK_FIXTURE, PACK_RELEASES, rasterBin, runnerBin, wasmArtifact } from './leafos_env.mjs';

import { expectFrame } from './expect_table.mjs';
import { GLYPH_BYTES, RUN_BYTES } from './text_run_abi.mjs';

const isCI = /^(1|true|yes|on)$/i.test(process.env.CI ?? '');
const toolchainMissing = missingTool('cmake') || missingTool('clang');

function build() {
  // LEAFOS_KIN_ENGINES_DIR is honoured here EXPLICITLY: CMakeLists.txt only
  // reads the environment on a FRESH configure, and this directory has a
  // cache. The sampler (c_blit_a8) needs the checkout the module was built
  // from, so the native build and the wasm build must be pointed at the same
  // kin-engines tree — the pin, or the working tree a developer names.
  const configure = ['-S', root, '-B', buildDir, '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON'];
  if (process.env.LEAFOS_KIN_ENGINES_DIR) {
    configure.push(`-DLEAFOS_KIN_ENGINES_DIR=${process.env.LEAFOS_KIN_ENGINES_DIR}`);
  }
  execFileSync('cmake', configure, { stdio: 'inherit' });
  execFileSync('cmake', ['--build', buildDir, '-j'], { stdio: 'inherit' });
}

function runRunner() {
  return execFileSync(runnerBin, { encoding: 'utf8' });
}

if (toolchainMissing) {
  const reason = 'cmake + clang are required to build the leafos core (this repo root)';
  if (isCI) {
    test('leafos determinism (CI requires the C toolchain)', () => {
      assert.fail(`${reason} — under CI=true this gate must fail, never skip (LEAFOS §8 F16)`);
    });
  } else {
    test(`leafos determinism (skipped: ${reason})`, { skip: reason }, () => {});
  }
}

// ── Text layout: the glyph run (docs/GLYPH_RUN.md) ────────────────────────
// Layout is integer geometry and NOTHING else: a string plus a metrics table
// becomes an array of positioned glyph runs, and a backend rasterises them.
// No frame is involved (lk_draw still draws no text), so these gates read the
// run array out of the native runner and compare it, byte for byte, with the
// array the wasm module produces from the SAME fixture table.
//
// The fixture table is defined ONCE, in tests/test_core.c, and announced as
// TMETRIC / TGLYPH / TKERN lines. The wasm side writes exactly those numbers
// into linear memory — so the parity gate compares two layout engines feeding
// on one table, not two fixtures that could drift apart on their own.
// Re-pinned when the run grew the Q8 sub-pixel pen (14 B: frac_x/frac_y at
// offsets 12/13). The layout it pins is unchanged — same string, same face,
// same advances, same integer pens — but 2 bytes a run moved the byte stream,
// and the em 32 pens of this fixture ARE fractional (no: they are not — the
// fixture's advances are 500/640/620 fu at upm 1000, i.e. whole pixels at
// em 32, so every fraction here is 0 and the PIXELS are unmoved). That is the
// point of re-pinning with a reason: the run ABI changed, the geometry did not.
// tests/scenes_expect.c, row `text_run_golden` (SCE_CORRECT: this is the run
// ABI's byte drift, not a design pixel, so the switch never excuses it).
const TEXT_GOLDEN_HASH = expectFrame('text_run_golden');
// The glyph record is 16 B (lk_text_metrics.h, FONT_ARTEFACT §2.1): codepoint,
// adv, bear_x, bear_y, atlas_x, atlas_y, w_px, h_px, atlas_index, flags,
// reserved. A record the module and the page disagree about is the exact bug
// the 16 B layout exists to prevent, so the write offsets are written out here
// rather than computed.

// `KEY a=1 b=2` -> { key, a: '1', b: '2' }. Every TEXT line this gate reads is
// a flat token list, which keeps the C side free to add fields without
// teaching this parser a regex per line.
function textLine(line) {
	const parts = line.trim().split(/\s+/);
	const out = { key: parts[0] };
	for (const part of parts.slice(1)) {
		const eq = part.indexOf('=');
		if (eq > 0) out[part.slice(0, eq)] = part.slice(eq + 1);
	}
	return out;
}

function parseText(out) {
	const t = {
		metrics: { glyphs: [], kerns: [], upm: 0, ascender: 0, descender: 0, pxrange: 0 },
		headroom: null,
		golden: null,
		kern: null,
		rotate: null,
		gen: null,
		emdash: null,
		nokern: null,
		logs: [],
		integer: {},
		overflow: null,
		unbound: null
	};
	for (const line of out.split('\n')) {
		if (!line.startsWith('T')) continue;
		const f = textLine(line);
		const n = (k) => Number(f[k]);
		switch (f.key) {
			case 'TEXT':
				t.headroom = {
					headroom: n('headroom'),
					sizeof_core: n('sizeof_core'),
					run_cap: n('run_cap'),
					run_bytes: n('run_bytes'),
					arena: n('arena')
				};
				break;
			case 'TEXTOVERFLOW':
				t.overflow = { len: n('len'), runs: n('runs') };
				break;
			case 'TEXTUNBOUND':
				t.unbound = { runs: n('runs') };
				break;
			case 'TEXTEMDASH':
				t.emdash = { fu: n('fu'), em: n('em'), num: n('num'), px_q16: n('px_q16'), px: n('px'), overflows_int32: n('overflows_int32') };
				break;
			case 'TEXTNOKERN':
				t.nokern = { nkern: n('nkern'), adv: n('adv'), plain: n('plain') };
				break;
			case 'TMETRIC':
				t.metrics.upm = n('upm');
				t.metrics.ascender = n('ascender');
				t.metrics.descender = n('descender');
				t.metrics.pxrange = n('pxrange');
				t.metrics.bake = n('bake');
				t.metrics.linegap = n('linegap');
				t.metrics.stride = n('stride');
				break;
			case 'TGLYPH':
				t.metrics.glyphs.push({
					cp: n('cp'),
					adv: n('adv'),
					bx: n('bx'),
					by: n('by'),
					ax: n('ax'),
					ay: n('ay'),
					w: n('w'),
					h: n('h'),
					atlas: n('atlas'),
					fl: n('fl')
				});
				break;
			case 'TKERN':
				t.metrics.kerns.push({ l: n('l'), r: n('r'), adv: n('adv') });
				break;
			case 'TGOLDEN':
				t.golden = { str: f.str, em: n('em'), x: n('x'), y: n('y'), runs: n('runs'), hash: f.hash };
				break;
			case 'TKERNCHK':
				t.kern = { pair: f.pair, kerned: n('kerned'), plain: n('plain'), kern_fu: n('kern_fu'), nonpair: f.nonpair, nonpair_adv: n('nonpair_adv') };
				break;
			case 'TINTEGER':
				t.integer[f.case] = { runs: n('runs'), in_panel: n('in_panel'), monotone: n('monotone'), past_edge: n('past_edge') };
				break;
			case 'TROTATE':
				t.rotate = { runs: n('runs'), same_indices: n('same_indices'), moved: n('moved'), advances_ok: n('advances_ok') };
				break;
			case 'TGEN':
				t.gen = { bind: n('bind'), base: n('base'), layout1: n('layout1'), reads: n('reads'), layout2: n('layout2'), unbind: n('unbind') };
				break;
			case 'TLOG':
				t.logs.push({ step: n('step'), str: f.str, x: n('x'), y: n('y'), em: n('em'), ang: n('ang'), col: n('col'), runs: n('runs'), bytes: f.bytes ?? '' });
				break;
			default:
				break;
		}
	}
	return t;
}

let textBuilt = false;
let textCache = null;
function textReport() {
	if (!textBuilt) {
		build();
		textBuilt = true;
	}
	if (!textCache) textCache = parseText(runRunner());
	return textCache;
}

const TEXT_SKIP = toolchainMissing
	? 'cmake + clang are required to build the native leafos runner'
	: false;

test('text-run-golden: a fixed string hashes to the recorded FNV-1a', { skip: TEXT_SKIP }, () => {
	const t = textReport();
	assert.ok(t.golden, 'runner must print a TGOLDEN line');
	assert.equal(t.golden.str, '41562057617665', 'the golden string is "AV Wave" (UTF-8 hex)');
	assert.equal(t.golden.runs, 7, 'the golden string lays out 7 runs');
	assert.match(t.golden.hash, /^0x[0-9a-f]{16}$/, 'the golden hash is a 64-bit FNV-1a');
	// The run array is a fixed member of lk_core, so the arena arithmetic has to
	// keep closing: src/draw.c static-asserts it, and the runner reports what
	// is left over.
	assert.equal(t.headroom.run_bytes, t.headroom.run_cap * RUN_BYTES, 'the run array is run_cap x 14 B');
	// The fixture is the shape the font compiler emits (PP Neue Montreal Book):
	// font units at upm 1000. If a gate ever runs on a made-up grid, this is
	// where it says so.
	assert.equal(t.metrics.upm, 1000, 'fixture upm is the real face design grid');
	assert.equal(t.metrics.ascender, 958, 'fixture ascent is the real face ascent (font units)');
	assert.equal(t.metrics.descender, -242, 'fixture descent is the real face descent (font units)');
	// atlas_index is a position in the atlas descriptor's array, which is ordered
	// by ascending codepoint — so the fixture must be sorted the same way, or a
	// generated header would arrive needing a re-sort.
	const cps = t.metrics.glyphs.map((g) => g.cp);
	assert.deepEqual(cps, [...cps].sort((a, b) => a - b), 'the fixture glyphs are sorted by ascending codepoint');
	assert.deepEqual(
		t.metrics.glyphs.map((g) => g.atlas),
		cps.map((_, i) => i),
		'atlas_index follows the ascending-codepoint order'
	);
	assert.ok(
		t.headroom.headroom > 0,
		`lk_core + work + fb must still fit LK_CORE_ARENA_BYTES, headroom ${t.headroom.headroom}`
	);
	assert.equal(
		t.golden.hash,
		TEXT_GOLDEN_HASH,
		`the glyph-run golden moved (${t.golden.hash} != ${TEXT_GOLDEN_HASH}) — a position, an advance, the rounding rule or the run ABI changed; re-pin only after saying why`
	);
});

test('text-run-kerning: A+V advances by adv(A)+kern, a non-pair by the plain sum', { skip: TEXT_SKIP }, () => {
	const t = textReport();
	const kern = t.metrics.kerns.find((k) => k.l === 0x41 && k.r === 0x56);
	assert.ok(kern, 'the fixture must carry the A+V kern pair');
	assert.notEqual(kern.adv, 0, 'the A+V kern is a real adjustment');
	// em 200 of upm 1000 (the compiler's grid): the expected pixel advances,
	// derived here, not read
	// back from the runner.
	const advA = t.metrics.glyphs.find((g) => g.cp === 0x41).adv;
	const expectKerned = Math.trunc(((advA + kern.adv) * 200) / t.metrics.upm);
	const expectPlain = Math.trunc((advA * 200) / t.metrics.upm);
	assert.equal(t.kern.kerned, expectKerned, `V's pen after A is adv(A)+kern (${expectKerned} px)`);
	assert.equal(t.kern.nonpair_adv, expectPlain, `a non-pair advances by the plain sum (${expectPlain} px)`);
	assert.ok(t.kern.kerned < t.kern.nonpair_adv, 'the kern pulls the pair in, it does not push it out');
});

test('text-run-integer: positions are whole pixels inside the panel, and never wrap', { skip: TEXT_SKIP }, () => {
	const t = textReport();
	assert.equal(t.integer.golden.in_panel, 1, 'every golden run is inside 0..240 with flags 0 and em_q8 set');
	assert.equal(t.integer.golden.runs, 7, 'the golden case kept all 7 runs');
	// Off-panel placement: the backend clips, layout must not — and must not
	// wrap a position into a small positive number.
	const off = t.integer.offpanel;
	assert.equal(off.runs, 7, 'an off-panel placement still emits every run (no silent drop)');
	assert.equal(off.monotone, 1, 'off-panel x values are ordered and never negative');
	assert.equal(off.past_edge, 1, 'layout keeps the run past x=240 for the backend to clip');
	// The run cap is ALL OR NOTHING: past it, layout writes nothing at all
	// rather than a truncated line that would render as a plausible bug.
	assert.equal(t.overflow.runs, 0, 'a string past the run cap writes no runs');

	// §3's conversion, the overflow regression. The compiler's wide glyph (the
	// em dash, adv 1081 fu) at em 32 makes fu * (em_px << 16) = 2,267,021,312,
	// which does NOT fit int32 — an int32 implementation wraps and emits a
	// garbage pen. The 64-bit form truncates to 2,267,021 (34.592 px), so the
	// glyph after it sits exactly 34 whole pixels along. NOTE: the brief that
	// requested this case quoted px_q16 = 2267009; the prescribed formula gives
	// 2,267,021 (2267009 is 12 Q16-units lower, i.e. 0.00018 px), so this gate
	// pins the value the formula actually produces.
	assert.equal(t.emdash.num, 2267021312, 'the em-dash numerator is 2,267,021,312');
	assert.equal(t.emdash.overflows_int32, 1, 'that numerator exceeds INT32_MAX (2,147,483,647)');
	assert.equal(t.emdash.px_q16, 2267021, 'the 64-bit conversion truncates to px_q16 2,267,021');
	assert.equal(t.emdash.px, 34, 'px_q16 2,267,021 is 34 whole pixels');

	// A face with NO kern table (the real face keeps its pairs in GPOS) is a
	// pass-through: the advance is the plain sum, and a NULL array is never read.
	assert.equal(t.nokern.nkern, 0, 'the no-kern fixture really has no kernel pairs');
	assert.equal(t.nokern.adv, t.nokern.plain, 'with no kern table an advance is the plain sum');
});

test('text-run-rotate: rotation moves placement but not glyphs or advances', { skip: TEXT_SKIP }, () => {
	const t = textReport();
	assert.ok(t.rotate, 'runner must print a TROTATE line');
	assert.equal(t.rotate.runs, 7, 'a quarter turn keeps every run');
	assert.equal(t.rotate.same_indices, 1, 'rotation never changes a glyph index, em or colour');
	assert.equal(t.rotate.moved, 1, 'rotation DOES move the placement');
	assert.equal(t.rotate.advances_ok, 1, 'each advance survives the turn (within the table quantum)');
});

test('text-run-generation: relayout bumps the counter, reads do not', { skip: TEXT_SKIP }, () => {
	const t = textReport();
	assert.ok(t.gen, 'runner must print a TGEN line');
	assert.ok(t.gen.base > t.gen.bind, 'every layout between the bind and here bumped (one each)');
	assert.equal(t.gen.layout1, t.gen.base + 1, 'one relayout bumps exactly once');
	assert.equal(t.gen.reads, t.gen.layout1, 'eight reads of runs/count/gen left the counter alone');
	assert.equal(t.gen.layout2, t.gen.layout1 + 1, 'relaying the SAME string still bumps');
	assert.equal(t.gen.unbind, t.gen.layout2 + 1, 'an unbind bumps too: runs from the old table are stale');
	assert.equal(t.unbound.runs, 0, 'an unbound core lays out 0 runs (never a guess)');
});

test('text-run-parity: native and wasm produce byte-identical run arrays for one log', { skip: TEXT_SKIP }, () => {
	const t = textReport();
	assert.ok(t.logs.length >= 6, 'runner must replay its input log');
	assert.ok(t.metrics.glyphs.length > 0, 'the fixture metrics table was announced');

	const wasm = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(wasmArtifact)), {}).exports;
	assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

	// Write the SAME table into linear memory: two flat record arrays the
	// bridge assembles into a font record, so no struct layout crosses the
	// boundary — only the 12 B glyph and 6 B kern strides, which src/text.c
	// static-asserts on both sides.
	const base = wasm.lk_wasm_heap_base();
	assert.equal(t.metrics.stride, GLYPH_BYTES, 'the runner transmits a 16 B glyph record');
	const glyphBytes = t.metrics.glyphs.length * GLYPH_BYTES;
	const kernBytes = t.metrics.kerns.length * 6;
	const need = base + glyphBytes + kernBytes + 1024;
	if (need > wasm.memory.buffer.byteLength) {
		wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
	}
	const dv = new DataView(wasm.memory.buffer);
	t.metrics.glyphs.forEach((g, i) => {
		const p = base + i * GLYPH_BYTES;
		dv.setUint16(p + 0, g.cp, true); // codepoint
		dv.setInt16(p + 2, g.adv, true); // adv_fu
		dv.setInt16(p + 4, g.bx, true); // bear_x_fu
		dv.setInt16(p + 6, g.by, true); // bear_y_fu
		dv.setUint8(p + 8, g.ax); // atlas_x
		dv.setUint8(p + 9, g.ay); // atlas_y
		dv.setUint8(p + 10, g.w); // w_px
		dv.setUint8(p + 11, g.h); // h_px
		dv.setUint16(p + 12, g.atlas, true); // atlas_index
		dv.setUint8(p + 14, g.fl); // flags
		dv.setUint8(p + 15, 0); // reserved
	});
	const glyphPtr = base;
	const kernPtr = base + glyphBytes;
	t.metrics.kerns.forEach((k, i) => {
		const p = kernPtr + i * 6;
		dv.setUint16(p, k.l, true);
		dv.setUint16(p + 2, k.r, true);
		dv.setInt16(p + 4, k.adv, true);
	});
	const strPtr = kernPtr + kernBytes;

	// A rejection binds nothing and never divides by a zero upm.
	assert.equal(wasm.lk_wasm_text_bind(glyphPtr, t.metrics.glyphs.length, kernPtr, t.metrics.kerns.length, 0, t.metrics.ascender, t.metrics.descender, t.metrics.pxrange, t.metrics.bake, t.metrics.linegap), -1, 'upm 0 refused');
	assert.equal(wasm.lk_wasm_text_bind(glyphPtr, t.metrics.glyphs.length, kernPtr, t.metrics.kerns.length, t.metrics.upm, t.metrics.ascender, t.metrics.descender, t.metrics.pxrange, 0, t.metrics.linegap), -1, 'bake_px 0 refused (the sampler divides by it)');
	assert.equal(wasm.lk_wasm_text_bind(glyphPtr, t.metrics.glyphs.length, kernPtr, t.metrics.kerns.length, t.metrics.upm, t.metrics.ascender, t.metrics.descender, t.metrics.pxrange, t.metrics.bake, t.metrics.linegap), 0, 'the fixture table binds');

	const gen0 = wasm.lk_wasm_text_gen();
	for (const step of t.logs) {
		const bytes = Buffer.from(step.str, 'hex');
		new Uint8Array(wasm.memory.buffer).set(bytes, strPtr);
		const n = wasm.lk_wasm_text_layout(strPtr, bytes.length, step.x, step.y, step.em, step.ang, step.col);
		assert.equal(n, step.runs, `step ${step.step}: wasm and native agree on the run count`);
		assert.equal(wasm.lk_wasm_runs_count(), step.runs, `step ${step.step}: the count getter agrees`);
		const ptr = wasm.lk_wasm_runs_ptr();
		assert.ok(ptr > 0, `step ${step.step}: the run array has an address in linear memory`);
		const got = Buffer.from(new Uint8Array(wasm.memory.buffer, ptr, step.runs * RUN_BYTES)).toString('hex');
		assert.equal(got, step.bytes, `step ${step.step}: run bytes are byte-identical native vs wasm`);
	}
	assert.equal(wasm.lk_wasm_text_gen(), gen0 + t.logs.length, 'each wasm layout bumped the generation once');
	assert.equal(wasm.lk_wasm_runs_count(), t.logs[t.logs.length - 1].runs, 'the count is the last step\'s');

	// The region past `__heap_base` is host memory, and the run array is
	// inside the module's own state: writing a table above the base must not
	// have moved a run byte.
	assert.ok(wasm.lk_wasm_runs_ptr() < base, 'runs live inside core state, below the host heap');

	// The STYLED entry (GLYPH_RUN §2.6): four scalars, never a struct across the
	// ABI. A zero style must be the plain entry byte for byte, and tracking must
	// change the run array — otherwise the export is dead weight the dead-strip
	// gate would happily pass.
	{
		const bytes = Buffer.from(t.logs[0].str, 'hex');
		new Uint8Array(wasm.memory.buffer).set(bytes, strPtr);
		// The reference: log step 0 through the PLAIN entry (the loop above left
		// the last step's runs in the array).
		wasm.lk_wasm_text_layout(strPtr, bytes.length, t.logs[0].x, t.logs[0].y, t.logs[0].em, t.logs[0].ang, t.logs[0].col);
		const plainRuns = Buffer.from(
			new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_runs_ptr(), t.logs[0].runs * RUN_BYTES)
		).toString('hex');
		assert.equal(
			wasm.lk_wasm_text_layout_styled(strPtr, bytes.length, t.logs[0].x, t.logs[0].y, t.logs[0].em, t.logs[0].ang, t.logs[0].col, 0, 0, 0, 0),
			t.logs[0].runs,
			'a zero style lays out the same number of runs'
		);
		const zeroStyled = Buffer.from(
			new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_runs_ptr(), t.logs[0].runs * RUN_BYTES)
		).toString('hex');
		assert.equal(zeroStyled, plainRuns, 'a zero style is the plain entry, byte for byte');
		assert.equal(
			wasm.lk_wasm_text_layout_styled(strPtr, bytes.length, t.logs[0].x, t.logs[0].y, t.logs[0].em, t.logs[0].ang, t.logs[0].col, 64, 0, 0, 0),
			t.logs[0].runs,
			'tracking keeps the run count'
		);
		const tracked = Buffer.from(
			new Uint8Array(wasm.memory.buffer, wasm.lk_wasm_runs_ptr(), t.logs[0].runs * RUN_BYTES)
		).toString('hex');
		assert.notEqual(tracked, plainRuns, 'tracking moves the runs (it is not a no-op)');
		// Refusals, not truncations: a style value the C struct cannot hold.
		assert.equal(wasm.lk_wasm_text_layout_styled(strPtr, bytes.length, 12, 180, 32, 0, 3, 70000, 0, 0, 0), 0, 'tracking_q8 70000 refused');
		assert.equal(wasm.lk_wasm_text_layout_styled(strPtr, bytes.length, 12, 180, 32, 0, 3, 0, 0, 3, 0), 0, 'align 3 refused');
	}
});

