#!/usr/bin/env node
/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Generate the committed KDP v8 frame fixtures from the golden op sequences in
 * tests/test_gyrfalcon_compositor.c (render_state_f0, render_gradient_f1,
 * render_triangle_f1). Each fixture is 6-byte codec header + op stream +
 * END_FRAME(CRC-16/CCITT-FALSE), the same shape as tests/vectors/kdp_v8_*.hex.
 *
 * Run: node desktop/mirror-web/scripts/make-fixtures.mjs
 */
import { writeFileSync, mkdirSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { crc16, HEADER_BYTES, OP, STYLE_FILL_ON, VERSION } from '../src/wire.js';

const here = dirname(fileURLToPath(import.meta.url));
const outDir = join(here, '..', 'tests', 'fixtures');

const u8 = (v) => [v & 0xff];
const u16 = (v) => [v & 0xff, (v >> 8) & 0xff];
const i16 = u16;
const u32 = (v) => [v & 0xff, (v >> 8) & 0xff, (v >>> 16) & 0xff, (v >>> 24) & 0xff];

function style(rgb565, blend = 0) {
  const r5 = (rgb565 >> 11) & 0x1f, g6 = (rgb565 >> 5) & 0x3f, b5 = rgb565 & 0x1f;
  const r = (r5 << 3) | (r5 >> 2), g = (g6 << 2) | (g6 >> 4), b = (b5 << 3) | (b5 >> 2);
  return [OP.STYLE,
    STYLE_FILL_ON, r, g, b, 255,
    r, g, b, 255,
    r, g, b, 255,
    1, 0, 0, 0, blend];
}

function op(code, ...bytes) {
  return [code, ...bytes.flat(2)];
}

function finishFrame(seq, ops) {
  const flat = ops.flat();
  const crc = crc16(Uint8Array.from(flat));
  const header = [VERSION, seq & 0xff, 0, 1, 0, 0];
  return Uint8Array.from([...header, ...flat, OP.END_FRAME, ...u16(crc)]);
}

function formatHex(bytes, comment) {
  const lines = [comment];
  for (let i = 0; i < bytes.length; i += 16) {
    lines.push(Array.from(bytes.subarray(i, i + 16), (b) => b.toString(16).padStart(2, '0')).join(' '));
  }
  return lines.join('\n') + '\n';
}

/* tests/test_gyrfalcon_compositor.c render_state_f0() */
function stateF0() {
  const mTranslate = [65536, 0, 20 * 65536, 0, 65536, 10 * 65536, 0, 0, 65536];
  const mScale = [2 * 65536, 0, 8 * 65536, 0, 2 * 65536, 8 * 65536, 0, 0, 65536];
  return [
    op(OP.CLEAR, u16(0x0000)),
    op(OP.CLIP, i16(20), i16(20), u16(200), u16(200)),
    style(0x001f),
    op(OP.RECT, i16(0), i16(0), u16(240), u16(240), u8(0)),
    op(OP.CLIP_RESET),
    style(0x0000),
    op(OP.TRANSFORM, mTranslate.map(u32)),
    style(0xf800),
    op(OP.RECT, i16(10), i16(10), u16(60), u16(40), u8(0)),
    op(OP.TRANSFORM, mScale.map(u32)),
    style(0x07ff),
    op(OP.ELLIPSE, i16(50), i16(50), u16(15), u16(15)),
    op(OP.TRANSFORM_RESET),
    style(0x07e0),
    op(OP.RECT, i16(150), i16(150), u16(40), u16(40), u8(0)),
  ];
}

/* render_gradient_f1() */
function gradientF1() {
  const stopsL = [{ pos: 0, colour: 0x0000 }, { pos: 255, colour: 0xffff }];
  const stopsR = [{ pos: 0, colour: 0xf800 }, { pos: 127, colour: 0xffe0 }, { pos: 255, colour: 0xffff }];
  const stopsBytes = (stops) => stops.flatMap((s) => [s.pos, ...u16(s.colour)]);
  return [
    op(OP.CLEAR, u16(0x0000)),
    op(OP.CLIP, i16(40), i16(40), u16(160), u16(160)),
    style(0x0000),
    op(OP.GRADIENT_LINEAR, i16(0), i16(0), i16(239), i16(239), u8(stopsL.length), u8(0), stopsBytes(stopsL)),
    op(OP.GRADIENT_RADIAL, i16(200), i16(60), u16(80), u8(stopsR.length), u8(0), stopsBytes(stopsR)),
    op(OP.CLIP_RESET),
  ];
}

/* render_triangle_f1() */
function triangleF1() {
  return [
    op(OP.CLEAR, u16(0xffff)),
    style(0x07ff),
    op(OP.TRIANGLE, i16(120), i16(10), i16(230), i16(150), i16(10), i16(150)),
    style(0xf81f),
    op(OP.TRIANGLE, i16(60), i16(60), i16(180), i16(60), i16(120), i16(180)),
  ];
}

const fixtures = [
  ['frames_state_f0.kdp.txt', 1, stateF0(), 'frames_state_f0: KDP v8 encoding of golden op sequence (tests/test_gyrfalcon_compositor.c)'],
  ['frames_gradient_f1.kdp.txt', 2, gradientF1(), 'frames_gradient_f1: KDP v8 encoding of golden op sequence'],
  ['frames_triangle_f1.kdp.txt', 3, triangleF1(), 'frames_triangle_f1: KDP v8 encoding of golden op sequence'],
];

mkdirSync(outDir, { recursive: true });
for (const [name, seq, ops, comment] of fixtures) {
  const bytes = finishFrame(seq, ops);
  writeFileSync(join(outDir, name), formatHex(bytes, `# ${comment}\n# ${HEADER_BYTES}-byte header + ${bytes.length - HEADER_BYTES} payload bytes`));
  console.log(`${name}: ${bytes.length} bytes`);
}
