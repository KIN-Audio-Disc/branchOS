// leafos-bam-table.test.mjs — the guest's BAM helpers are the PIN's table,
// reached through the generated view, not a second approximation.
//
// Graphics.rotate imports bamSinQ16/bamCosQ16 from as/pins.generated.ts, which
// tools/gen-pins.mjs derives from the pinned gyrfalcon/src/bam.c. This row
// checks BOTH seams: the generated words against every word of the C table,
// and the compiled re-exported helpers through all 256 BAM indices. A stale
// generator, a wrong index or a wrong widening cannot pass silently.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  BAM_SIN_Q15, bamSinQ16, bamCosQ16, BAM_WORDS, BAM_QUARTER_TURN,
  BAM_INDEX_SHIFT, BAM_WIDEN
} from '../tools/pins.generated.mjs';
import { compileSketch, buildCore, createCore, instantiateSketch } from '../tools/sketch-host.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const cTable = readFileSync(join(root, 'third_party', 'kin-engines',
  'gyrfalcon', 'src', 'bam.c'), 'utf8');

function pinned() {
  const start = cTable.indexOf('gfx_bam_sin_q15[256]');
  const open = cTable.indexOf('{', start);
  const close = cTable.indexOf('};', open);
  assert.ok(start > 0 && open > start && close > open, 'the pin has no 256-word sine table');
  const words = [...cTable.slice(open, close).matchAll(/-?\d+/g)].map((m) => Number(m[0]));
  assert.equal(words.length, BAM_WORDS, 'the pinned table is not the generated word count');
  assert.equal(words[BAM_QUARTER_TURN], Math.max(...BAM_SIN_Q15),
    'the pin says its quarter turn is the table maximum');
  return words;
}

test('BAM16: all generated words and both compiled helpers match the pinned table', async () => {
  const pinWords = pinned();
  assert.deepEqual([...BAM_SIN_Q15], pinWords,
    'tools/pins.generated.mjs has a different sine table than the pin');
  const path = compileSketch(join(root, 'tests', 'fixtures', 'text-letters-probe.ts'),
    'bam-table');
  const core = await createCore(buildCore());
  const { exports } = await instantiateSketch(path, core, null);
  const step = 1 << BAM_INDEX_SHIFT;
  for (let i = 0; i < BAM_WORDS; i++) {
    const angle = i * step;
    assert.equal(exports.sinQ16(angle), bamSinQ16(angle),
      `sin BAM ${angle}: the guest differs from the generated view`);
    assert.equal(exports.cosQ16(angle), bamCosQ16(angle),
      `cos BAM ${angle}: the guest differs from the generated quarter-turn view`);
    assert.equal(exports.sinQ16(angle), pinWords[i] * BAM_WIDEN,
      `sin BAM ${angle}: Q16 word differs from the pin`);
  }
  console.log(`BAM_TABLE words=${BAM_WORDS} sin[${BAM_QUARTER_TURN}]=${exports.sinQ16(BAM_QUARTER_TURN * step)} cos[0]=${exports.cosQ16(0)}`);
});
