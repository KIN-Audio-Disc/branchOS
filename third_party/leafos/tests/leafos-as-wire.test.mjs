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
import { captureWireStream } from '../scripts/update-as-wire-golden.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const goldenPath = fileURLToPath(new URL('fixtures/as-wire-emit.golden.json', import.meta.url));
const refusal = 'UPDATE_GOLDEN is set in a test run; re-baseline only with node scripts/update-as-wire-golden.mjs (unset it to run the test)';

test('AS wire writer emits the golden byte stream and valid CRCs', () => {
  assert.equal(process.env.UPDATE_GOLDEN, undefined, refusal);
  const actual = captureWireStream();
  assert.ok(existsSync(goldenPath), 'golden is missing: run node scripts/update-as-wire-golden.mjs');
  assert.deepEqual(actual, JSON.parse(readFileSync(goldenPath, 'utf8')));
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
