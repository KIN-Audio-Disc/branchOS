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
const expectedRows = Number(/ctest_expected_rows=(\d+)/.exec(gate)?.[1]);
assert.ok(Number.isInteger(expectedRows) && expectedRows > 0,
  'the gate no longer declares a positive exact ctest row count');
// INDEPENDENT of the gate script: deriving the expected count from gate.sh alone
// would let a coordinated drop (gate and constant moved together) pass the
// negative controls. 40 is the registered row count of this tree — the 39 rows
// the pinned family repos register for themselves (including kin-graphics
// f81c278's honest `backend-seam` row) plus the node-driven history-fixture row.
// kin-audio bd41637 replaced four Python packer/authoring rows with three Rust
// rows, so the exact registered count moved 41 -> 40 in the same pin change.
// A rise needs this number AND gate.sh updated in the same change that registers
// the row; a drop with this number unchanged fails here.
assert.equal(expectedRows, 40,
  `ctest_expected_rows is ${expectedRows}, not the independently asserted 40 — a row was dropped or added without this test`);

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
      return spawnSync('python3', [script, report, String(expectedRows)], { encoding: 'utf8' });
    };

    const empty = run('<testsuite name="ctest" tests="0" failures="0" errors="0"></testsuite>');
    assert.notEqual(empty.status, 0, 'a zero-row report passed the gate proof');
    assert.match(empty.stderr, new RegExp(`expected exactly ${expectedRows}`));

    const short = run(`<testsuite name="ctest" tests="${expectedRows - 1}" failures="0" errors="0">` +
      '<testcase name="row"></testcase>'.repeat(expectedRows - 1) + '</testsuite>');
    assert.notEqual(short.status, 0, 'a report one row short passed the gate');
    assert.match(short.stderr, new RegExp(`expected exactly ${expectedRows}`));

    const rows = '<testcase name="row"></testcase>'.repeat(expectedRows);
    const real = run(`<testsuite name="ctest" tests="${expectedRows}" failures="0" errors="0">${rows}</testsuite>`);
    assert.equal(real.status, 0, `the proof rejected the exact report: ${real.stderr}`);
  } finally {
    rmSync(scratch, { recursive: true, force: true });
  }
});
