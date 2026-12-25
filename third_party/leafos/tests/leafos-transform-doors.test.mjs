// leafos-transform-doors.test.mjs — the p5 semantic layer above the published
// v8 transport doors. No wire, handshake, pin or dist change is needed: the
// guest composes in Graphics' one matrix and crosses lk_wasm_transform once
// per change; the C door composes in a CALLER's lk_xform and calls the same
// emitter. Both are proved here against the pin's own op table and metrics.
import assert from 'node:assert/strict';
import test from 'node:test';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';

import {
  API, compileSketch, buildCore, createCore, instantiateSketch, importNames,
  assertShippedImportSet, appendStateHost, frameBytes
} from '../tools/sketch-host.mjs';
import {
  Q16_ONE, MATRIX_WORDS, MATRIX_BYTES, MATRIX_INDEX, MATRIX_THIRD_ROW
} from '../tools/pins.generated.mjs';
import { OPS, fixedPayloadSize } from '../third_party/kin-engines/kdp/ops/generated/ops_host.mjs';
import { root } from './harness.mjs';

const ONE = Q16_ONE;
const read = (...parts) => readFileSync(join(root, ...parts), 'utf8');
const sha = (bytes) => createHash('sha256').update(bytes).digest('hex');
const opsDoc = JSON.parse(read('third_party', 'kin-engines', 'kdp', 'ops', 'ops.json'));
const opByCode = new Map(OPS.map((op) => [op.opcode, op]));
const opByName = (name) => {
  const op = OPS.find((row) => row.name === name);
  assert.ok(op, `the pinned table has no ${name} op`);
  return op;
};
const payloadLen = (op) => fixedPayloadSize({
  ...op,
  wire: (op.wire ?? []).filter((f) => fixedPayloadSize({ wire: [f] }) >= 0),
});

/* The probe copies the WHOLE recorder, so one or more [u16 length][wire]
 * records precede the frame bytes. The shipped page's frameBytes export
 * already hands back one bare frame. */
const segments = (stream) => {
  const frames = [];
  let at = 0;
  while (at + 2 <= stream.length) {
    const n = stream[at] | (stream[at + 1] << 8);
    at += 2;
    assert.ok(n > 0 && at + n <= stream.length, 'a recorded segment is whole');
    frames.push(stream.subarray(at, at + n));
    at += n;
  }
  assert.equal(at, stream.length, 'no partial segment length was published');
  return frames;
};

const parseFrame = (wire) => {
  assert.equal(wire[0], 8, 'the frame carries the pinned wire version');
  let at = 6;
  const ops = [];
  while (at < wire.length) {
    const op = opByCode.get(wire[at++]);
    assert.ok(op, `an unknown opcode at ${at - 1} would have been skipped`);
    const n = payloadLen(op);
    const blob = opsDoc.ops.find((row) => row.name === op.name)?.blob?.fixed ?? 0;
    assert.ok(at + n + blob <= wire.length, `${op.name} overruns the frame`);
    ops.push({ name: op.name,
               bytes: Uint8Array.from(wire.subarray(at, at + n)),
               blob: Uint8Array.from(wire.subarray(at + n, at + n + blob)) });
    at += n + blob;
    if (op.name === 'end_frame') break;
  }
  assert.equal(at, wire.length, 'trailing bytes after END_FRAME');
  return ops;
};

/* Matrix words are decoded by offset from the pin's generated LAYOUT, never
 * from a hand-typed position in this file. */
const words = (op) => {
  assert.equal(op.name, 'transform', 'expected a transform op');
  assert.equal(op.blob.length, MATRIX_BYTES, 'the matrix is the pinned 36 bytes');
  const out = new Array(MATRIX_WORDS);
  for (let i = 0; i < MATRIX_WORDS; i++)
    out[i] = Buffer.from(op.blob).readInt32LE(i * 4);
  return out;
};
const matrix = ({ a, b, c, d, e, f }) => {
  const out = new Array(MATRIX_WORDS).fill(0);
  out[MATRIX_INDEX.A] = a; out[MATRIX_INDEX.B] = b; out[MATRIX_INDEX.C] = c;
  out[MATRIX_INDEX.D] = d; out[MATRIX_INDEX.E] = e; out[MATRIX_INDEX.F] = f;
  MATRIX_THIRD_ROW.forEach((w, i) => { out[MATRIX_WORDS - 3 + i] = w; });
  return out;
};
const hash = (x) =>
  `${(x.lk_wasm_hash_hi() >>> 0).toString(16).padStart(8, '0')}` +
  `${(x.lk_wasm_hash_lo() >>> 0).toString(16).padStart(8, '0')}`;

let corePath;
const builtCore = () => (corePath ??= buildCore());
let probeWasm;
const probe = () => (probeWasm ??= compileSketch(
  join(root, 'tests', 'fixtures', 'transform-probe.ts'), 'transform-probe'));

const EXPECTED_IMPORTS = Object.freeze([
  'lk_wasm_clear', 'lk_wasm_line', 'lk_wasm_sketch_begin',
  'lk_wasm_sketch_color', 'lk_wasm_sketch_flush', 'lk_wasm_sketch_stream',
  'lk_wasm_style', 'lk_wasm_transform', 'lk_wasm_transform_reset',
  'lk_wasm_triangle',
].map((n) => `${API.module}.${n}`).sort());

async function drive(mode, core) {
  const guest = await instantiateSketch(probe(), core, EXPECTED_IMPORTS);
  const p = guest.exports;
  p.begin();
  assert.equal(p.reset(), 0, 'resetMatrix crossed the transport door');
  if (mode === 'translate') assert.equal(p.translate(10 * ONE, 20 * ONE), 0);
  if (mode === 'rotate') assert.equal(p.rotate(16384), 0);
  if (mode === 'scale') assert.equal(p.scale(512), 0);
  if (mode === 'shear') assert.equal(p.shear(32768, -32768), 0);
  if (mode === 'all') {
    assert.equal(p.translate(10 * ONE, 20 * ONE), 0);
    assert.equal(p.rotate(16384), 0);
    assert.equal(p.scale(512), 0);
    assert.equal(p.shear(32768, -32768), 0);
  }
  if (mode === 'bad') {
    assert.equal(p.badTranslate(), -1, 'translate refused past 2^30');
    assert.equal(p.badScale(), -1, 'scale refused zero');
    assert.equal(p.badShear(), -1, 'shear refused past 2^30');
    assert.equal(p.identity(), 1, 'no refusal moved the matrix');
  }
  p.draw();
  p.flush();
  const n = p.copy();
  assert.ok(n > 0 && n <= p.outCap(), 'the whole frame was recorded');
  return Uint8Array.from(new Uint8Array(p.memory.buffer, p.outPtr() >>> 0, n));
}

function replay(core, stream) {
  const ptr = core.exports.lk_wasm_heap_base() >>> 0;
  const mem = core.exports.memory;
  if (ptr + stream.length > mem.buffer.byteLength) mem.grow(1);
  new Uint8Array(mem.buffer).set(stream, ptr);
  assert.equal(core.exports.lk_wasm_replay_ops(ptr, stream.length), 0,
    'the executor accepted the transformed frame');
  assert.ok(core.exports.lk_wasm_gfx_ops() > 0, 'the draw ops actually ran');
  return hash(core.exports);
}

test('the five p5 doors are façade verbs over the two published transport doors', () => {
  const imports = importNames(new WebAssembly.Module(readFileSync(probe())));
  assert.deepEqual(imports, [...EXPECTED_IMPORTS],
    'the semantic door must not add a wasm import');
  for (const name of ['lk_wasm_transform', 'lk_wasm_transform_reset'])
    assert.ok(imports.includes(`${API.module}.${name}`), `${name} is the transport`);
  assert.equal(API.abi & 0xffff, 86, 'the handshake counts the authored-world door');
  assert.equal(API.abi >>> 16, 8, 'the wire version is unchanged');
  const graphics = read('src', 'graphics.ts');
  for (const name of ['translate', 'rotate', 'scale', 'shear', 'resetMatrix'])
    assert.match(graphics, new RegExp(`\\n  ${name}\\(`), `${name} is a Graphics verb`);
  console.log(`TRANSFORM_DOORS doors=5 imports=${imports.length} abi=0x${API.abi.toString(16)}`);
});

test('one 0x43 per change, pin-word matrices, 0x44 reset, no coerced inputs', async () => {
  assert.equal(opByName('transform').opcode, 0x43, 'the pinned transform opcode');
  assert.equal(opByName('transform_reset').opcode, 0x44, 'the pinned reset opcode');
  assert.equal(opsDoc.ops.find((op) => op.name === 'transform').blob.fixed,
    MATRIX_BYTES, 'the pin owns the blob length');

  for (const [mode, count] of [['plain', 0], ['translate', 1], ['rotate', 1],
                               ['scale', 1], ['shear', 1], ['all', 4], ['bad', 0]]) {
    const core = await createCore(builtCore());
    const wire = await drive(mode, core);
    const frames = segments(wire);
    assert.equal(frames.length, 1, `${mode}: one closed segment`);
    const ops = parseFrame(frames[0]);
    const transforms = ops.filter((o) => o.name === 'transform');
    assert.equal(transforms.length, count, `${mode}: one transform op per change`);
    assert.equal(ops.filter((o) => o.name === 'transform_reset').length, 1,
      `${mode}: resetMatrix emitted one 0x44`);
    if (mode === 'translate') {
      assert.deepEqual(words(transforms[0]),
        matrix({ a: ONE, b: 0, c: 0, d: ONE, e: 10 * ONE, f: 20 * ONE }),
        'translate writes the Q16 translation column');
    }
    if (mode === 'shear') {
      assert.deepEqual(words(transforms[0]),
        matrix({ a: ONE, b: -32768, c: 32768, d: ONE, e: 0, f: 0 }),
        'shear writes the exact skew coefficients');
    }
    if (mode === 'all')
      assert.notDeepEqual(words(transforms.at(-1)), matrix({
        a: ONE, b: 0, c: 0, d: ONE, e: 0, f: 0 }),
        'four composed changes are not silently dropped');
  }
});

test('transformed frames hash differently; the shipped golden is byte-identical', async () => {
  const hashes = {};
  for (const mode of ['plain', 'translate', 'rotate', 'scale', 'shear', 'all']) {
    const core = await createCore(builtCore());
    hashes[mode] = replay(core, await drive(mode, core));
  }
  for (const mode of ['translate', 'rotate', 'scale', 'shear', 'all'])
    assert.notEqual(hashes[mode], hashes.plain,
      `${mode} moved real pixels, not just a matrix word`);
  assert.equal(new Set(Object.values(hashes)).size, 6,
    'each door produces a distinct frame');

  const frozen = readFileSync(join(root, 'tests', 'fixtures', 'as-wire-emit.golden.json'));
  assert.equal(sha(frozen),
    'f96a3e5818b3ed132180731ad1846ed43147a9d280ed2a1e5f34bc94bd279c0d',
    'the committed frozen golden corpus is untouched');
  const entry = compileSketch(join(root, 'src', 'entry.ts'), 'transform-shipped');
  assertShippedImportSet(new WebAssembly.Module(readFileSync(entry)));
  const core = await createCore(builtCore());
  const guest = await instantiateSketch(entry, core);
  assert.equal(core.exports.lk_wasm_screen_req(0), 0, 'HOME requested');
  core.exports.lk_wasm_tick();
  appendStateHost(core, { label: 'KIN', fg: [255, 255, 255, 255] });
  const shipped = frameBytes(guest, guest.exports.present(0));
  /* Re-baselined with HOME's seventh @gift ring sector and the Phase 1
   * StreetPass avatar readout (five consent PolarGrid arcs + one refusal text
   * run): the frame bytes move, but the executor's replay hash below is
   * unchanged. No pin, wire, import or artefact moved. */
  assert.equal(sha(shipped),
    '912f53c573f3b5f626651c9f7368174ec61954874567fef50dcc9f5d09a08b50',
    'the shipped HOME frame bytes match the seven-sector ring and avatar readout');
  assert.equal(replay(core, shipped), 'e64d5c93f6cd3725',
    'the shipped HOME replay hash is unchanged');
  console.log(`TRANSFORM_DOORS hashes=${Object.values(hashes).join(',')} shipped=${sha(shipped).slice(0, 12)}`);
});

/* The old fourth row compiled a retired C harness against
 * libleafos_core.a and checked the C caller's five matrix doors and a
 * C-only `textWidth` helper. That helper was never a wasm or AS door, so it
 * retires with the C producer; `textWidth`'s numeric metric claim is OPEN in
 * this C-free slice (the AS layout proofs in leafos-text-runs.test.mjs cover
 * the published measurement path). What survives here is the transport claim,
 * proved on the PUBLISHED core through the same AS probe: pinned matrix words,
 * one op per change, and named refusals that emit nothing. */
test('published transform transport doors: pinned matrix words and named refusals', async () => {
  assert.equal(opByName('transform').opcode, 0x43, 'the pinned transform opcode');
  assert.equal(opByName('transform_reset').opcode, 0x44, 'the pinned reset opcode');
  const core = await createCore(builtCore());
  for (const mode of ['translate', 'rotate', 'scale', 'shear', 'all', 'bad']) {
    const wire = await drive(mode, core);
    const [frame] = segments(wire);
    const ops = parseFrame(frame);
    const transforms = ops.filter((op) => op.name === 'transform');
    assert.equal(ops.filter((op) => op.name === 'transform_reset').length, 1,
      `${mode}: resetMatrix emitted one 0x44 on the published core`);
    if (mode === 'bad') {
      assert.equal(transforms.length, 0,
        'out-of-domain refusals emit no transform op');
      continue;
    }
    const want = mode === 'translate' ? 1 : mode === 'all' ? 4 : 1;
    assert.equal(transforms.length, want, `${mode}: one 0x43 per change`);
    for (const op of transforms) {
      assert.deepEqual(words(op).slice(MATRIX_WORDS - 3),
        [...MATRIX_THIRD_ROW], 'the constant row is the pinned one');
    }
    if (mode === 'translate') {
      assert.deepEqual(words(transforms[0]),
        matrix({ a: ONE, b: 0, c: 0, d: ONE, e: 10 * ONE, f: 20 * ONE }),
        'translate writes the Q16 translation column');
    }
  }
  console.log('TRANSFORM_C_FREE published transport doors: 5 modes + refusals');
});
