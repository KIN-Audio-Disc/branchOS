#!/usr/bin/env node
// scripts/update-as-wire-golden.mjs — the ONLY supported way to re-baseline
// tests/fixtures/as-wire-emit.golden.json and the shared colour-corner table
// tests/fixtures/p5-colour-corners.csv.
//
// Usage: node scripts/update-as-wire-golden.mjs
//
// tests/leafos-as-wire.test.mjs imports captureWireStream() from here and only
// COMPARES its result with the committed golden. Setting UPDATE_GOLDEN in a
// test run is refused by name, so an inherited environment can no longer
// rewrite the golden while node reports a pass. This command is deliberate:
// it prints the old and new digest, is never called by the gate or a test,
// and its golden diff belongs in the change that altered the wire bytes.
//
// The probe is the SHIPPED front end: it is compiled and instantiated through
// tools/sketch-host.mjs against a freestanding core, so every import is bound
// by its real name and blob verbs copy guest bytes into the core scratch.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { join, relative, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { compileSketch, createCore, instantiateSketch } from '../tools/sketch-host.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const goldenPath = join(root, 'tests', 'fixtures', 'as-wire-emit.golden.json');
const cornersPath = join(root, 'tests', 'fixtures', 'p5-colour-corners.csv');
const cornersHeader = 'mode,h,r,g,b,a';
const cornerHues = [0, 43, 85, 128, 171, 213];

function crc16(bytes, start, count) {
  let sum = 0xffff;
  for (let i = 0; i < count; i++) {
    sum ^= bytes[start + i] << 8;
    for (let bit = 0; bit < 8; bit++) {
      sum = (sum & 0x8000) !== 0 ? ((sum << 1) ^ 0x1021) & 0xffff : (sum << 1) & 0xffff;
    }
  }
  return sum;
}

/* Payload size, DERIVED from the pinned table rather than restated here.
 *
 * This function used to be a forty-line switch: a third hand-written copy of
 * the wire layout, checked against nothing. It agreed with ops.json until the
 * day it did not (wire v3 grew `image` and retired `sprite`), and then the
 * golden generator walked frames with the old arithmetic. The table already
 * says every width and every blob rule, so the only thing worth writing here
 * is the derivation. */
const OPS_JSON = fileURLToPath(
	new URL('../third_party/kin-engines/kdp/ops/ops.json', import.meta.url)
);
const WIDTH = { u8: 1, i8: 1, u16: 2, i16: 2, u32: 4, i32: 4 };
const LAYOUT = new Map();
for (const op of JSON.parse(readFileSync(OPS_JSON, 'utf8')).ops) {
	if (op.opcode === undefined || !op.wire) continue;
	const fields = op.wire.filter((f) => !f.startsWith('blob '));
	let off = 0;
	const offsets = new Map();
	for (const field of fields) {
		const [type, name] = field.split(' ');
		offsets.set(name, { at: off, width: WIDTH[type] });
		off += WIDTH[type];
	}
	LAYOUT.set(op.opcode, { fixed: off, offsets, blob: op.blob ?? null });
}

function fixedPayloadSize(opcode, frame, at) {
	/* END_FRAME is the terminator: its two bytes are the CRC, not a payload the
	 * walk steps over, so it reports 0 and the loop breaks on it. */
	if (opcode === 0) return 0;
	const row = LAYOUT.get(opcode);
	if (row === undefined) return -1;
	if (row.blob === null) return row.fixed;
	const unit = row.blob.unit;
	const len = row.offsets.get(row.blob.len_field);
	if (len === undefined) {
		/* A constant-size blob declares no length field: the unit IS the size. */
		return row.fixed + unit;
	}
	const p = at + 1 + len.at;
	const count = len.width === 1 ? frame[p] : frame.readUInt16LE(p);
	return row.fixed + count * unit;
}

function inspectStream(bytes, len, segmentCount, overflow, ptr, name) {
  assert.ok(len > 0, `${name}: the probe emitted no bytes`);
  assert.equal(overflow, 0, `${name}: the probe overflowed the segment arena`);
  assert.ok(segmentCount > 0, `${name}: the probe closed at least one segment`);

  const stream = Buffer.from(bytes.subarray(ptr, ptr + len));
  const segments = [];
  const opcodes = new Set();
  let off = 0;
  while (off < stream.length) {
    assert.ok(off + 2 <= stream.length, 'truncated segment length');
    const size = stream.readUInt16LE(off);
    assert.ok(size >= 9 && off + 2 + size <= stream.length, 'truncated segment bytes');
    const frame = stream.subarray(off + 2, off + 2 + size);
    assert.equal(frame[0], 4, `${name}: the frame carries the current wire version (got ${frame[0]})`);
    assert.equal(frame[4], 0, `${name}: probe uses the flag-clear dialect`);
    assert.equal(frame[frame.length - 3], 0, 'END_FRAME is last');
    const crc = frame.readUInt16LE(frame.length - 2);
    assert.equal(crc, crc16(frame, 6, frame.length - 9), 'segment CRC covers the ops');
    let i = 6;
    for (;;) {
      const opcode = frame[i];
      opcodes.add(opcode);
      const payload = fixedPayloadSize(opcode, frame, i);
      assert.ok(payload >= 0, `unknown probe opcode 0x${opcode.toString(16)}`);
      assert.ok(i + 1 + payload <= frame.length - 2, `opcode 0x${opcode.toString(16)} overruns END_FRAME`);
      if (opcode === 0) break;
      i += 1 + payload;
    }
    assert.equal(i, frame.length - 3, 'the op walk lands exactly on END_FRAME');
    segments.push(frame.toString('hex'));
    off += 2 + size;
  }
  assert.equal(off, stream.length, 'segment records exactly fill the stream');

  return {
    bytes: len,
    segments: segmentCount,
    opcodes: [...opcodes].sort((a, b) => a - b).map((v) => `0x${v.toString(16).padStart(2, '0')}`),
    sha256: createHash('sha256').update(stream).digest('hex'),
    frames: segments
  };
}

// Every byte check lives here so the test can only compare, never rewrite.
// Two named sections: the raw OpWriter stream (unchanged) and the p5-surface
// Graphics stream. Both go through the same segment/CRC/op-walk validator.
// The host builder binds exactly the probe's declared imports (no phantoms),
// against a core whose own import list createCore proves is empty.
export async function captureWireStream() {
  const probe = compileSketch(join(root, 'tests', 'fixtures', 'as-wire-probe.ts'), 'as-wire');
  const module = new WebAssembly.Module(readFileSync(probe));
  const core = await createCore();
  const sketch = await instantiateSketch(module, core, null);
  const x = sketch.exports;
  const bytes = new Uint8Array(x.memory.buffer);
  const writerLen = x.emit_all();
  const writer = inspectStream(bytes, writerLen, x.segments(), x.overflow(),
                               x.ops_ptr(), 'writer');
  const graphicsLen = x.emit_graphics();
  const graphics = inspectStream(bytes, graphicsLen, x.captured_segments(),
                                 x.captured_overflow(), x.captured_ptr(), 'graphics');
  return { writer, graphics };
}

/* The p5 byte-wheel proof. Graphics's fill() emits an exact RGB888 triple
 * (0x53) followed by pen_alpha (0x50), so the emitted stream carries the
 * colour bytes C is asked to reproduce. Both wheels use alpha 255; the
 * trailing RGB fill does not, which makes the last twelve opaque fill pens
 * the twelve corners in emission order (HSB six, then HSL six). */
export function colourCornersFromFrames(frames) {
  const opaqueFills = [];
  for (const hex of frames) {
    const frame = Buffer.from(hex, 'hex');
    let i = 6;
    let pending = null;
    for (;;) {
      const opcode = frame[i];
      const payload = fixedPayloadSize(opcode, frame, i);
      assert.ok(payload >= 0, `colour corners: unknown probe opcode 0x${opcode.toString(16)}`);
      assert.ok(i + 1 + payload <= frame.length - 2, `colour corners: opcode 0x${opcode.toString(16)} overruns END_FRAME`);
      if (opcode === 0) break;
      if (opcode === 0x53) {
        pending = { which: frame[i + 1], r: frame[i + 2], g: frame[i + 3], b: frame[i + 4] };
      } else if (opcode === 0x50) {
        assert.ok(pending, 'colour corners: pen_alpha must follow a pen_rgb888 triple');
        if (pending.which === 0 && frame[i + 1] === 255)
          opaqueFills.push({ r: pending.r, g: pending.g, b: pending.b });
        pending = null;
      } else {
        pending = null;
      }
      i += 1 + payload;
    }
    assert.equal(i, frame.length - 3, 'colour corners: op walk must land exactly on END_FRAME');
  }
  assert.ok(opaqueFills.length >= 12,
    `colour corners: ${opaqueFills.length} opaque fill pens, expected at least the twelve wheel corners`);
  return opaqueFills.slice(-12).map((c, i) => ({
    mode: i < 6 ? 'HSB' : 'HSL',
    h: cornerHues[i % 6],
    r: c.r, g: c.g, b: c.b, a: 255
  }));
}

export function formatColourCorners(rows) {
  assert.equal(rows.length, 12, 'colour table: exactly twelve corners');
  return `${cornersHeader}\n${rows.map((c) => `${c.mode},${c.h},${c.r},${c.g},${c.b},${c.a}`).join('\n')}\n`;
}

export function parseColourCornersCsv(text) {
  const lines = text.split('\n');
  assert.equal(lines.at(-1), '', 'colour table: must end with one newline');
  lines.pop();
  assert.equal(lines[0], cornersHeader, 'colour table: header must be mode,h,r,g,b,a');
  assert.equal(lines.length, 13, 'colour table: header plus twelve corners');
  return lines.slice(1).map((line, i) => {
    const f = line.split(',');
    assert.equal(f.length, 6, `colour table: row ${i + 1} must have six fields`);
    const row = {
      mode: f[0], h: Number(f[1]), r: Number(f[2]), g: Number(f[3]), b: Number(f[4]), a: Number(f[5])
    };
    assert.ok(['HSB', 'HSL'].includes(row.mode), `colour table: row ${i + 1} has mode ${row.mode}`);
    assert.equal(row.h, cornerHues[i % 6], `colour table: row ${i + 1} has hue ${row.h}`);
    assert.equal(row.mode, i < 6 ? 'HSB' : 'HSL', `colour table: row ${i + 1} has mode ${row.mode}`);
    assert.equal(row.a, 255, `colour table: row ${i + 1} has alpha ${row.a}`);
    for (const key of ['r', 'g', 'b']) {
      assert.ok(Number.isInteger(row[key]) && row[key] >= 0 && row[key] <= 255,
        `colour table: row ${i + 1} has ${key}=${f[['r', 'g', 'b'].indexOf(key) + 2]}`);
    }
    return row;
  });
}

async function main() {
  assert.equal(process.argv.length, 2, 'usage: node scripts/update-as-wire-golden.mjs');
  const actual = await captureWireStream();
  const before = existsSync(goldenPath)
    ? createHash('sha256').update(readFileSync(goldenPath)).digest('hex')
    : 'missing';
  const corners = colourCornersFromFrames(actual.graphics.frames);
  const csv = formatColourCorners(corners);
  assert.deepEqual(parseColourCornersCsv(csv), corners, 'colour table does not round-trip');
  writeFileSync(goldenPath, `${JSON.stringify(actual, null, 2)}\n`);
  writeFileSync(cornersPath, csv);
  console.log(`updated ${relative(root, goldenPath)}: file sha256 ${before.slice(0, 12)} -> ${createHash('sha256').update(readFileSync(goldenPath)).digest('hex').slice(0, 12)}`);
  console.log(`updated ${relative(root, cornersPath)}: ${corners.length} corners decoded from the p5 Graphics stream`);
  for (const [name, section] of Object.entries(actual)) {
    console.log(`  ${name}: sha256 ${section.sha256} (${section.bytes} bytes, ${section.segments} segments)`);
  }
}

// Importing this module from the test must not re-baseline anything.
if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  main().catch((err) => {
    console.error(err);
    process.exitCode = 1;
  });
}
