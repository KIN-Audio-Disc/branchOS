/* leafos-style-doors.test.mjs — wire v7, ONE style door and the text façade.
 *
 * The shipped guest is compiled with its exact import set and replayed through
 * lk_wasm_replay_ops; a narrow probe built from the SAME generated façade and
 * Graphics record then writes all eighteen ink fields through `style` and
 * emits the geometry-only `text` op. Opcodes, field order and widths come from
 * the pinned ops.json / ops_wire.h, never from a literal in this file. Each
 * retired v5 state/colour door is asserted ABSENT from the probe's imports.
 * The bytes, the executor's acceptance of them, and a push/pop frame whose
 * replay hash equals the unscoped baseline are all proved.
 */
import test from 'node:test';
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import {
  bamSinQ16, bamCosQ16, BAM_INDEX_SHIFT,
  Q16_ONE, Q8_ONE, MATRIX_WORDS, MATRIX_BYTES, MATRIX_INDEX,
  MATRIX_THIRD_ROW, MATRIX_LAYOUT
} from '../tools/pins.generated.mjs';
import {
  API, compileSketch, buildCore, createCore, instantiateSketch,
  assertShippedImportSet, appendStateHost, frameBytes, rgba
} from '../tools/sketch-host.mjs';
import {
  WIRE_VERSION, OPS, fixedPayloadSize
} from '../third_party/kin-engines/kdp/ops/generated/ops_host.mjs';
import { root } from './harness.mjs';

const pin = join(root, 'third_party', 'kin-engines');
const opsDoc = JSON.parse(readFileSync(join(pin, 'kdp', 'ops', 'ops.json'), 'utf8'));
const wireHeader = readFileSync(join(pin, 'kdp', 'ops', 'generated', 'ops_wire.h'), 'utf8');
const colourHeader = readFileSync(join(pin, 'gyrfalcon', 'include', 'gyrfalcon_color.h'), 'utf8');

/* ONE build and ONE shipped-entry compile for this file. Both are lazy paths:
 * each test instantiates a FRESH core and guest from the same bytes. */
let corePath;
const builtCore = () => (corePath ??= buildCore());
let entryWasm;
const shippedEntry = () => (entryWasm ??= compileSketch(join(root, 'src', 'entry.ts'), 'style-shipped'));

const macro = (text, name) => {
  const m = new RegExp(`^#define\\s+${name}\\s+([^\\s/]+)`, 'm').exec(text);
  assert.ok(m, `${name} is not named by the pinned header`);
  const raw = m[1].replace(/U$/, '');
  return /^0x[0-9a-fA-F]+U?$/.test(raw) ? Number.parseInt(raw, 16) : Number(raw);
};
const C = (name) => macro(colourHeader, name);
const TEXT_STROKE = C('LK_STYLE_TEXT_STROKE_ON');
const opByName = (name) => OPS.find((op) => op.name === name);
const opByCode = (opcode) => OPS.find((op) => op.opcode === opcode);
/* Blob metadata stays a direct ops.json read: the generated view names blob
 * wire fields but does not carry their length field, unit or fixed count. */
const blobOf = (op) => opsDoc.ops.find((row) => row.name === op.name)?.blob;
const code = (name) => {
  const op = opByName(name);
  assert.equal(typeof op?.opcode, 'number', `${name}: no opcode in the pinned table`);
  return op.opcode;
};
const width = (type) => {
  const n = fixedPayloadSize({ wire: [`${type} _`] });
  assert.ok(Number.isInteger(n) && n >= 0,
    `${type}: no fixed width in the pinned field types`);
  return n;
};
const fixedWidth = (type) => {
  const n = fixedPayloadSize({ wire: [`${type} _`] });
  return n >= 0 ? n : 0;
};
const payloadLen = (op) => fixedPayloadSize({
  ...op,
  wire: (op.wire ?? []).filter((f) => fixedPayloadSize({ wire: [f] }) >= 0),
});
const blobBytes = (op, bytes, at) => {
  const blob = blobOf(op);
  if (!blob || blob.fixed !== undefined) return blob?.fixed ?? 0;
  const field = op.wire.find((f) => f.endsWith(` ${blob.len_field}`));
  const [type] = field.split(' ');
  const off = (op.wire ?? []).slice(0, (op.wire ?? []).indexOf(field))
    .reduce((n, f) => n + fixedWidth(f.split(' ')[0]), 0);
  const n = width(type) === 1 ? bytes[at + off]
    : (bytes.readUInt16LE ? bytes.readUInt16LE(at + off)
      : bytes[at + off] | (bytes[at + off + 1] << 8));
  return n * blob.unit;
};
const fieldOff = (name, field) => {
  const op = opByName(name);
  let at = 0;
  for (const entry of op.wire ?? []) {
    const [type, key] = entry.split(' ');
    if (key === field) return at;
    at += fixedWidth(type);
  }
  assert.fail(`${name}.${field}: no field in the pinned table`);
};
/* Read a style record by the pinned field names, never by a hand-typed byte
 * offset: the whole point of the one style door is that its layout is the
 * table's, and a drift in the table has to fail here by name. */
const styleFields = (bytes) => Object.fromEntries(
  (opByName('style').wire ?? []).map((entry) => {
    const [type, key] = entry.split(' ');
    const at = fieldOff('style', key);
    let v = 0;
    for (let i = 0; i < width(type); i++) v |= bytes[at + i] << (8 * i);
    return [key, v];
  }));
/* The expected bytes are BUILT from the table's field order; no test hand-types
 * a payload layout that the emitter and executor already derive. */
const expected = (name, values) => {
  const op = opByName(name);
  const out = [op.opcode];
  for (const field of op.wire ?? []) {
    const [type, key] = field.split(' ');
    if (type === 'blob') continue;
    assert.ok(Object.hasOwn(values, key), `${name}.${key}: no expected value`);
    let v = values[key] >>> 0;
    for (let i = 0; i < width(type); i++) out.push((v >>> (8 * i)) & 0xff);
  }
  return out;
};

const parseFrame = (wire) => {
  assert.equal(wire[0], WIRE_VERSION, 'the frame carries the pinned wire version');
  let at = opsDoc.wire.header_bytes;
  const ops = [];
  while (at < wire.length) {
    const op = opByCode(wire[at++]);
    assert.ok(op, `an unknown opcode at ${at - 1} would have been skipped, not named`);
    const n = payloadLen(op);
    assert.ok(at + n <= wire.length, `${op.name} payload overruns the frame`);
    const blob = blobBytes(op, wire, at);
    ops.push({ name: op.name, bytes: [...wire.subarray(at, at + n)],
               blob: [...wire.subarray(at + n, at + n + blob)] });
    at += n + blob;
    if (op.name === 'end_frame') break;
  }
  assert.equal(at, wire.length, 'trailing bytes after END_FRAME');
  return ops;
};
const segments = (stream) => {
  let at = 0;
  const ops = [];
  while (at + 2 <= stream.length) {
    const n = stream[at] | (stream[at + 1] << 8);
    at += 2;
    assert.ok(n > 0 && at + n <= stream.length, 'a recorded segment overruns the stream');
    ops.push(...parseFrame(stream.subarray(at, at + n)));
    at += n;
  }
  assert.equal(at, stream.length, 'a partial [u16 length] record was published');
  return ops;
};
const segmentOps = (stream) => {
  let at = 0;
  const records = [];
  while (at + 2 <= stream.length) {
    const n = stream[at] | (stream[at + 1] << 8);
    at += 2;
    assert.ok(n > 0 && at + n <= stream.length, 'a recorded segment overruns the stream');
    records.push(parseFrame(stream.subarray(at, at + n)));
    at += n;
  }
  assert.equal(at, stream.length, 'a partial [u16 length] record was published');
  return records;
};
const frameTexts = (stream) => {
  const texts = [];
  let at = 0;
  while (at + 2 <= stream.length) {
    const n = stream[at] | (stream[at + 1] << 8);
    at += 2;
    const end = at + n;
    let p = at + opsDoc.wire.header_bytes;
    while (p < end) {
      const op = opByCode(stream[p++]);
      assert.ok(op, 'a recorded byte is not a pinned opcode');
      const start = p;
      p += payloadLen(op);
      if (op.name === 'text') {
        const len = stream[start + fieldOff('text', 'n')];
        texts.push(Buffer.from(stream.subarray(start, start + payloadLen(op) + len)));
      }
      p += blobBytes(op, stream, start);
      if (op.name === 'end_frame') {
        p = end;
        break;
      }
    }
    assert.equal(p, end, 'a recorded segment has trailing bytes');
    at = end;
  }
  return texts;
};
/* The BAM words, their widening and the matrix word order all come from the
 * generated view of the pin. tools/gen-pins.mjs proves that view against
 * gyrfalcon/src/bam.c, ops.json and gyrfalcon.h; this test only derives wire
 * expectations from it, never from a second typed table. */
const BAM_STEP = 1 << BAM_INDEX_SHIFT;
const BAM_INDEX_MASK = BAM_STEP - 1;
const BAM16_MASK = Q16_ONE - 1;
const deg = (d) => Math.trunc((d * Q16_ONE) / 360) & BAM16_MASK;
const bamAt = (angle) => (angle >> BAM_INDEX_SHIFT) & BAM_INDEX_MASK;
const sinQ16 = bamSinQ16;
const cosQ16 = bamCosQ16;
const negSinQ16 = (angle) => {
  const s = sinQ16(angle);
  return s === 0 ? 0 : -s; /* never hand JS -0 to a byte-exact matrix proof */
};
const matrix = ({ a, b, c, d, e, f }) => {
  const out = new Array(MATRIX_WORDS).fill(0);
  out[MATRIX_INDEX.A] = a; out[MATRIX_INDEX.B] = b; out[MATRIX_INDEX.C] = c;
  out[MATRIX_INDEX.D] = d; out[MATRIX_INDEX.E] = e; out[MATRIX_INDEX.F] = f;
  const thirdAt = MATRIX_WORDS - MATRIX_THIRD_ROW.length;
  MATRIX_THIRD_ROW.forEach((word, i) => { out[thirdAt + i] = word; });
  return out;
};
const xformWords = (op) => {
  assert.equal(op.name, 'transform', 'expected a transform op');
  assert.equal(op.blob.length, MATRIX_BYTES, 'the matrix blob is the pinned word count');
  assert.deepEqual(MATRIX_LAYOUT.slice(MATRIX_WORDS - MATRIX_THIRD_ROW.length),
    ['zero', 'zero', 'one'], 'the generated row-major layout has the pinned constant row');
  const out = [];
  for (let i = 0; i < MATRIX_BYTES; i += 4) {
    out.push(op.blob[i] | (op.blob[i + 1] << 8) |
             (op.blob[i + 2] << 16) | (op.blob[i + 3] << 24));
  }
  return out;
};

const hash = (x) =>
  `${(x.lk_wasm_hash_hi() >>> 0).toString(16).padStart(8, '0')}` +
  `${(x.lk_wasm_hash_lo() >>> 0).toString(16).padStart(8, '0')}`;
const replay = (core, stream) => {
  const ptr = core.exports.lk_wasm_heap_base() >>> 0;
  const mem = core.exports.memory;
  if (ptr + stream.length > mem.buffer.byteLength) mem.grow(1);
  new Uint8Array(mem.buffer).set(stream, ptr);
  assert.equal(core.exports.lk_wasm_replay_ops(ptr, stream.length), 0,
    'the executor accepted the recorded state frame');
  assert.ok(core.exports.lk_wasm_gfx_ops() > 0, 'the replay executed a draw op');
  return hash(core.exports);
};

test('v6 style façade: one door, pinned bytes, executor acceptance, scoped restore', async () => {
  const creative = shippedEntry();
  assertShippedImportSet(new WebAssembly.Module(readFileSync(creative)));
  const core = await createCore(builtCore());
  const x = core.exports;
  const shipped = await instantiateSketch(creative, core);
  x.lk_wasm_tick();
  appendStateHost(core, { label: 'KIN' });
  const shippedOps = frameBytes(shipped, shipped.exports.present(0));
  assert.ok(shippedOps.length > 0, 'the shipped guest still publishes ops');
  const ptr = x.lk_wasm_heap_base() >>> 0;
  if (ptr + shippedOps.length > x.memory.buffer.byteLength) x.memory.grow(1);
  new Uint8Array(x.memory.buffer).set(shippedOps, ptr);
  assert.equal(x.lk_wasm_replay_ops(ptr, shippedOps.length), 0,
    'the shipped guest\'s own ops still replay on this core');

  const probe = await instantiateSketch(
    compileSketch(join(root, 'tests', 'fixtures', 'style-probe.ts'), 'style-probe'),
    core, null);
  assert.ok(probe.imports.includes(`${API.module}.lk_wasm_style`),
    'the probe never crossed the one style door');
  for (const retired of ['lk_wasm_blend_mode', 'lk_wasm_pen_alpha',
                         'lk_wasm_pen_rgb888', 'lk_wasm_stroke_style']) {
    assert.ok(!probe.imports.includes(`${API.module}.${retired}`),
      `${retired}: a retired v5 door must not be in the v6 façade`);
  }
  for (const retired of ['blend_mode', 'pen_alpha', 'pen_rgb888', 'stroke_style',
                         'text_run']) {
    assert.ok(opsDoc.wire.retired.some((row) => row.name === retired),
      `${retired}: the pinned table must reserve the retired number`);
  }
  const p = probe.exports;

  const FILL = C('LK_STYLE_FILL_ON');
  const STROKE = C('LK_STYLE_STROKE_ON');
  const MULTIPLY = C('LK_BLEND_MULTIPLY');
  const SCREEN = C('LK_BLEND_SCREEN');
  const ROUND = C('LK_CAP_ROUND');
  const SQUARE = C('LK_CAP_SQUARE');
  const BEVEL = C('LK_JOIN_BEVEL');
  const MITER = C('LK_JOIN_MITER');
  const alpha = 200;

  const drive = (mode) => {
    p.begin();
    p.background(255, 255, 255);
    p.fillRgb(0, 0, 0);
    p.stroke(200, 200, 200, 3);
    p.strokeRgb(80, 140, 255);
    p.penAlpha(alpha);
    p.blendMode(MULTIPLY);
    p.capJoin(ROUND, BEVEL);
    if (mode === 'changed') {
      p.blendMode(SCREEN);
      p.capJoin(SQUARE, MITER);
    }
    if (mode === 'scoped') {
      p.push();
      p.blendMode(SCREEN);
      p.capJoin(SQUARE, MITER);
      p.pop();
    }
    if (mode === 'text') p.text();
    if (mode === 'rotated') p.rotatedText();
    if (mode !== 'text' && mode !== 'rotated') p.ring(120, 120, 40);
    p.flush();
    const n = p.copy();
    assert.ok(n > 0 && n <= p.outCap(), 'the whole frame was recorded');
    return Uint8Array.from(new Uint8Array(p.memory.buffer, p.outPtr() >>> 0, n));
  };

  const plain = drive('plain');
  const ops = segments(plain);
  const wantStyle = {
    mask: FILL | STROKE,
    fill_r: 0, fill_g: 0, fill_b: 0, fill_a: alpha,
    stroke_r: 80, stroke_g: 140, stroke_b: 255, stroke_a: alpha,
    text_r: 0, text_g: 0, text_b: 0, text_a: alpha,
    stroke_weight: 3, text_stroke_weight: 0,
    cap: ROUND, join: BEVEL, blend: MULTIPLY
  };
  const styleBytes = expected('style', wantStyle);
  assert.ok(ops.some((o) => o.name === 'style' &&
    JSON.stringify(o.bytes) === JSON.stringify(styleBytes.slice(1))),
    `the one style record ${styleBytes.slice(1).join(',')} was not emitted`);
  assert.equal(code('style'), 0x0c, 'the pinned style opcode is 0x0C');
  assert.equal(macro(wireHeader, 'GFX_OP_STYLE_PAYLOAD'), payloadLen(opByName('style')),
    'the pinned header and the table agree on the style record width');
  assert.equal(payloadLen(opByName('style')), 18, 'the v6 style record is 18 bytes');
  const baseline = replay(core, plain);

  const changed = drive('changed');
  assert.notEqual(replay(core, changed), baseline,
    'the changed blend/cap/join must move pixels: the restore assertion is falsifiable');

  const scoped = drive('scoped');
  const scopedOps = segments(scoped);
  assert.ok(scopedOps.some((o) => o.name === 'push'), 'push was recorded');
  assert.ok(scopedOps.some((o) => o.name === 'pop'), 'pop was recorded');
  const changedStyle = expected('style', { ...wantStyle, cap: SQUARE,
                                                     join: MITER, blend: SCREEN });
  assert.ok(scopedOps.some((o) => o.name === 'style' &&
    JSON.stringify(o.bytes) === JSON.stringify(changedStyle.slice(1))),
    'the scoped style change was recorded');
  assert.ok(scopedOps.some((o) => o.name === 'style' &&
    JSON.stringify(o.bytes) === JSON.stringify(styleBytes.slice(1))),
    'pop re-emitted the full saved style record');
  assert.equal(replay(core, scoped), baseline,
    'push/pop restored the canvas state and style in the CORE');

  /* One v7 text op: true Q8 em, real BAM16 angle, no spacing or flags. */
  const textOps = segments(drive('text'));
  const textBytes = expected('text', { x: 40, y: 90, angle_bam16: 0,
    em_q8: Q8_ONE, font: 1, align: 0, n: 3, tracking_q8: 0, word_q8: 0,
    flags: 0 });
  assert.ok(textOps.some((o) => o.name === 'text' &&
    JSON.stringify(o.bytes) === JSON.stringify(textBytes.slice(1))),
    'the v7 text op was emitted');
  /* text() emits ONE style door, then the C text_p5 door emits a SECOND
   * style with the RGB565-widened face; the façade's is the one under test. */
  const stylesBeforeText = textOps.filter((o) => o.name === 'style');
  const plainInk = styleFields(stylesBeforeText.at(-2).bytes);
  const doorInk = styleFields(stylesBeforeText.at(-1).bytes);
  assert.deepEqual([plainInk.fill_r, plainInk.fill_g,
                    plainInk.fill_b, plainInk.fill_a], [80, 140, 255, 200],
    'face ink is the caller colour with penAlpha composed');
  /* The glyph face is ALWAYS the fill ink: text_* belongs to the band set by
   * textStroke(), whether or not that band is currently enabled. */
  assert.deepEqual([plainInk.text_r, plainInk.text_g,
                    plainInk.text_b, plainInk.text_a], [0, 0, 0, 200],
    'the unstroked face never clobbers band ink');
  assert.equal(plainInk.mask & TEXT_STROKE, 0, 'unstroked text leaves mask bit 2 clear');
  assert.equal(plainInk.text_stroke_weight, 0, 'unstroked text has no band weight');
  assert.deepEqual([doorInk.fill_r, doorInk.fill_g, doorInk.fill_b],
    [82, 142, 255], 'the C door widens its RGB565 face word');
  assert.equal(doorInk.fill_a, 200,
    'the FINAL style before text carries the composed alpha: 255 * 200 / 255 = 200');
  const rotatedBytes = expected('text', { x: 40, y: 90, angle_bam16: 2184,
    em_q8: Q8_ONE, font: 1, align: 0, n: 3, tracking_q8: 0, word_q8: 0,
    flags: 0 });
  assert.ok(segments(drive('rotated')).some((o) => o.name === 'text' &&
    JSON.stringify(o.bytes) === JSON.stringify(rotatedBytes.slice(1))),
    'a rotated request reaches the wire as a real BAM16 angle');
  console.log(`STYLE_V7 ok=1 door=lk_wasm_style opcode=0x0c fields=${styleBytes.length - 1} ` +
              `scope=${baseline} text=0x${code('text').toString(16)}`);
});

test('text alpha: the face uses fill_* and composes the scoped pen alpha once', async () => {
  const core = await createCore(builtCore());
  const probe = await instantiateSketch(
    compileSketch(join(root, 'tests', 'fixtures', 'style-probe.ts'), 'style-alpha-probe'),
    core, null);
  const p = probe.exports;

  /* The band alpha set by textStroke() is composed with the scoped multiplier
   * at call time. Every run inside a scope re-sets it from the raw colour so
   * repeated runs cannot compound the multiplier. */
  const BAND_RGB = [0, 255, 0];
  const BAND_ALPHA = 77;
  const drive = (mode) => {
    p.begin();
    p.background(255, 255, 255);
    p.strokeRgb(9, 9, 9);
    p.penAlpha(mode === 'default' || mode === 'opaque' ? 255 : 200);
    p.textStroke(BAND_RGB[0], BAND_RGB[1], BAND_RGB[2],
                 mode === 'opaque' ? 255 : BAND_ALPHA);
    if (mode === 'scoped') {
      p.push();
      p.penAlpha(64);
      p.textStroke(BAND_RGB[0], BAND_RGB[1], BAND_RGB[2], BAND_ALPHA);
      p.textAlpha();
      p.textStroke(BAND_RGB[0], BAND_RGB[1], BAND_RGB[2], BAND_ALPHA);
      p.textAlpha();
      p.pop();
    }
    p.textAlpha();
    p.flush();
    const n = p.copy();
    assert.ok(n > 0 && n <= p.outCap(), 'the whole frame was recorded');
    return Uint8Array.from(new Uint8Array(p.memory.buffer, p.outPtr() >>> 0, n));
  };

  /* The LAST style before text is the C emitter's, so it is the alpha that
   * actually reaches the glyph face: the façade's earlier style would be
   * overridden by it. */
  const faceInks = (wire) => segmentOps(wire).flatMap((ops) => ops
    .map((op, at) => ({ op, at }))
    .filter(({ op }) => op.name === 'text')
    .map(({ at }) => {
      const styles = ops.slice(0, at).filter((o) => o.name === 'style');
      assert.ok(styles.length >= 2, 'text() emitted its style before the C door');
      return styleFields(styles.at(-1).bytes);
    }));
  const band = (f) => [f.text_r, f.text_g, f.text_b, f.text_a];
  const face = (f) => [f.fill_r, f.fill_g, f.fill_b, f.fill_a];

  const opaque = faceInks(drive('opaque'));
  assert.equal(opaque.length, 1, 'one opaque-band run');
  assert.deepEqual(band(opaque[0]), [...BAND_RGB, 255],
    'band alpha 255 with the default multiplier stays 255');
  assert.deepEqual(face(opaque[0]), [82, 142, 255, 128],
    'the opaque band leaves the face at its composed colour alpha');

  const plain = faceInks(drive('default'));
  assert.equal(plain.length, 1, 'one text call emitted one run');
  assert.deepEqual(face(plain[0]), [82, 142, 255, 128],
    'the final style leaves the default scoped multiplier at colour alpha 128');
  assert.deepEqual(band(plain[0]), [...BAND_RGB, 77],
    'textStroke stays the band ink, not the face');
  assert.notEqual(plain[0].mask & TEXT_STROKE, 0, 'the band is enabled');
  assert.equal(plain[0].text_stroke_weight, 0, 'no band weight was set by text()');

  const faded = faceInks(drive('faded'));
  assert.equal(faded.length, 1, 'one faded run');
  /* (128 * 200 + 127) / 255 = 100 and (77 * 200 + 127) / 255 = 60: both
   * inks use the same integer-only composition. */
  assert.deepEqual(face(faded[0]), [82, 142, 255, 100],
    'penAlpha(200) and colour alpha 128 reach the final style as 100');
  assert.deepEqual(band(faded[0]), [...BAND_RGB, 60],
    'penAlpha(200) and band alpha 77 reach the final style as 60');
  assert.notEqual(faded[0].mask & TEXT_STROKE, 0, 'the faded band stays enabled');
  assert.equal(faded[0].text_stroke_weight, 0, 'fading leaves the band weight alone');

  const scopedWire = drive('scoped');
  const scopedOps = segments(scopedWire);
  assert.ok(scopedOps.some((o) => o.name === 'push'), 'the scope opened');
  assert.ok(scopedOps.some((o) => o.name === 'pop'), 'the scope closed');
  const scoped = faceInks(scopedWire);
  assert.deepEqual(scoped.map((f) => f.fill_a), [32, 32, 100],
    'two inner runs stay at 32; after pop the outer multiplier gives 100');
  assert.deepEqual(scoped.map((f) => band(f)),
    [[...BAND_RGB, 19], [...BAND_RGB, 19], [...BAND_RGB, 60]],
    'both inner bands stay at 19; after pop the outer multiplier gives 60');
  assert.ok(scoped.every((f) => f.fill_r === 82 && f.fill_g === 142 && f.fill_b === 255),
    'every scoped run keeps the caller face colour through RGB565 widening');
  assert.ok(scoped.every((f) => f.mask & TEXT_STROKE),
    'every scoped run keeps the band bit');
  assert.ok(scoped.every((f) => f.text_stroke_weight === 0),
    'every scoped run keeps the band weight');
  console.log(`TEXT_ALPHA end-to-end fill_a default=${face(plain[0])[3]} ` +
              `faded=${face(faded[0])[3]} scoped=${scoped.map((f) => face(f)[3]).join(',')} ` +
              `band_a opaque=${band(opaque[0])[3]} default=${band(plain[0])[3]} ` +
              `faded=${band(faded[0])[3]} scoped=${scoped.map((f) => band(f)[3]).join(',')}`);
});

/* The shipped HOME page, not a hand-built probe: the band is a VISUAL change,
 * so the frame that reaches the replay executor is the evidence. The weight
 * is the page's own setting, read from its one declaration so an owner-changed
 * 4 px / 8 px stroke is proven end to end, never from a stale test literal. */
const homeSource = readFileSync(join(root, 'src', 'pages', 'home.ts'), 'utf8');
const strokeMatch = /const HOME_STROKE_WEIGHT:\s*i32\s*=\s*(\d+)/.exec(homeSource);
assert.ok(strokeMatch, 'HOME declares one stroke weight');
const HOME_STROKE_WEIGHT = Number(strokeMatch[1]);
const radiusMatch = /labelRadius:\s*(\d+)/.exec(homeSource);
assert.ok(radiusMatch, 'HOME declares a ring labelRadius');
const HOME_LABEL_RADIUS = Number(radiusMatch[1]);
const sizeMatch = /labelSize:\s*(\d+)/.exec(homeSource);
assert.ok(sizeMatch, 'HOME declares a ring labelSize');
const HOME_LABEL_SIZE = Number(sizeMatch[1]);
const emMatch = /const LABEL_EM:\s*i32\s*=\s*(\d+)/.exec(homeSource);
assert.ok(emMatch, 'HOME declares its KIN em');
const HOME_KIN_EM = Number(emMatch[1]);
/* ONE centring rule, mirrored from the shipped façade and RADIAL_OS.md §9:
 * the cap band straddles the anchor at 92/256 em. */
const centreBaseline = (em) => Math.trunc((em * 92) / 256);
const LEFTWARD_FROM = deg(90);
const LEFTWARD_TO = deg(270);
const HALF_TURN = deg(180);
const labelDirection = (tangent) =>
  tangent > LEFTWARD_FROM && tangent < LEFTWARD_TO
    ? (tangent + HALF_TURN) & 0xffff : tangent;

test(`HOME ring label: blue ${HOME_STROKE_WEIGHT} px stroke before the text op, pop restores the rect style`, async () => {
  const guestWasm = shippedEntry();
  assertShippedImportSet(new WebAssembly.Module(readFileSync(guestWasm)));
  const core = await createCore(builtCore());
  const x = core.exports;
  const guest = await instantiateSketch(guestWasm, core);
  assert.equal(x.lk_wasm_screen_req(0), 0, 'HOME requested');
  x.lk_wasm_tick();
  appendStateHost(core, { fg: rgba(255, 255, 255, 255) });
  const len = guest.exports.present(0);
  assert.ok(len > 0, 'HOME emitted a frame');
  const stream = frameBytes(guest, len);
  const ops = segments(stream);

  const textAt = ops.findIndex((o) => o.name === 'text');
  assert.ok(textAt > 0, 'HOME draws its ring label text run');
  const pushAt = ops.findIndex((o) => o.name === 'push');
  assert.ok(pushAt >= 0 && pushAt < textAt, 'the stroke is scoped after push');
  const stylesBeforeText = ops
    .map((o, at) => ({ ...o, at }))
    .filter((o) => o.at < textAt && o.name === 'style');
  const blue = stylesBeforeText.find(({ bytes }) => {
    const f = styleFields(bytes);
    return (f.mask & TEXT_STROKE) !== 0 && f.text_r === 0 && f.text_g === 0 &&
           f.text_b === 255 && f.text_a === 255 &&
           f.text_stroke_weight === HOME_STROKE_WEIGHT;
  });
  assert.ok(blue && blue.at > pushAt,
    `a style with mask bit 2, blue text_r/g/b/a and band weight ${HOME_STROKE_WEIGHT} precedes HOME ring text`);
  const fillInk = styleFields(stylesBeforeText.at(-1).bytes);
  assert.deepEqual([fillInk.fill_r, fillInk.fill_g, fillInk.fill_b, fillInk.fill_a],
    [255, 255, 255, 255], 'the white/fg glyph fill is carried on the same text verb');

  const popAt = ops.findIndex((o, at) => at > textAt && o.name === 'pop');
  const rectAt = ops.findIndex((o, at) => at > popAt && o.name === 'rect');
  assert.ok(popAt > textAt && rectAt > popAt, 'the motion rect is drawn after pop');
  const beforePush = styleFields(ops.slice(0, pushAt)
    .filter((o) => o.name === 'style').at(-1).bytes);
  const scopedStyles = ops.slice(popAt, rectAt).filter((o) => o.name === 'style');
  assert.deepEqual(styleFields(scopedStyles[0].bytes), beforePush,
    'pop re-emits the whole pre-stroke style');
  /* The page then fills the rect with fg: only the fill channels and the
   * FILL bit may differ from the record pop restored. */
  const rectInk = styleFields(scopedStyles.at(-1).bytes);
  assert.equal(rectInk.mask & TEXT_STROKE, 0, 'no stroke ink leaks into the motion rect');
  assert.equal(rectInk.text_stroke_weight, 0, 'no band weight leaks into the motion rect');
  for (const field of ['stroke_r', 'stroke_g', 'stroke_b', 'stroke_a',
                       'stroke_weight', 'text_r', 'text_g', 'text_b', 'text_a',
                       'cap', 'join', 'blend']) {
    assert.equal(rectInk[field], beforePush[field], `${field} survived pop unchanged`);
  }
  /* The KIN run uses the SAME centring rule, with no matrix: CENTRE owns
   * horizontal alignment and the +5/18 em baseline centres the Book caps on
   * the ring centre. */
  const kin = frameTexts(stream).find((b) =>
    b.subarray(16, 16 + b[fieldOff('text', 'n')]).toString('utf8') === 'KIN');
  assert.ok(kin, 'HOME draws the centred KIN run');
  assert.equal(kin.readInt16LE(fieldOff('text', 'x')), 120, 'KIN is centred on ring x');
  assert.equal(kin.readInt16LE(fieldOff('text', 'y')),
    120 + centreBaseline(HOME_KIN_EM), 'KIN baseline centres the cap box on ring y');
  assert.equal(kin.readUInt16LE(fieldOff('text', 'em_q8')),
    HOME_KIN_EM * Q8_ONE, 'KIN uses the owner em as true Q8');
  assert.equal(kin.readUInt16LE(fieldOff('text', 'angle_bam16')), 0, 'KIN is upright');
  assert.equal(kin[fieldOff('text', 'align')], 1, 'KIN is horizontally CENTRE');
  console.log(`HOME_STROKE blue=${blue.bytes.join(',')} text_at=${textAt} pop_at=${popAt} rect_at=${rectAt}`);
});

test('HOME ring labels: seven rotated sector names on the ring edge', async () => {
  const guestWasm = shippedEntry();
  assertShippedImportSet(new WebAssembly.Module(readFileSync(guestWasm)));
  const core = await createCore(builtCore());
  const guest = await instantiateSketch(guestWasm, core);
  assert.equal(core.exports.lk_wasm_screen_req(0), 0, 'HOME requested');
  core.exports.lk_wasm_tick();
  const len = guest.exports.present(0);
  const stream = frameBytes(guest, len);
  const texts = frameTexts(stream);
  /* Phase 1 StreetPass adds one avatar readout run (NO_AUTHORITY with no
   * consented host label) after KIN, on the same frozen text door. */
  assert.equal(texts.length, 9,
    'seven ring labels, the centred KIN run, and the avatar readout refusal');

  const nAt = fieldOff('text', 'n');
  const angleAt = fieldOff('text', 'angle_bam16');
  const emAt = fieldOff('text', 'em_q8');
  const alignAt = fieldOff('text', 'align');
  const labels = texts.slice(0, 7).map((b) => {
    const n = b[nAt];
    return {
      text: b.subarray(16, 16 + n).toString('utf8'),
      angle: b.readUInt16LE(angleAt),
      em: b.readUInt16LE(emAt),
      align: b[alignAt],
      x: b.readInt16LE(fieldOff('text', 'x')),
      y: b.readInt16LE(fieldOff('text', 'y')),
    };
  });
  assert.deepEqual(labels.map((l) => l.text),
    ['back', 'browse', 'play', 'playlist', 'history', 'settings', 'gift']);
  assert.ok(labels.every((l) => l.em === HOME_LABEL_SIZE * Q8_ONE),
    `all seven labels use em ${HOME_LABEL_SIZE} as true Q8`);
  /* Local origin: the matrix owns the ring-edge anchor AND the label's
   * tangent orientation; the run stays upright in that local frame so the
   * wire's horizontal CENTRE align subtracts along the advance axis. */
  assert.deepEqual(labels.map((l) => [l.x, l.y, l.align]),
    Array.from({ length: 7 }, () => [0, centreBaseline(HOME_LABEL_SIZE), 1]),
    'every label is locally centred: x=0, y=+92/256 em baseline, align CENTRE');
  assert.ok(labels.every((l) => l.angle === 0),
    'the run carries 0deg; the matrix rotation is the label angle');

  const ops = segments(stream);
  const textOps = ops.filter((o) => o.name === 'text');
  const transforms = ops.filter((o) => o.name === 'transform');
  assert.equal(transforms.length, 14, 'one translate and one rotate per label');
  const degrees = [0, 60, 120, 180, 240, 300, 330];
  for (let i = 0; i < 7; i++) {
    const radial = deg(degrees[i] - 90);
    const tangent = deg(degrees[i]);
    const direction = labelDirection(tangent);
    const ox = Math.floor((cosQ16(radial) * HOME_LABEL_RADIUS) / Q16_ONE);
    const oy = Math.floor((sinQ16(radial) * HOME_LABEL_RADIUS) / Q16_ONE);
    const tx = (120 + ox) * Q16_ONE, ty = (120 + oy) * Q16_ONE;
    assert.deepEqual(xformWords(transforms[i * 2]),
      matrix({ a: Q16_ONE, b: 0, c: 0, d: Q16_ONE, e: tx, f: ty }),
      `label ${i}: the translate word is the BAM ring-edge anchor`);
    assert.deepEqual(xformWords(transforms[i * 2 + 1]),
      matrix({ a: cosQ16(direction), b: sinQ16(direction), c: negSinQ16(direction),
               d: cosQ16(direction), e: tx, f: ty }),
      `label ${i}: rotate uses the pin's table, the §9 flip and keeps the anchor`);
    /* The engine recovers a matrix angle on the table's 256-step grid, so a
     * 60-degree sector composes to the nearest table direction (58.6deg).
     * Assert the quantised clock angle, and that it is within one table step
     * of the declared sector — never a silent jump to a different sector. */
    const composed = (labels[i].angle + (bamAt(direction) << 8)) & 0xffff;
    let error = Math.abs(composed - direction);
    if (error > Q16_ONE / 2) error = Q16_ONE - error;
    assert.ok(error <= BAM_STEP,
      `label ${i}: the composed angle ${composed} is more than one BAM table step from the drawn direction ${direction}`);
    assert.equal(composed, (bamAt(direction) << BAM_INDEX_SHIFT) & BAM16_MASK,
      `label ${i}: the run angle is 0, so the composed angle is the flipped tangent table direction`);
    const textAt = ops.indexOf(textOps[i]);
    assert.ok(ops.indexOf(transforms[i * 2 + 1]) < textAt,
      `label ${i}: its text follows its translate and rotate ops`);
    assert.ok(ops.slice(ops.indexOf(transforms[i * 2 + 1]), textAt)
      .some((o) => o.name === 'style'),
      `label ${i}: the scoped band ink is applied before its run`);
  }
  /* No label may straddle a segment: a segment inherits no pen/matrix, so a
   * split leaves the retried text verb with no face and silently drops the
   * label. This is the regression that hid `history` at v8. */
  const records = segmentOps(stream);
  for (const name of ['back', 'browse', 'play', 'playlist', 'history', 'settings', 'gift']) {
    const record = records.find((r) => r.some((o) => o.name === 'text' &&
      Buffer.from(o.blob).toString('utf8') === name));
    assert.ok(record, `${name}: its text reached a closed segment`);
    const textAt = record.findIndex((o) => o.name === 'text' &&
      Buffer.from(o.blob).toString('utf8') === name);
    assert.equal(record.slice(0, textAt).filter((o) => o.name === 'transform').length, 2,
      `${name}: both translate and rotate are in the SAME segment as the run`);
    assert.ok(record.slice(0, textAt).some((o) => o.name === 'style' &&
      (styleFields(o.bytes).mask & TEXT_STROKE) !== 0),
    `${name}: the band state is in the SAME segment as the run`);
  }
  const firstAt = ops.findIndex((o) => o.name === 'text');
  const labelStyle = styleFields(segments(stream).slice(0, firstAt)
    .filter((o) => o.name === 'style').at(-1).bytes);
  assert.equal(labelStyle.mask & TEXT_STROKE, TEXT_STROKE, 'ring labels carry the band bit');
  assert.equal(labelStyle.text_stroke_weight, 8, 'ring label band is 8 px');
  assert.deepEqual([labelStyle.text_r, labelStyle.text_g, labelStyle.text_b, labelStyle.text_a],
    [0, 0, 255, 255], 'ring label band is blue');
  assert.deepEqual([labelStyle.fill_r, labelStyle.fill_g, labelStyle.fill_b, labelStyle.fill_a],
    [255, 255, 255, 255], 'ring label face is white');
});

test('text door: one trailing alpha scalar, and the handshake now counts the lane door', () => {
  const texts = API.imports.filter((e) => e.export === 'lk_wasm_text_p5' || e.as === 'textP5');
  assert.equal(texts.length, 1, 'the text door was extended in place, not duplicated');
  const door = texts[0];
  assert.equal(door.as, 'textP5', 'the AS façade name is unchanged');
  assert.equal(door.cArity, 13, 'the C arity grew by exactly one scalar');
  assert.deepEqual(door.externParams.at(-1), ['alpha', 'i32'],
    'alpha is the trailing integer argument of the existing door');
  assert.deepEqual(door.publicParams.slice(-2),
    [['alpha', 'i32'], ['from', 'i32=0']],
    'the public wrapper keeps its from offset after the new alpha');
  assert.match(door.call, /flags, colour, alpha$/, 'the wrapper forwards alpha, not from as alpha');

  /* The handshake encodes the wire version and the door COUNT, not a door's
   * arity: the text arity stayed put, and the lane helper moved the count. */
  assert.equal(API.imports.length, 79, 'the core-import half is unchanged by the authored-world door');
  assert.equal(API.hostImports.length, 7, 'the authored-world publish joins the host half');
  const abi = API.abi;
  assert.equal(abi, 524374, 'the authored-world door moved the handshake to 0x80056');
  assert.equal(abi >>> 16, 8, 'the high half is still the pinned wire version');
  assert.equal(abi & 0xffff, 86, 'the low half counts 79 + 7 doors');
  const generated = readFileSync(join(root, 'src', 'generated', 'sketch.generated.ts'), 'utf8');
  assert.equal(generated.split('@external("leafos",').length - 1, abi & 0xffff,
    'the generated façade emits exactly the handshake door count');
  assert.equal(generated.match(/@external\("leafos", "lk_wasm_text_p5"\)/g)?.length, 1,
    'the generated façade still declares one text door');
  assert.equal(generated.match(/export function textP5\(/g)?.length, 1,
    'the generated façade still wraps that one text door once');
  assert.match(readFileSync(join(root, 'src', 'generated', 'abi.generated.ts'), 'utf8'),
    /export const ABI: i32 = 524374;/, 'the generated guest handshake did not move');
  /* The generated C view used to be asserted here by text. The generator's
   * own --check proves both generated views still agree with the door table,
   * without this test depending on a C header the C-free tree will not have. */
  const checked = spawnSync(process.execPath,
    [join(root, 'tools', 'gen-sketch-bindings.mjs'), '--check'],
    { cwd: root, encoding: 'utf8' });
  assert.equal(checked.status, 0,
    `the generated door views drifted from the table:\n${checked.stdout}\n${checked.stderr}`);
});

test('text door alpha: the bridge refuses out-of-range alpha instead of clamping', async () => {
  const core = await createCore(builtCore());
  const x = core.exports;
  const ptr = x.lk_wasm_sketch_scratch_ptr() >>> 0;
  new Uint8Array(x.memory.buffer, ptr, 3).set([0x4b, 0x49, 0x4e]); // KIN
  const args = [ptr, 3, 40, 90, 256, 3, 0, 0, 0, 0, 0, 0x547f];
  assert.equal(x.lk_wasm_text_p5(...args, 255), 0, 'alpha 255 is accepted');
  assert.equal(x.lk_wasm_text_p5(...args, -1), 2, 'negative alpha is GFX_OP_BAD_ARG');
  assert.equal(x.lk_wasm_text_p5(...args, 256), 2, 'alpha above 255 is GFX_OP_BAD_ARG');
});
