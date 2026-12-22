#!/usr/bin/env node
// gen-pins.mjs — the ONE generator for the pinned numeric facts leafOS uses
// twice: the BAM table behind rotate(), and the 36-byte xform word layout.
//
//   node tools/gen-pins.mjs           # write both generated views
//   node tools/gen-pins.mjs --check   # compare in memory; fail on drift
//
// Authority, in the committed kin-graphics submodule at HEAD's gitlink
// (AGENTS.md §3; the compat symlinks under third_party/kin-engines are not a
// second authority):
//   gyrfalcon/src/bam.c              the 256 Q1.15 sine words
//   kdp/ops/ops.json                 transform.blob.fixed and wire.version
//   gyrfalcon/include/gyrfalcon.h    LK_XFORM_ONE and the row-major xform
//
// The TS view is what the guest compiles; the .mjs view carries the SAME
// derived values to node tests, so a test can never pin a second 36, ONE,
// sine word or scale factor. Both files are byte-compared by --check.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
const PIN_REL = 'third_party/kin-graphics';
const pinRoot = join(root, PIN_REL);
const BAM_C = join(pinRoot, 'gyrfalcon', 'src', 'bam.c');
const OPS_JSON = join(pinRoot, 'kdp', 'ops', 'ops.json');
const XFORM_H = join(pinRoot, 'gyrfalcon', 'include', 'gyrfalcon.h');
const TS_OUT = join(root, 'src', 'generated', 'pins.generated.ts');
const MJS_OUT = join(root, 'tools', 'pins.generated.mjs');

const argv = process.argv.slice(2);
const check = argv.includes('--check');
assert.ok(argv.length === Number(check),
  `gen-pins: unknown argument(s) ${argv.filter((a) => a !== '--check').join(' ') || '(--check twice)'}`);
assert.ok(new Set(argv).size === argv.length, 'gen-pins: --check given twice');

const read = (path) => {
  try {
    return readFileSync(path, 'utf8');
  } catch (e) {
    throw new Error(`gen-pins: cannot read ${path} (${e.code ?? e.message}). ` +
      `Fix: git submodule update --init ${PIN_REL}`);
  }
};
const git = (args, cwd) => {
  try {
    return execFileSync('git', args, { cwd, encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'] }).trim();
  } catch (e) {
    throw new Error(`gen-pins: git ${args.join(' ')} failed in ${cwd}: ` +
      `${(e.stderr ?? '').toString().trim() || e.message}`);
  }
};

// The kin-graphics pin, not a checkout next door: the generated view belongs
// to the tree that will be committed, so it must name that gitlink. A staged
// gitlink differing from HEAD is the pending pin move; otherwise HEAD owns
// the pin. The checkout must still equal whichever gitlink is the authority.
let headGitlink = '';
let stagedGitlink = '';
try { headGitlink = git(['rev-parse', `HEAD:${PIN_REL}`], root); } catch { headGitlink = ''; }
try { stagedGitlink = git(['rev-parse', `:${PIN_REL}`], root); } catch { stagedGitlink = ''; }
const pinnedSha = /^[0-9a-f]{40}$/.test(stagedGitlink) && stagedGitlink !== headGitlink
  ? stagedGitlink
  : (/^[0-9a-f]{40}$/.test(headGitlink) ? headGitlink : stagedGitlink);
const checkedOut = git(['rev-parse', 'HEAD'], pinRoot);
assert.match(pinnedSha, /^[0-9a-f]{40}$/,
  `gen-pins: neither :${PIN_REL} nor HEAD:${PIN_REL} names a 40-byte kin-graphics gitlink (${pinnedSha})`);
assert.equal(checkedOut, pinnedSha,
  `gen-pins: ${PIN_REL} is at ${checkedOut}, but the pin is ${pinnedSha}. ` +
  `Fix: git submodule update ${PIN_REL}`);

function bamWords(text) {
  const start = text.indexOf('gfx_bam_sin_q15[256]');
  const open = text.indexOf('{', start);
  const close = text.indexOf('};', open);
  assert.ok(start >= 0 && open > start && close > open,
    'gen-pins: bam.c has no gfx_bam_sin_q15[256] table');
  const words = [...text.slice(open + 1, close).matchAll(/[+-]?\d+/g)].map((m) => Number(m[0]));
  assert.equal(words.length, 256, `gen-pins: the pinned sine table has ${words.length} words, not 256`);
  assert.ok(words.every((w) => Number.isInteger(w) && w >= -32768 && w <= 32767),
    'gen-pins: a pinned sine word is outside the int16_t domain');
  assert.equal(words[words.length / 4], 32767,
    'gen-pins: the table quarter turn is not its +1 word');
  return words;
}

function opsFacts(text) {
  let doc;
  try {
    doc = JSON.parse(text);
  } catch (e) {
    throw new Error(`gen-pins: ops.json is not JSON: ${e.message}`);
  }
  const version = doc?.wire?.version;
  assert.ok(Number.isInteger(version) && version > 0,
    `gen-pins: ops.json wire.version is ${JSON.stringify(version)}, not a positive integer`);
  const transform = doc.ops?.find((op) => op?.name === 'transform');
  const bytes = transform?.blob?.fixed;
  assert.ok(Number.isInteger(bytes) && bytes > 0 && bytes % 4 === 0,
    `gen-pins: transform.blob.fixed is ${JSON.stringify(bytes)}, not a positive whole-word count`);
  const blobField = (transform.wire ?? []).find((field) => /^blob matrix\d+$/.test(field));
  assert.ok(blobField, 'gen-pins: transform has no `blob matrixN` wire field');
  assert.equal(Number(blobField.slice('blob matrix'.length)), bytes,
    `gen-pins: ${blobField} disagrees with transform.blob.fixed ${bytes}`);
  return { version, bytes, doc: transform.doc ?? '' };
}

function xformFacts(text, bytes) {
  const one = /^#define\s+LK_XFORM_ONE\s+(\d+)\s*$/m.exec(text);
  const half = /^#define\s+LK_XFORM_HALF\s+(\d+)\s*$/m.exec(text);
  assert.ok(one && half, 'gen-pins: gyrfalcon.h has no LK_XFORM_ONE/LK_XFORM_HALF pair');
  const q16One = Number(one[1]);
  const q16Shift = Math.log2(q16One);
  assert.ok(Number.isInteger(q16Shift) && q16Shift > 0,
    `gen-pins: LK_XFORM_ONE ${q16One} is not a binary fixed-point unit`);
  assert.equal(q16One / Number(half[1]), 2,
    'gen-pins: LK_XFORM_HALF is not half of LK_XFORM_ONE');
  assert.ok(Number.isInteger(q16Shift / 2),
    `gen-pins: the Q16 unit ${q16One} has no half-width Q8 unit`);
  const q8Shift = q16Shift / 2;
  // The pin's Q1.15 word is widened to Q16 by the same two unit halves.
  const widen = q16One / Number(half[1]);

  const struct = /typedef struct\s*\{([^}]*)\}\s*lk_xform\s*;/s.exec(text);
  assert.ok(struct, 'gen-pins: gyrfalcon.h has no lk_xform struct');
  const fields = /int32_t\s+([^;]+);/.exec(struct[1])?.[1]
    .split(',').map((s) => s.trim()).filter(Boolean);
  assert.equal(fields?.length, bytes / 4 - 3,
    `gen-pins: lk_xform stores ${fields?.length} coefficients; the other words are the constant row`);
  const rows = [...text.matchAll(/^\s*\*\s+\|([^|]*)\|/gm)]
    .map((m) => m[1].trim().split(/\s+/));
  assert.equal(rows.length, 3, 'gen-pins: no 3x3 row-major matrix comment in gyrfalcon.h');
  const layout = rows.flat();
  assert.equal(layout.length, bytes / 4,
    `gen-pins: the declared matrix has ${layout.length} words, the wire blob has ${bytes / 4}`);
  assert.ok(layout.every((token, at) => fields.includes(token) ||
    (at >= layout.length - 3 && (token === '0' || token === '1'))),
  'gen-pins: an xform matrix cell names neither a struct field nor the constant row');
  assert.deepEqual(rows[2], ['0', '0', '1'],
    'gen-pins: the matrix comment does not declare the constant {0, 0, ONE} row');
  for (const field of fields) {
    assert.equal(layout.filter((token) => token === field).length, 1,
      `gen-pins: xform field ${field} appears more than once in the row-major comment`);
  }

  const constantRow = `{0, 0, ${q16One}}`;
  assert.ok(text.includes(constantRow),
    `gen-pins: gyrfalcon.h does not pin the third row ${constantRow}`);
  return {
    q16One, q16Shift, q8Shift, widen, fields, rows, layout, constantRow,
    thirdRow: [0, 0, q16One],
  };
}

const words = bamWords(read(BAM_C));
const ops = opsFacts(read(OPS_JSON));
const x = xformFacts(read(XFORM_H), ops.bytes);
assert.ok(ops.doc.includes(x.constantRow) && ops.doc.includes(`${ops.bytes} bytes`),
  'gen-pins: ops.json transform doc disagrees with the pinned xform unit or blob width');

const matrixWords = ops.bytes / 4;
const indexShift = Math.log2(words.length);
assert.ok(Number.isInteger(indexShift), 'gen-pins: the BAM table length is not a power of two');
const quarter = words.length / 4;
const index = Object.fromEntries(x.fields.map((name) => [name, x.layout.indexOf(name)]));
const layoutNames = x.layout.map((token) => token === '0' ? 'zero' : token === '1' ? 'one' : token);
const banner = [
  'GENERATED by tools/gen-pins.mjs from the kin-graphics pin ' + pinnedSha + '.',
  'Do not edit. Regenerate: node tools/gen-pins.mjs',
  'CI verifies with: node tools/gen-pins.mjs --check',
];

const chunk = (values, indent) => {
  const out = [];
  for (let at = 0; at < values.length; at += 10) {
    out.push(`${indent}${values.slice(at, at + 10).join(', ')},`);
  }
  return out.join('\n');
};

const ts = [
  '/* ' + banner[0],
  ' * ' + banner[1],
  ' * ' + banner[2] + ' */',
  'import { BAM16 } from "../types";',
  '',
  `export const PIN_SHA: string = "${pinnedSha}";`,
  `export const WIRE_VERSION: i32 = ${ops.version};`,
  `export const BAM_WORDS: i32 = ${words.length};`,
  `export const BAM_INDEX_SHIFT: i32 = ${indexShift};`,
  `export const BAM_INDEX_MASK: i32 = ${words.length - 1};`,
  `export const BAM_QUARTER_TURN: i32 = ${quarter};`,
  `export const BAM_WIDEN: i32 = ${x.widen};`,
  '',
  '/* The pin\'s Q1.15 words. bamCosQ16 is the same table a quarter turn on,',
  ' * never a second trigonometry. */',
  'export const BAM_SIN_Q15: StaticArray<i32> = [',
  chunk(words, '  '),
  '];',
  'export function bamSinQ16(angle: BAM16): i32 {',
  '  return BAM_SIN_Q15[(angle >> BAM_INDEX_SHIFT) & BAM_INDEX_MASK] * BAM_WIDEN;',
  '}',
  'export function bamCosQ16(angle: BAM16): i32 {',
  '  return BAM_SIN_Q15[((angle >> BAM_INDEX_SHIFT) + BAM_QUARTER_TURN) & BAM_INDEX_MASK] * BAM_WIDEN;',
  '}',
  '',
  `export const Q16_SHIFT: i32 = ${x.q16Shift};`,
  `export const Q8_SHIFT: i32 = ${x.q8Shift};`,
  `export const Q16_ONE: i32 = ${x.q16One};`,
  `export const Q8_ONE: i32 = ${2 ** x.q8Shift};`,
  '',
  `/* Row-major ${matrixWords} words (${ops.bytes} bytes): ${layoutNames.join(', ')}.`,
  ' * The constant row is the pin\'s, not a rasteriser preference. */',
  `export const MATRIX_WORDS: i32 = ${matrixWords};`,
  `export const MATRIX_BYTES: i32 = ${ops.bytes};`,
  ...x.fields.map((name) => `export const MATRIX_IDX_${name.toUpperCase()}: i32 = ${index[name]};`),
  'export const MATRIX_THIRD_ROW: StaticArray<i32> = [' + x.thirdRow.join(', ') + '];',
  '',
].join('\n');

const mjs = [
  '// ' + banner[0],
  '// ' + banner[1],
  '// ' + banner[2],
  `export const PIN_SHA = ${JSON.stringify(pinnedSha)};`,
  `export const WIRE_VERSION = ${ops.version};`,
  `export const BAM_WORDS = ${words.length};`,
  `export const BAM_INDEX_SHIFT = ${indexShift};`,
  `export const BAM_INDEX_MASK = ${words.length - 1};`,
  `export const BAM_QUARTER_TURN = ${quarter};`,
  `export const BAM_WIDEN = ${x.widen};`,
  `export const BAM_SIN_Q15 = Object.freeze([`,
  chunk(words, '  '),
  ']);',
  'export function bamSinQ16(angle) {',
  '  return BAM_SIN_Q15[(angle >> BAM_INDEX_SHIFT) & BAM_INDEX_MASK] * BAM_WIDEN;',
  '}',
  'export function bamCosQ16(angle) {',
  '  return BAM_SIN_Q15[((angle >> BAM_INDEX_SHIFT) + BAM_QUARTER_TURN) & BAM_INDEX_MASK] * BAM_WIDEN;',
  '}',
  `export const Q16_SHIFT = ${x.q16Shift};`,
  `export const Q8_SHIFT = ${x.q8Shift};`,
  `export const Q16_ONE = ${x.q16One};`,
  `export const Q8_ONE = ${2 ** x.q8Shift};`,
  `export const MATRIX_WORDS = ${matrixWords};`,
  `export const MATRIX_BYTES = ${ops.bytes};`,
  `export const MATRIX_LAYOUT = Object.freeze(${JSON.stringify(layoutNames)});`,
  `export const MATRIX_INDEX = Object.freeze(${JSON.stringify(Object.fromEntries(x.fields.map((n) => [n.toUpperCase(), index[n]])))});`,
  `export const MATRIX_THIRD_ROW = Object.freeze(${JSON.stringify(x.thirdRow)});`,
  '',
].join('\n');

if (check) {
  for (const [path, text] of [[TS_OUT, ts], [MJS_OUT, mjs]]) {
    let current;
    try {
      current = readFileSync(path, 'utf8');
    } catch (e) {
      throw new Error(`gen-pins --check: ${path} is missing (${e.code ?? e.message}). ` +
        'Fix: node tools/gen-pins.mjs');
    }
    assert.equal(current, text,
      `gen-pins --check: ${path} is stale. Fix: node tools/gen-pins.mjs`);
  }
  console.log(`gen-pins --check: ${words.length} BAM words, wire ${ops.version}, ` +
    `${matrixWords}-word/${ops.bytes}-byte matrix at pin ${pinnedSha}`);
} else {
  writeFileSync(TS_OUT, ts);
  writeFileSync(MJS_OUT, mjs);
  console.log(`gen-pins: wrote ${TS_OUT} and ${MJS_OUT} ` +
    `(${words.length} BAM words, wire ${ops.version}, ${matrixWords}-word matrix at pin ${pinnedSha})`);
}
