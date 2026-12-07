// tests/leafos-text-letters.test.mjs — v8 transform composition and decorative
// per-letter text through the REAL doors, on a core built from this source.
//
// The narrow AS probe uses the same generated façade and Graphics record as the
// shipped guest. The pinned op table supplies every opcode, field offset and
// width, so the assertions name wire facts rather than a hand-typed payload.
// The two claims that cannot be read from the source are measured here: each
// letter's em/ink/band/offset reaches its OWN text op with a one-scalar blob
// and no copy, and repeated draws do not move the guest allocator's bump
// pointer. Transform words are read back from BOTH the AS scratch and the
// emitted 36-byte blob, and push/pop restores both.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  compileSketch, buildCore, createCore, instantiateSketch, rgba
} from '../tools/sketch-host.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const opsDoc = JSON.parse(readFileSync(join(root, 'third_party', 'kin-engines',
  'kdp', 'ops', 'ops.json'), 'utf8'));
const byName = new Map(opsDoc.ops.map((op) => [op.name, op]));
const byCode = new Map(opsDoc.ops.filter((op) => op.opcode !== undefined)
  .map((op) => [op.opcode, op]));
const WIDTH = Object.fromEntries(Object.entries(opsDoc.field_types)
  .map(([type, row]) => [type, row.bytes]));

const fixedLen = (op) => (op.wire ?? []).reduce((n, field) => {
  const [type] = field.split(' ');
  return n + (WIDTH[type] ?? 0);
}, 0);
const fieldOff = (name, key) => {
  let at = 0;
  for (const field of byName.get(name).wire ?? []) {
    const [type, word] = field.split(' ');
    if (word === key) return at;
    at += WIDTH[type] ?? 0;
  }
  assert.fail(`${name}.${key}: no pinned field`);
};
const read16 = (bytes, at) => bytes[at] | (bytes[at + 1] << 8);
const readI16 = (bytes, at) => {
  const v = read16(bytes, at);
  return v > 32767 ? v - 65536 : v;
};
const read32 = (bytes, at) =>
  (bytes[at] | (bytes[at + 1] << 8) | (bytes[at + 2] << 16) | (bytes[at + 3] << 24)) | 0;

// Walk the whole recorded stream: [u16 length][wire frame] records, each frame
// version/CRC checked, each op consumed exactly, every blob read from its
// pinned length field rather than from a literal in this file.
function segments(stream) {
  const ops = [];
  let at = 0;
  while (at + 2 <= stream.length) {
    const n = read16(stream, at);
    at += 2;
    assert.ok(n > 0 && at + n <= stream.length, 'a recorded segment overruns the stream');
    assert.equal(stream[at], opsDoc.wire.version, 'the frame carries the pinned wire version');
    assert.equal(stream[at + 4] & 1, 0, 'the flag-clear dialect');
    let p = at + opsDoc.wire.header_bytes;
    while (p < at + n) {
      const op = byCode.get(stream[p]);
      assert.ok(op, `unknown opcode 0x${stream[p].toString(16)}`);
      p += 1;
      const start = p;
      p += fixedLen(op);
      assert.ok(p <= at + n, `${op.name}: payload overruns the frame`);
      let blob = 0;
      if (op.blob?.fixed !== undefined) blob = op.blob.fixed;
      else if (op.blob) {
        const field = op.wire.find((f) => f.endsWith(` ${op.blob.len_field}`));
        const lenAt = start + fieldOff(op.name, op.blob.len_field);
        const unit = op.blob.unit ?? 1;
        blob = stream[lenAt] * unit;
      }
      assert.ok(p + blob <= at + n, `${op.name}: blob overruns the frame`);
      ops.push({ name: op.name, bytes: Uint8Array.from(stream.subarray(start, p + blob)),
                 fixed: p - start, blob });
      p += blob;
      if (op.name === 'end_frame') break;
    }
    assert.equal(p, at + n, 'trailing bytes after END_FRAME');
    at += n;
  }
  assert.equal(at, stream.length, 'a partial [u16 length] record was published');
  return ops;
}

function words(op) {
  const out = [];
  for (let i = 0; i < op.blob; i += 4) out.push(read32(op.bytes, i));
  return out;
}

function frame(sketch, drive) {
  sketch.exports.begin();
  drive(sketch);
  sketch.exports.flush();
  const n = sketch.exports.copy();
  assert.ok(n > 0, 'the whole frame was recorded');
  const bytes = Uint8Array.from(new Uint8Array(sketch.exports.memory.buffer,
    sketch.exports.outPtr() >>> 0, n));
  return segments(bytes);
}

async function probe() {
  const path = compileSketch(join(root, 'tests', 'fixtures', 'text-letters-probe.ts'),
    'text-letters');
  const core = await createCore(buildCore());
  return { sketch: await instantiateSketch(path, core, null), exports: core.exports };
}

test('textLetters: one op per scalar, per-letter em/ink/band/offset, no draw heap', async () => {
  const { sketch } = await probe();
  const mem = new Uint8Array(sketch.exports.memory.buffer);
  const view = new DataView(sketch.exports.memory.buffer);
  const styleAt = sketch.exports.stylesPtr() >>> 0;
  const letters = [
    { em: 8, face: rgba(255, 0, 0, 255), band: rgba(0, 0, 255, 255), weight: 3, dx: 0, dy: 0 },
    { em: 12, face: rgba(0, 255, 0, 255), band: rgba(255, 255, 0, 255), weight: 5, dx: 2, dy: -1 },
    { em: 16, face: rgba(255, 255, 255, 255), band: rgba(0, 0, 0, 255), weight: 0, dx: 4, dy: 1 },
  ];
  assert.equal(letters.length * 6, sketch.exports.stylesCap(), 'the probe owns exactly 3 rows');
  letters.forEach((row, i) => {
    [row.em, row.face, row.band, row.weight, row.dx, row.dy]
      .forEach((v, j) => view.setInt32(styleAt + (i * 6 + j) * 4, v | 0, true));
  });
  assert.equal(Buffer.from(mem.buffer, sketch.exports.textPtr() >>> 0, 3).toString(), 'KIN');

  const baseline = frame(sketch, (s) => s.exports.baselineStyle());
  const before = baseline.filter((o) => o.name === 'style').at(-1);
  const ops = frame(sketch, (s) => s.exports.letters());
  const texts = ops.filter((o) => o.name === 'text');
  assert.equal(texts.length, 3, 'one text op per UTF-8 scalar, not one per call');
  assert.deepEqual(texts.map((o) => Buffer.from(o.bytes.subarray(16, 16 + o.blob)).toString()),
    ['K', 'I', 'N'], 'the from/byte-width path draws ONE byte per run and never copies');
  assert.deepEqual(texts.map((o) => read16(o.bytes, fieldOff('text', 'em_q8'))),
    letters.map((r) => r.em << 8), 'each letter carries its own true Q8 em');
  assert.deepEqual(texts.map((o) => {
    const at = fieldOff('text', 'x');
    return [readI16(o.bytes, at), readI16(o.bytes, at + 2)];
  }), letters.map((r) => [20 + r.dx, 30 + r.dy]), 'dx/dy are whole-pixel offsets');

  const styleFields = (bytes) => Object.fromEntries(
    (byName.get('style').wire ?? []).map((field) => {
      const [type, key] = field.split(' ');
      const at = fieldOff('style', key);
      let v = 0;
      for (let i = 0; i < WIDTH[type]; i++) v |= bytes[at + i] << (8 * i);
      return [key, v];
    }));
  const colourHeader = readFileSync(join(root, 'third_party', 'kin-engines',
    'gyrfalcon', 'include', 'gyrfalcon_color.h'), 'utf8');
  const strokeBit = /^#define\s+LK_STYLE_TEXT_STROKE_ON\s+(0x[0-9a-fA-F]+|\d+)U?$/m.exec(colourHeader);
  assert.ok(strokeBit, 'the pinned colour header has no text-stroke bit');
  const TEXT_STROKE = Number(strokeBit[1]);
  for (let i = 0; i < letters.length; i++) {
    const at = ops.findIndex((o) => o === texts[i]);
    assert.ok(at > 1 && ops[at - 2].name === 'style' && ops[at - 1].name === 'style',
      `letter ${i}: one AS apply then the C door's face-ink write`);
    const st = styleFields(ops[at - 2].bytes);
    const row = letters[i];
    assert.deepEqual([st.fill_r, st.fill_g, st.fill_b, st.fill_a],
      [row.face & 255, (row.face >> 8) & 255, (row.face >> 16) & 255, (row.face >>> 24) & 255],
      `letter ${i} face ink`);
    assert.deepEqual([st.text_r, st.text_g, st.text_b, st.text_a],
      [row.band & 255, (row.band >> 8) & 255, (row.band >> 16) & 255, (row.band >>> 24) & 255],
      `letter ${i} band ink`);
    assert.equal(st.text_stroke_weight, row.weight, `letter ${i} band weight`);
    assert.equal(st.mask & TEXT_STROKE, row.weight > 0 ? TEXT_STROKE : 0,
      `letter ${i} band bit`);
  }
  assert.deepEqual(styleFields(ops.filter((o) => o.name === 'style').at(-1).bytes),
    styleFields(before.bytes), 'the style record is restored once after the last letter');
  assert.equal(ops.filter((o) => o.name === 'style').length, letters.length * 2 + 1,
    'one AS apply plus the text door\'s face write per letter, then one final restore');

  // The stub allocator bump pointer: two probes in a row give the block stride;
  // after 60 draws the NEXT probe must move by exactly that same stride.
  const first = sketch.exports.allocProbe() >>> 0;
  const second = sketch.exports.allocProbe() >>> 0;
  const stride = second - first;
  assert.ok(stride > 0, 'the allocation probe itself is usable');
  for (let i = 0; i < 60; i++) frame(sketch, (s) => s.exports.letters());
  const after = sketch.exports.allocProbe() >>> 0;
  assert.equal(after - second, stride,
    '60 textLetters frames allocated nothing between the probes');
  console.log(`TEXT_LETTERS letters=${texts.length} em=${texts.map((o) => read16(o.bytes, fieldOff('text', 'em_q8'))).join(',')} alloc_stride=${stride}`);
});

test('v8 transform: AS composition reaches the 36-byte door, push/pop restores it', async () => {
  const { sketch, exports: core } = await probe();
  const ONE = 65536;
  const Q = (n) => Math.trunc(n / ONE);
  // The pinned BAM table's 90-degree entry: sin = 65534 Q16, cos = 0.
  const sin = (32767 * 2), cos = 0;
  sketch.exports.begin();
  sketch.exports.resetTransform();
  sketch.exports.translate(10 * ONE, 12 * ONE);
  sketch.exports.rotate(16384); // deg(90)
  sketch.exports.scale(256);    // 1:1 in Q8
  const scaleQ16 = 256 << 8; // Q8 256 is 1:1, i.e. ONE in Q16
  const expected = [
    Q(cos * scaleQ16), Q(sin * scaleQ16), 10 * ONE,
    Q(-sin * scaleQ16), Q(cos * scaleQ16), 12 * ONE,
    0, 0, ONE,
  ];
  const wordsInAs = [0, 1, 2, 3, 4, 5, 6, 7, 8].map((i) => sketch.exports.matrixWord(i));
  assert.deepEqual(wordsInAs, expected, 'the AS scratch is the composed Q16 matrix');
  sketch.exports.flush();
  const n = sketch.exports.copy();
  const ops = segments(Uint8Array.from(new Uint8Array(sketch.exports.memory.buffer,
    sketch.exports.outPtr() >>> 0, n)));
  const transformOps = ops.filter((o) => o.name === 'transform');
  assert.ok(transformOps.length >= 3, 'translate/rotate/scale all crossed the blob door');
  assert.deepEqual(words(transformOps.at(-1)), expected,
    'the last 36-byte blob is exactly the AS scratch, row-major');
  assert.ok(ops.some((o) => o.name === 'transform_reset'),
    'resetTransform crossed the scalar door');
  assert.equal(transformOps.at(-1).blob, 36, 'the blob door carries exactly 36 bytes');
  const scratch = core.lk_wasm_sketch_scratch_ptr() >>> 0;
  assert.equal(core.lk_wasm_transform(scratch, 35) !== 0, true, 'a short matrix is refused');
  assert.equal(core.lk_wasm_transform(scratch, 37) !== 0, true, 'a long matrix is refused');

  sketch.exports.resetTransform();
  sketch.exports.begin();
  const insideTx = sketch.exports.scopedTransform();
  assert.equal(insideTx, 10 * ONE, 'the scoped translate was composed inside push');
  assert.equal(sketch.exports.matrixWord(2), 0, 'pop restored the AS translation');
  assert.equal(sketch.exports.transformIsIdentity(), 1, 'pop restored the whole AS matrix');
  sketch.exports.flush();
  const scopedN = sketch.exports.copy();
  const scoped = segments(Uint8Array.from(new Uint8Array(sketch.exports.memory.buffer,
    sketch.exports.outPtr() >>> 0, scopedN)));
  assert.ok(scoped.some((o) => o.name === 'transform'), 'the scoped transform was emitted');
  assert.equal(scoped.filter((o) => o.name === 'transform_reset').length, 0,
    'pop restores the core matrix without a second reset door');
  console.log(`TRANSFORM_V8 words=${wordsInAs.join(',')} push_pop=identity`);
});
