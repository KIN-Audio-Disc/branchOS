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
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  API, compileSketch, buildCore, createCore, instantiateSketch,
  assertShippedImportSet, appendStateHost, frameBytes, rgba
} from '../tools/sketch-host.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const pin = join(root, 'third_party', 'kin-engines');
const opsDoc = JSON.parse(readFileSync(join(pin, 'kdp', 'ops', 'ops.json'), 'utf8'));
const wireHeader = readFileSync(join(pin, 'kdp', 'ops', 'generated', 'ops_wire.h'), 'utf8');
const colourHeader = readFileSync(join(pin, 'gyrfalcon', 'include', 'gyrfalcon_color.h'), 'utf8');

const macro = (text, name) => {
  const m = new RegExp(`^#define\\s+${name}\\s+([^\\s/]+)`, 'm').exec(text);
  assert.ok(m, `${name} is not named by the pinned header`);
  const raw = m[1].replace(/U$/, '');
  return /^0x[0-9a-fA-F]+U?$/.test(raw) ? Number.parseInt(raw, 16) : Number(raw);
};
const C = (name) => macro(colourHeader, name);
const TEXT_STROKE = C('LK_STYLE_TEXT_STROKE_ON');
const byName = new Map(opsDoc.ops.map((op) => [op.name, op]));
const byCode = new Map(opsDoc.ops.filter((o) => o.opcode !== undefined)
  .map((op) => [op.opcode, op]));
const code = (name) => {
  const op = byName.get(name);
  assert.equal(typeof op?.opcode, 'number', `${name}: no opcode in the pinned table`);
  return op.opcode;
};
const width = (type) => {
  const n = opsDoc.field_types[type]?.bytes;
  assert.ok(Number.isInteger(n) && !opsDoc.field_types[type]?.variable,
    `${type}: no fixed width in the pinned field types`);
  return n;
};
const fixedWidth = (type) => {
  const row = opsDoc.field_types[type];
  return row && !row.variable ? row.bytes : 0;
};
const payloadLen = (op) => (op.wire ?? [])
  .reduce((n, f) => n + fixedWidth(f.split(' ')[0]), 0);
const blobBytes = (op, bytes, at) => {
  if (!op.blob || op.blob.fixed !== undefined) return op.blob?.fixed ?? 0;
  const field = op.wire.find((f) => f.endsWith(` ${op.blob.len_field}`));
  const [type] = field.split(' ');
  const off = (op.wire ?? []).slice(0, (op.wire ?? []).indexOf(field))
    .reduce((n, f) => n + fixedWidth(f.split(' ')[0]), 0);
  const n = width(type) === 1 ? bytes[at + off]
    : (bytes.readUInt16LE ? bytes.readUInt16LE(at + off)
      : bytes[at + off] | (bytes[at + off + 1] << 8));
  return n * op.blob.unit;
};
const fieldOff = (name, field) => {
  const op = byName.get(name);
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
  (byName.get('style').wire ?? []).map((entry) => {
    const [type, key] = entry.split(' ');
    const at = fieldOff('style', key);
    let v = 0;
    for (let i = 0; i < width(type); i++) v |= bytes[at + i] << (8 * i);
    return [key, v];
  }));
/* The expected bytes are BUILT from the table's field order; no test hand-types
 * a payload layout that the emitter and executor already derive. */
const expected = (name, values) => {
  const op = byName.get(name);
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
  assert.equal(wire[0], opsDoc.wire.version, 'the frame carries the pinned wire version');
  let at = opsDoc.wire.header_bytes;
  const ops = [];
  while (at < wire.length) {
    const op = byCode.get(wire[at++]);
    assert.ok(op, `an unknown opcode at ${at - 1} would have been skipped, not named`);
    const n = payloadLen(op);
    assert.ok(at + n <= wire.length, `${op.name} payload overruns the frame`);
    ops.push({ name: op.name, bytes: [...wire.subarray(at, at + n)] });
    at += n + blobBytes(op, wire, at);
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
  const creative = compileSketch(join(root, 'as', 'entry.ts'), 'style-shipped');
  assertShippedImportSet(new WebAssembly.Module(readFileSync(creative)));
  const core = await createCore(buildCore());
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
  assert.equal(macro(wireHeader, 'GFX_OP_STYLE_PAYLOAD'), payloadLen(byName.get('style')),
    'the pinned header and the table agree on the style record width');
  assert.equal(payloadLen(byName.get('style')), 18, 'the v6 style record is 18 bytes');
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
    em_q8: 256, font: 1, align: 0, n: 3, tracking_q8: 0, word_q8: 0,
    flags: 0 });
  assert.ok(textOps.some((o) => o.name === 'text' &&
    JSON.stringify(o.bytes) === JSON.stringify(textBytes.slice(1))),
    'the v7 text op was emitted');
  const inked = textOps.filter((o) => o.name === 'style').at(-1).bytes;
  const rgbAt = (field) => inked.slice(fieldOff('style', field), fieldOff('style', field) + 3);
  assert.deepEqual(rgbAt('text_r'), [80, 140, 255], 'text ink is in the one style record');
  /* The unstroked path is still the historical one: no bit-2 door, no band
   * weight, and the fill argument still lands in text_* (C's text stroke
   * reads those channels only when the bit is set). */
  const plainInk = styleFields(inked);
  assert.equal(plainInk.mask & TEXT_STROKE, 0, 'unstroked text leaves mask bit 2 clear');
  assert.equal(plainInk.text_stroke_weight, 0, 'unstroked text has no band weight');
  const rotatedBytes = expected('text', { x: 40, y: 90, angle_bam16: 2184,
    em_q8: 256, font: 1, align: 0, n: 3, tracking_q8: 0, word_q8: 0,
    flags: 0 });
  assert.ok(segments(drive('rotated')).some((o) => o.name === 'text' &&
    JSON.stringify(o.bytes) === JSON.stringify(rotatedBytes.slice(1))),
    'a rotated request reaches the wire as a real BAM16 angle');
  console.log(`STYLE_V7 ok=1 door=lk_wasm_style opcode=0x0c fields=${styleBytes.length - 1} ` +
              `scope=${baseline} text=0x${code('text').toString(16)}`);
});

/* The shipped HOME page, not a hand-built probe: the text stroke is a VISUAL
 * change, so the frame that reaches the replay executor is the evidence. The
 * tick-driven angle used to make Graphics.text return before emitting a run;
 * an upright run is the smallest fix that lets the scoped stroke reach wire. */
/* The band weight is the page's own visual setting, not a test constant: read
 * it from the shipped HOME source so an owner-changed 4 px / 8 px stroke is
 * proven end to end instead of silently failing a stale literal. */
const homeSource = readFileSync(join(root, 'as', 'pages', 'home.ts'), 'utf8');
const strokeMatch = /textStrokeWeight\((\d+)\)/.exec(homeSource);
assert.ok(strokeMatch, 'HOME declares a textStrokeWeight');
const HOME_STROKE_WEIGHT = Number(strokeMatch[1]);

test(`HOME KIN run: blue ${HOME_STROKE_WEIGHT} px stroke before the text op, pop restores the rect style`, async () => {
  const guestWasm = compileSketch(join(root, 'as', 'entry.ts'), 'home-stroke');
  assertShippedImportSet(new WebAssembly.Module(readFileSync(guestWasm)));
  const core = await createCore(buildCore());
  const x = core.exports;
  const guest = await instantiateSketch(guestWasm, core);
  assert.equal(x.lk_wasm_screen_req(0), 0, 'HOME requested');
  x.lk_wasm_tick();
  appendStateHost(core, { fg: rgba(255, 255, 255, 255) });
  const len = guest.exports.present(0);
  assert.ok(len > 0, 'HOME emitted a frame');
  const ops = segments(frameBytes(guest, len));

  const textAt = ops.findIndex((o) => o.name === 'text');
  assert.ok(textAt > 0, 'HOME draws its KIN text run');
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
    `a style with mask bit 2, blue text_r/g/b/a and band weight ${HOME_STROKE_WEIGHT} precedes HOME text`);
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
  console.log(`HOME_STROKE blue=${blue.bytes.join(',')} text_at=${textAt} pop_at=${popAt} rect_at=${rectAt}`);
});
