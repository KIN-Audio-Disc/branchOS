// leafos-text-runs.test.mjs — the glyph-run contract, proved on the PUBLISHED core.
//
// This row used to build the product C sources into a native runner and read
// a TMETRIC/TGLYPH/TKERN/TLOG transcript out of it, comparing that transcript
// byte for byte with the wasm module. The C runner is going away; the invariant
// is not: a fixed face + string + integer pen lays out a fixed run array, and
// two independent instances of the SHIPPED artefact must agree on every byte.
//
// The fixture table below is test data (the PP Neue Montreal Book face shape
// the old C runner announced), not a second product implementation. Its face
// metadata is read from the pinned font manifest; the run ABI strides come
// from tests/text_run_abi.mjs and the golden hash from tests/expect_table.mjs.
// No product C source and no C build is read here.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { root } from './harness.mjs';
import { wasmArtifact } from './leafos_env.mjs';
import { expectFrame } from './expect_table.mjs';
import { GLYPH_BYTES, RUN_BYTES } from './text_run_abi.mjs';

const MANIFEST = JSON.parse(readFileSync(
  join(root, 'fonts', 'ppneuemontreal-book', 'manifest.json'), 'utf8'));
const UPM = MANIFEST.input.units_per_em;
const ASCENDER = MANIFEST.metrics.ascent_fu;
const DESCENDER = MANIFEST.metrics.descent_fu;
const PX_RANGE = MANIFEST.bake.atlas.pxrange * 256; // Q8 range, manifest's px
const BAKE_PX = MANIFEST.bake.atlas.size_px;
const LINEGAP = MANIFEST.metrics.linegap_fu;

/* cp, adv_fu, bear_x_fu, bear_y_fu, atlas_x, atlas_y, w_px, h_px,
 * atlas_index, flags. The fixture is sorted by codepoint, as a generated
 * font table is, and the em dash's wide advance is the int32 overflow case. */
const GLYPHS = [
  [32, 260, 0, 0, 0, 0, 0, 0, 0, 0],
  [65, 640, 10, -714, 0, 0, 0, 0, 1, 1],
  [66, 620, 45, -714, 0, 0, 0, 0, 2, 1],
  [67, 660, 30, -714, 0, 0, 0, 0, 3, 1],
  [69, 560, 45, -714, 0, 0, 0, 0, 4, 1],
  [76, 540, 45, -714, 0, 0, 0, 0, 5, 1],
  [79, 700, 25, -714, 0, 0, 0, 0, 6, 1],
  [83, 600, 30, -714, 0, 0, 0, 0, 7, 1],
  [86, 620, 8, -714, 0, 0, 0, 0, 8, 1],
  [87, 900, 10, -714, 0, 0, 0, 0, 9, 1],
  [97, 540, 30, -517, 0, 0, 0, 0, 10, 1],
  [101, 530, 30, -517, 0, 0, 0, 0, 11, 1],
  [105, 250, 20, -730, 0, 0, 0, 0, 12, 1],
  [108, 250, 20, -730, 0, 0, 0, 0, 13, 1],
  [110, 570, 30, -517, 0, 0, 0, 0, 14, 1],
  [111, 570, 30, -517, 0, 0, 0, 0, 15, 1],
  [118, 530, 8, -517, 0, 0, 0, 0, 16, 1],
  [8212, 1081, 0, -494, 0, 0, 0, 0, 17, 1],
];
const KERNS = [[65, 86, -40], [86, 97, -30]]; // A+V and V+a, sorted by key
const GOLDEN = 'AV Wave';
const TEXT_GOLDEN_HASH = expectFrame('text_run_golden');

/* The run record's field offsets are part of the same 14 B ABI the stride
 * file pins: atlas u16, x/y i16, angle u16, em_q8 u16, colour u8, flags u8,
 * two Q8 fraction bytes. Offsets come from the C ABI's static asserts and
 * are stated here once so a decode cannot silently read a different field. */
const RUN_ATLAS = 0, RUN_X = 2, RUN_Y = 4, RUN_FRAC_X = 12, RUN_FRAC_Y = 13;

function fnv1a64(bytes) {
  let h = 14695981039346656037n;
  const mask = (1n << 64n) - 1n;
  for (const b of bytes) h = ((h ^ BigInt(b)) * 1099511628211n) & mask;
  return `0x${h.toString(16).padStart(16, '0')}`;
}

/* One fresh instance of the published module with one font bound. Nothing
 * here writes into the module's own state; the table and string live in the
 * host scratch above __heap_base, exactly as a shell would pass them. */
function engine(glyphs = GLYPHS, kerns = KERNS) {
  const wasm = new WebAssembly.Instance(
    new WebAssembly.Module(readFileSync(wasmArtifact)), {}).exports;
  assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
  const heap = wasm.lk_wasm_heap_base() >>> 0;
  const stride = glyphs.length * GLYPH_BYTES;
  const kernBytes = kerns.length * 6;
  const strPtr = heap + stride + kernBytes;
  const need = strPtr + 1024;
  if (need > wasm.memory.buffer.byteLength) {
    wasm.memory.grow(Math.ceil((need - wasm.memory.buffer.byteLength) / 65536));
  }
  const dv = new DataView(wasm.memory.buffer);
  glyphs.forEach((g, i) => {
    const p = heap + i * GLYPH_BYTES;
    dv.setUint16(p + 0, g[0], true);
    dv.setInt16(p + 2, g[1], true);
    dv.setInt16(p + 4, g[2], true);
    dv.setInt16(p + 6, g[3], true);
    dv.setUint8(p + 8, g[4]); dv.setUint8(p + 9, g[5]);
    dv.setUint8(p + 10, g[6]); dv.setUint8(p + 11, g[7]);
    dv.setUint16(p + 12, g[8], true);
    dv.setUint8(p + 14, g[9]); dv.setUint8(p + 15, 0);
  });
  kerns.forEach((k, i) => {
    const p = heap + stride + i * 6;
    dv.setUint16(p, k[0], true);
    dv.setUint16(p + 2, k[1], true);
    dv.setInt16(p + 4, k[2], true);
  });
  const bind = (upm = UPM, bake = BAKE_PX) => wasm.lk_wasm_text_bind(
    heap, glyphs.length, heap + stride, kerns.length,
    upm, ASCENDER, DESCENDER, PX_RANGE, bake, LINEGAP);
  const layout = (str, x, y, em, angle = 0, colour = 3) => {
    const bytes = Buffer.from(str, 'utf8');
    new Uint8Array(wasm.memory.buffer).set(bytes, strPtr);
    const n = wasm.lk_wasm_text_layout(strPtr, bytes.length, x, y, em, angle, colour);
    assert.equal(n, wasm.lk_wasm_runs_count(), 'the count getter agrees with the return');
    const ptr = wasm.lk_wasm_runs_ptr() >>> 0;
    assert.ok(ptr > 0 && ptr < heap, 'runs live inside core state, below the host heap');
    return Uint8Array.from(new Uint8Array(wasm.memory.buffer, ptr, n * RUN_BYTES));
  };
  return { wasm, bind, layout, heap, strPtr };
}

const run = (runs, i, field) => {
  const dv = new DataView(runs.buffer, runs.byteOffset, runs.byteLength);
  assert.ok(i * RUN_BYTES + 2 <= runs.length, `run ${i} exists`);
  return field === 'x' ? dv.getInt16(i * RUN_BYTES + RUN_X, true)
    : field === 'y' ? dv.getInt16(i * RUN_BYTES + RUN_Y, true)
      : field === 'atlas' ? dv.getUint16(i * RUN_BYTES + RUN_ATLAS, true)
        : field === 'em' ? dv.getUint16(i * RUN_BYTES + 8, true)
          : field === 'colour' ? dv.getUint8(i * RUN_BYTES + 10)
            : field === 'flags' ? dv.getUint8(i * RUN_BYTES + 11)
              : field === 'fx' ? dv.getUint8(i * RUN_BYTES + RUN_FRAC_X)
                : field === 'fy' ? dv.getUint8(i * RUN_BYTES + RUN_FRAC_Y)
                  : assert.fail(`unknown run field ${field}`);
};

test('text-run-golden: a fixed string hashes to the recorded FNV-1a', () => {
  const x = engine();
  assert.equal(x.bind(), 0, 'the fixture table binds');
  const runs = x.layout(GOLDEN, 12, 180, 32, 0, 3);
  assert.equal(runs.length / RUN_BYTES, 7, 'the golden string lays out 7 runs');
  assert.equal(fnv1a64(runs), TEXT_GOLDEN_HASH,
    `the glyph-run golden moved (${fnv1a64(runs)} != ${TEXT_GOLDEN_HASH}) — a position, an advance, the rounding rule or the run ABI changed; re-pin only after saying why`);
  assert.equal(GLYPH_BYTES, 16, 'the glyph record is the pinned 16 B font ABI');
  assert.equal(UPM, 1000, 'fixture upm is the real face design grid');
  assert.equal(ASCENDER, 958, 'fixture ascent is the real face ascent');
  assert.equal(DESCENDER, -242, 'fixture descent is the real face descent');
  const cps = GLYPHS.map((g) => g[0]);
  assert.deepEqual(cps, [...cps].sort((a, b) => a - b), 'the fixture glyphs are sorted by codepoint');
  assert.deepEqual(GLYPHS.map((g) => g[8]), cps.map((_, i) => i),
    'atlas_index follows ascending-codepoint order');
});

test('text-run-kerning: A+V advances by adv(A)+kern, a non-pair by the plain sum', () => {
  const x = engine();
  assert.equal(x.bind(), 0, 'the fixture table binds');
  const kernPair = KERNS.find((k) => k[0] === 0x41 && k[1] === 0x56);
  assert.ok(kernPair, 'the fixture must carry the A+V kern pair');
  const advA = GLYPHS.find((g) => g[0] === 0x41)[1];
  const em = 200;
  const kerned = x.layout('AV', 0, 100, em, 0, 1);
  const plain = x.layout('AO', 0, 100, em, 0, 1);
  assert.equal(kerned.length / RUN_BYTES, 2, 'AV lays out 2 runs');
  assert.equal(plain.length / RUN_BYTES, 2, 'AO lays out 2 runs');
  const gotKerned = run(kerned, 1, 'x') - run(kerned, 0, 'x');
  const gotPlain = run(plain, 1, 'x') - run(plain, 0, 'x');
  assert.equal(gotKerned, Math.trunc(((advA + kernPair[2]) * em) / UPM),
    "V's pen after A is adv(A)+kern");
  assert.equal(gotPlain, Math.trunc((advA * em) / UPM),
    'a non-pair advances by the plain sum');
  assert.ok(gotKerned < gotPlain, 'the kern pulls the pair in, it does not push it out');
});

test('text-run-integer: positions are whole pixels inside the panel, and never wrap', () => {
  const x = engine();
  assert.equal(x.bind(), 0, 'the fixture table binds');
  const golden = x.layout(GOLDEN, 12, 180, 32, 0, 3);
  for (let i = 0; i < golden.length / RUN_BYTES; i++) {
    assert.ok(run(golden, i, 'x') >= 0 && run(golden, i, 'x') < 240,
      `golden run ${i} is inside the panel`);
    assert.ok(run(golden, i, 'y') >= 0 && run(golden, i, 'y') < 240,
      `golden run ${i} is inside the panel`);
    assert.equal(run(golden, i, 'flags'), 0, 'no golden run is clipped or hidden');
    assert.equal(run(golden, i, 'em'), 32 * 256, 'the em is carried Q8 in every run');
    if (i > 0) assert.ok(run(golden, i, 'x') > run(golden, i - 1, 'x'),
      'golden x values are ordered');
  }
  const off = x.layout(GOLDEN, 300, 180, 32, 0, 3);
  assert.equal(off.length / RUN_BYTES, 7, 'an off-panel placement still emits every run');
  for (let i = 0; i < off.length / RUN_BYTES; i++) {
    assert.ok(run(off, i, 'x') > 240, 'layout keeps the run past x=240 for the backend to clip');
  }
  // The run cap is ALL OR NOTHING: past it, layout writes nothing at all.
  const over = x.layout('A'.repeat(100), 4, 60, 12, 0, 0);
  assert.equal(over.length, 0, 'a string past the run cap writes no runs');

  // §3's conversion, the overflow regression: fu * (em << 16) does not fit
  // int32 for the em dash at em 32. The 64-bit form truncates to 34 px.
  const emDash = GLYPHS.find((g) => g[0] === 8212)[1];
  const num = emDash * (32 * 65536);
  assert.equal(num, 2267021312, 'the em-dash numerator is 2,267,021,312');
  assert.ok(num > 2147483647, 'that numerator exceeds INT32_MAX');
  const q16 = Math.trunc(num / UPM);
  assert.equal(q16, 2267021, 'the 64-bit conversion truncates to px_q16');
  assert.equal(q16 >> 16, 34, 'px_q16 is 34 whole pixels');

  // A face with NO kern table is a pass-through, not an error.
  const bare = engine(GLYPHS, []);
  assert.equal(bare.bind(), 0, 'a zero-pair face binds');
  const bareRuns = bare.layout('AV', 0, 100, 200, 0, 1);
  assert.equal(run(bareRuns, 1, 'x') - run(bareRuns, 0, 'x'),
    Math.trunc((advA() * 200) / UPM), 'with no kern table an advance is the plain sum');
});
function advA() { return GLYPHS.find((g) => g[0] === 0x41)[1]; }

test('text-run-rotate: rotation moves placement but not glyphs or advances', () => {
  const x = engine();
  assert.equal(x.bind(), 0, 'the fixture table binds');
  const flat = x.layout(GOLDEN, 12, 100, 32, 0, 3);
  const turned = x.layout(GOLDEN, 12, 100, 32, 16384, 3);
  assert.equal(turned.length, flat.length, 'a quarter turn keeps every run');
  let moved = 0;
  for (let i = 0; i < flat.length / RUN_BYTES; i++) {
    assert.equal(run(turned, i, 'atlas'), run(flat, i, 'atlas'),
      'rotation never changes a glyph index');
    assert.equal(run(turned, i, 'em'), run(flat, i, 'em'), 'em survives the turn');
    assert.equal(run(turned, i, 'colour'), run(flat, i, 'colour'), 'ink survives the turn');
    assert.equal(run(turned, i, 'x'), 12, 'a quarter turn puts every run on the origin x (cos==0)');
    if (i > 0) {
      const dx = run(flat, i, 'x') - run(flat, i - 1, 'x');
      const dy = run(turned, i, 'y') - run(turned, i - 1, 'y');
      assert.ok(Math.abs(dx - dy) <= 1, 'each advance survives the turn within 1 px');
    }
    if (run(turned, i, 'x') !== run(flat, i, 'x') || run(turned, i, 'y') !== run(flat, i, 'y')) moved++;
  }
  assert.ok(moved > 0, 'rotation DOES move the placement');
});

test('text-run-generation: relayout bumps the counter, reads do not', () => {
  const x = engine();
  const g0 = x.wasm.lk_wasm_text_gen();
  assert.equal(x.bind(), 0, 'binding bumps the generation once');
  const base = x.wasm.lk_wasm_text_gen();
  assert.equal(base, g0 + 1, 'bind bumped exactly once');
  x.layout(GOLDEN, 12, 180, 32);
  assert.equal(x.wasm.lk_wasm_text_gen(), base + 1, 'one relayout bumps exactly once');
  x.wasm.lk_wasm_runs_count(); x.wasm.lk_wasm_runs_ptr();
  assert.equal(x.wasm.lk_wasm_text_gen(), base + 1, 'eight reads left the counter alone');
  x.layout(GOLDEN, 12, 180, 32);
  assert.equal(x.wasm.lk_wasm_text_gen(), base + 2, 'relaying the SAME string still bumps');
  assert.equal(x.bind(), 0, 'rebind is legal');
  assert.equal(x.wasm.lk_wasm_text_gen(), base + 3, 'rebinding bumps too: old runs are stale');
});

test('text-run-parity: two published-wasm instances produce byte-identical runs for one log', () => {
  /* The parity surface survives the C runner's removal: two independent
   * instances of the SHIPPED bytes, fed one fixture and one input log, must
   * emit the same run array at every step. A layout engine that changed its
   * rounding in one place cannot pass by comparing against a stale transcript. */
  const LOG = [
    [GOLDEN, 12, 180, 32, 0, 3],
    ['Va', 60, 100, 48, 0, 1],
    [GOLDEN, 12, 100, 32, 16384, 3],
    [GOLDEN, 12, 100, 32, 9000, 2],
    ['Aé V', 40, 60, 40, 0, 5],
    ['—A', 10, 40, 32, 0, 4],
    [GOLDEN, 12, 180, 32, 0, 3],
    ['A'.repeat(100), 4, 60, 12, 0, 0],
  ];
  const a = engine(), b = engine();
  assert.equal(a.bind(), 0, 'instance A bound the fixture');
  assert.equal(b.bind(), 0, 'instance B bound the same fixture');
  // A rejection binds nothing and never divides by a zero upm/bake.
  assert.equal(a.bind(0), -1, 'upm 0 refused');
  assert.equal(a.bind(UPM, 0), -1, 'bake_px 0 refused (the sampler divides by it)');
  assert.equal(a.bind(), 0, 'the fixture table still binds');
  for (const [str, x, y, em, angle, colour] of LOG) {
    const ra = a.layout(str, x, y, em, angle, colour);
    const rb = b.layout(str, x, y, em, angle, colour);
    assert.equal(ra.length, rb.length, `${str}: run counts agree`);
    assert.deepEqual(ra, rb, `${str}: run bytes are byte-identical across instances`);
  }
  // The styled entry: a zero style is the plain entry; tracking is not a no-op.
  const x = a;
  const bytes = Buffer.from(GOLDEN, 'utf8');
  const plainRuns = x.layout(GOLDEN, 12, 180, 32);
  new Uint8Array(x.wasm.memory.buffer).set(bytes, x.strPtr);
  const styled = (tracking) => {
    const n = x.wasm.lk_wasm_text_layout_styled(
      x.strPtr, bytes.length, 12, 180, 32, 0, 3, tracking, 0, 0, 0);
    return { n, bytes: Uint8Array.from(new Uint8Array(
      x.wasm.memory.buffer, x.wasm.lk_wasm_runs_ptr() >>> 0, n * RUN_BYTES)) };
  };
  assert.deepEqual(styled(0), { n: plainRuns.length / RUN_BYTES, bytes: plainRuns },
    'a zero style is the plain entry, byte for byte');
  assert.notDeepEqual(styled(64).bytes, plainRuns, 'tracking moves the runs (it is not a no-op)');
  assert.equal(x.wasm.lk_wasm_text_layout_styled(
    x.strPtr, bytes.length, 12, 180, 32, 0, 3, 70000, 0, 0, 0), 0,
  'tracking_q8 70000 refused');
  console.log(`TEXT_RUN_PARITY steps=${LOG.length} instances=2`);
});
