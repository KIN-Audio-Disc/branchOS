// The runner stdout baseline is a DECISION, not a refreshed number.
//
// The committed before/after fixtures are byte-identical: the runner's
// measured scenes do not bind the migrated art, so the three blit migrations
// do not change a single printed field. A direct c_point loop never counted
// an op per pixel (c_plot only updates dirty/touched state), and the wire
// paths are proven by the art-bound pixel gates plus gyrfalcon's own parity
// test — not by a fictional gfx_ops delta here.
//
// This row pins the current fixture's sha256 (so a silent re-baseline is red),
// runs the native runner, checks its bytes against that fixture, and requires
// both committed fixtures to agree field by field. A future change that binds
// art in a measured scene WILL move gfx_ops; that must be a new, explicit
// baseline decision, never a silent pass.
import assert from 'node:assert/strict';
import test from 'node:test';
import { createHash } from 'node:crypto';
import { readFileSync, existsSync } from 'node:fs';
import { spawnSync } from 'node:child_process';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
const BEFORE = 'tests/fixtures/leafos-runner-before.stdout';
const AFTER = 'tests/fixtures/leafos-runner-all.stdout';
const BEFORE_SHA = '56755ca4deb3f87858541200a2c4cc430064c2370d9ff950645ab5b457c8cb3e';
const AFTER_SHA = '56755ca4deb3f87858541200a2c4cc430064c2370d9ff950645ab5b457c8cb3e';

function sha256(bytes) {
  return createHash('sha256').update(bytes).digest('hex');
}

function fixture(rel, expected) {
  let bytes;
  try {
    bytes = readFileSync(join(root, rel));
  } catch (e) {
    throw new Error(`${rel} is missing from ${root} (${e.code ?? e.message}); commit the fixture with this test`);
  }
  assert.equal(sha256(bytes), expected,
    `${rel} no longer hashes to ${expected} (got ${sha256(bytes)}). A new stdout needs an owner-consented re-baseline: update the pin here in the SAME change that replaces the fixture.`);
  return bytes.toString('utf8');
}

// Split one stdout line into its label and its key=value fields. Unlabelled
// tokens (none in the shipped runner, but a new CHECK line may carry one) are
// kept under an ordinal key so an added or removed word is a visible change.
function parseLine(line) {
  const parts = line.trim().split(/\s+/);
  const fields = new Map();
  let ordinal = 0;
  for (let i = 1; i < parts.length; i++) {
    const eq = parts[i].indexOf('=');
    const key = eq < 0 ? `#${ordinal++}` : parts[i].slice(0, eq);
    const value = eq < 0 ? parts[i] : parts[i].slice(eq + 1);
    assert.ok(!fields.has(key), `duplicate field ${key} in line: ${line}`);
    fields.set(key, value);
  }
  return { label: parts[0] ?? '', fields, raw: line };
}

function lines(text) {
  return text.split('\n').filter((l) => l.length > 0).map(parseLine);
}

test('both runner fixtures are the bytes this row pins', () => {
  fixture(BEFORE, BEFORE_SHA);
  fixture(AFTER, AFTER_SHA);
});

test('the native runner reproduces the new fixture byte for byte', () => {
  const exe = join(root, 'build', 'leafos-core-tests');
  assert.ok(existsSync(exe),
    `${exe} is missing; run: cmake --build build --clean-first -j8 (in ${root})`);
  const r = spawnSync(exe, [], { cwd: root, encoding: 'utf8', maxBuffer: 8 * 1024 * 1024 });
  assert.equal(r.error, undefined, `cannot run ${exe}: ${r.error?.message ?? ''}`);
  // 1 is the ten known design-mode failures the /tmp gate expects, not a crash.
  assert.equal(r.status, 1, `runner exit changed: expected 1, got ${r.status}`);
  assert.equal(r.stdout, fixture(AFTER, AFTER_SHA),
    'the runner stdout no longer matches the pinned new fixture');
});

test('the before and after fixtures agree in every field', () => {
  const before = lines(fixture(BEFORE, BEFORE_SHA));
  const after = lines(fixture(AFTER, AFTER_SHA));
  assert.equal(after.length, before.length,
    `line count moved: ${before.length} -> ${after.length}; a failure line or count changed`);
  for (let i = 0; i < before.length; i++) {
    const a = before[i];
    const b = after[i];
    assert.equal(b.raw, a.raw,
      `line ${i + 1} (${a.label}) changed: ${a.raw} -> ${b.raw}. ` +
      'A new stdout shape is a re-baseline decision, not a silent pass.');
  }
});
