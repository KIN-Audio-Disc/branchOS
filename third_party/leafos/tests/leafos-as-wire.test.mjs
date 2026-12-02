/* leafos-as-wire.test.mjs — byte oracle for the AssemblyScript op writer.
 *
 * as/wire.ts is a port of the pinned KDP v2 framing and generated emitters.
 * This test compiles a probe that calls EVERY public emitter and compares the
 * captured segment stream with a committed golden. A generator may replace the
 * hand-written writer only when this test stays green.
 *
 * The capture lives in scripts/update-as-wire-golden.mjs so this test can only
 * COMPARE. Re-baselining is that command, run explicitly:
 *   node scripts/update-as-wire-golden.mjs
 * UPDATE_GOLDEN in a test run is refused by name: the gate inherits the
 * environment, and a test that rewrote its own golden reported PASS while the
 * bytes changed.
 */
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, readFileSync } from 'node:fs';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import {
  captureWireStream, colourCornersFromFrames, parseColourCornersCsv
} from '../scripts/update-as-wire-golden.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const goldenPath = fileURLToPath(new URL('fixtures/as-wire-emit.golden.json', import.meta.url));
const cornersPath = fileURLToPath(new URL('fixtures/p5-colour-corners.csv', import.meta.url));
const refusal = 'UPDATE_GOLDEN is set in a test run; re-baseline only with node scripts/update-as-wire-golden.mjs (unset it to run the test)';

test('AS writer and Graphics emit both golden byte streams and valid CRCs', async () => {
  assert.equal(process.env.UPDATE_GOLDEN, undefined, refusal);
  const actual = await captureWireStream();
  assert.ok(existsSync(goldenPath), 'golden is missing: run node scripts/update-as-wire-golden.mjs');
  const golden = JSON.parse(readFileSync(goldenPath, 'utf8'));
  assert.deepEqual(Object.keys(actual).sort(), ['graphics', 'writer']);
  assert.deepEqual(actual.writer, golden.writer, 'the raw OpWriter stream moved');
  assert.deepEqual(actual.graphics, golden.graphics, 'the p5 Graphics stream moved');
});

/* The committed stream, not a fresh capture, is decoded here: editing the
 * golden's colour bytes alone cannot make it claim the C wheel it does not
 * emit. The C host test pins the SAME csv to lk_hsb_to_rgba_byte and
 * lk_hsl_to_rgba_byte, so neither side can move the table by itself. */
/* Wire v4: text is ONE op. The generated writer and the captured Graphics
 * stream must both carry 0xCC and NEITHER may still name a retired text op —
 * the inverse of the assertion this test made while the merge was in flight. */
test('text is one op in the golden: text_run, never a retired text row', () => {
  const golden = JSON.parse(readFileSync(goldenPath, 'utf8'));
  for (const side of ['writer', 'graphics']) {
    assert.ok(golden[side].opcodes.includes('0xcc'),
      `the ${side} stream does not emit text_run (0xCC)`);
    for (const retired of ['0x06', '0xc2', '0xc3']) {
      assert.ok(!golden[side].opcodes.includes(retired),
        `${side} still emits the retired text op ${retired}`);
    }
  }
});

test('the golden emits the twelve colour corners in the shared C table', () => {
  assert.equal(process.env.UPDATE_GOLDEN, undefined, refusal);
  assert.ok(existsSync(cornersPath), 'colour table is missing: run node scripts/update-as-wire-golden.mjs');
  const golden = JSON.parse(readFileSync(goldenPath, 'utf8'));
  const fromGolden = colourCornersFromFrames(golden.graphics.frames);
  const fromCsv = parseColourCornersCsv(readFileSync(cornersPath, 'utf8'));
  assert.deepEqual(fromGolden, fromCsv, 'the AS stream and the C parity table disagree');
});

// The child is named by a private argv flag, not by an inherited environment
// variable: an env sentinel set outside this test could silently remove the
// negative control. The golden oracle is registered in BOTH processes, so the
// child with UPDATE_GOLDEN=1 must fail by name.
if (!process.argv.includes('--golden-refusal-child')) {
  test('UPDATE_GOLDEN cannot pass a test run', () => {
    const result = spawnSync(process.execPath, [fileURLToPath(import.meta.url), '--golden-refusal-child'], {
      cwd: root,
      encoding: 'utf8',
      maxBuffer: 16 * 1024 * 1024,
      env: { ...process.env, UPDATE_GOLDEN: '1' }
    });
    const output = `${result.stdout}${result.stderr}`;
    assert.notEqual(result.status, 0, `the child passed with UPDATE_GOLDEN=1:\n${output}`);
    assert.match(output, /UPDATE_GOLDEN/, `the child did not name the refusal:\n${output}`);
  });
}
