// leafos-bam-table.test.mjs — the AS rotation helper is the PIN's table, not a
// second approximation.
//
// Graphics.rotate must use the same 256-entry Q1.15 sine table the executor's
// lk_bam_sincos and lk_xform_angle_bam16 read. The table is copied as DATA into
// as/graphics.ts (a guest cannot import C); this row compares every word with
// the pinned bam.c AND drives the compiled helpers through all 256 indices,
// so neither a stale data copy nor a wrong index/widening can pass silently.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { compileSketch, buildCore, createCore, instantiateSketch } from '../tools/sketch-host.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const cTable = readFileSync(join(root, 'third_party', 'kin-engines',
  'gyrfalcon', 'src', 'bam.c'), 'utf8');
const graphics = readFileSync(join(root, 'as', 'graphics.ts'), 'utf8');

function pinned() {
  const start = cTable.indexOf('gfx_bam_sin_q15[256]');
  const open = cTable.indexOf('{', start);
  const close = cTable.indexOf('};', open);
  assert.ok(start > 0 && open > start && close > open, 'the pin has no 256-word sine table');
  const words = [...cTable.slice(open, close).matchAll(/-?\d+/g)].map((m) => Number(m[0]));
  assert.equal(words.length, 256, 'the pinned table is not 256 words');
  assert.equal(words[64], 32767, 'the pin says index 64 is +1');
  return words;
}

function asTable() {
  const start = graphics.indexOf('const BAM_SIN_Q15: StaticArray<i32> = [');
  const open = graphics.indexOf('[', start);
  const close = graphics.indexOf('];', open);
  assert.ok(start > 0 && open > start && close > open, 'as/graphics.ts has no 256-word sine table');
  const words = [...graphics.slice(open, close).matchAll(/-?\d+/g)].map((m) => Number(m[0]));
  assert.equal(words.length, 256, 'the AS table is not 256 words');
  return words;
}

test('BAM16: all 256 AS data words and both helpers match the pinned table', async () => {
  const pin = pinned();
  const as = asTable();
  assert.deepEqual(as, pin, 'as/graphics.ts copied a different sine table than the pin');
  const path = compileSketch(join(root, 'tests', 'fixtures', 'text-letters-probe.ts'),
    'bam-table');
  const core = await createCore(buildCore());
  const { exports } = await instantiateSketch(path, core, null);
  for (let i = 0; i < 256; i++) {
    const angle = i * 256;
    assert.equal(exports.sinQ16(angle), pin[i] * 2,
      `sin BAM ${angle}: Q16 word differs from the pin`);
    assert.equal(exports.cosQ16(angle), pin[(i + 64) & 255] * 2,
      `cos BAM ${angle}: the quarter-turn index differs from the pin`);
  }
  console.log(`BAM_TABLE words=256 sin[64]=${exports.sinQ16(16384)} cos[0]=${exports.cosQ16(0)}`);
});
