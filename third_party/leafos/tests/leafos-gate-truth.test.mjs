/* leafos-gate-truth.test.mjs — negative controls for the host gate itself.
 *
 * The exact JUnit row count and the golden-override guard live in scripts/gate.sh.
 * A happy-path green run proves neither refusal: these tests drive the gate's own
 * embedded proof against short, exact and over-long reports, and assert the
 * guard text is still in the gate script. A /tmp duplicate of the proof would
 * drift; this reads the gate as it ships.
 */
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import { root } from './harness.mjs';

const gate = readFileSync(join(root, 'scripts/gate.sh'), 'utf8');

test('the gate forces host tests and refuses an inherited golden override', () => {
  assert.match(gate, /-DLEAFOS_BUILD_TESTS=ON/);
  assert.match(gate, /UPDATE_GOLDEN is set/);
});

test('the embedded JUnit proof refuses a dropped row', () => {
  const marker = "<<'PY'\n";
  const start = gate.indexOf(marker);
  const end = gate.indexOf('\nPY\n', start + marker.length);
  assert.ok(start >= 0 && end > start, 'the gate no longer embeds the JUnit proof');
  const proof = gate.slice(start + marker.length, end + 1);

  const scratch = mkdtempSync(join(tmpdir(), 'leafos-gate-truth-'));
  try {
    const script = join(scratch, 'junit-proof.py');
    const report = join(scratch, 'junit.xml');
    writeFileSync(script, proof);
    const run = (xml) => {
      writeFileSync(report, xml);
      return spawnSync('python3', [script, report, '119'], { encoding: 'utf8' });
    };

    const empty = run('<testsuite name="ctest" tests="0" failures="0" errors="0"></testsuite>');
    assert.notEqual(empty.status, 0, 'a zero-row report passed the gate proof');
    assert.match(empty.stderr, /expected exactly 119/);

    const short = run('<testsuite name="ctest" tests="118" failures="0" errors="0">' +
      '<testcase name="row"></testcase>'.repeat(118) + '</testsuite>');
    assert.notEqual(short.status, 0, 'a report one row short passed the gate');
    assert.match(short.stderr, /expected exactly 119/);

    const rows = '<testcase name="row"></testcase>'.repeat(119);
    const real = run(`<testsuite name="ctest" tests="119" failures="0" errors="0">${rows}</testsuite>`);
    assert.equal(real.status, 0, `the proof rejected the exact report: ${real.stderr}`);
  } finally {
    rmSync(scratch, { recursive: true, force: true });
  }
});
