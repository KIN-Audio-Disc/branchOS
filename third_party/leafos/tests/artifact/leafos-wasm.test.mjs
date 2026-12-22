// tests/artifact/leafos-wasm.test.mjs — the published artefact's contract.
//
// Two checks, neither about the picture:
//
//   1. provenance — the committed dist/leafos-core.wasm must be EXACTLY the
//      bytes its derived pin manifest claims (digest, size, export surface);
//   2. zero imports — the WAMR host supplies nothing, so a libm/allocator
//      import is a design change, not a build fix.
//
// This used to compare the committed bytes with a fresh build of the product C
// sources. Those sources are leaving this repo, so a local rebuild is no longer
// an authority: the pin manifest is derived from the shipped bytes by
// scripts/publish-pin.mjs in the release workflow, and a stale manifest is the
// drift this lane now catches. The release workflow still rebuilds and pins in
// one commit before it runs any proof; this lane runs on path-filtered pushes.
import assert from 'node:assert/strict';
import test from 'node:test';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('../..', import.meta.url));
const committedWasm = join(root, 'dist', 'leafos-core.wasm');
const pinPath = join(root, 'dist', 'leafos-core.pin.json');

const exportsOf = (p) =>
  WebAssembly.Module.exports(new WebAssembly.Module(readFileSync(p)))
    .map((e) => e.name)
    .sort();

test('the published module has ZERO imports (freestanding WAMR host)', () => {
  const mod = new WebAssembly.Module(readFileSync(committedWasm));
  assert.deepEqual(
    WebAssembly.Module.imports(mod),
    [],
    `the published wasm imports ${JSON.stringify(WebAssembly.Module.imports(mod))} — the WAMR host supplies nothing; a new import is a design change`
  );
});

test('committed artefact matches its derived pin (byte-drift gate)', () => {
  const pin = JSON.parse(readFileSync(pinPath, 'utf8'));
  const bytes = readFileSync(committedWasm);
  const digest = createHash('sha256').update(bytes).digest('hex');
  assert.equal(digest, pin.wasmSha256,
    'the committed wasm is not the artefact the pin describes — re-run the release pin, never hand-edit it');
  assert.equal(bytes.length, pin.wasmBytes,
    'the committed byte count drifted from the pin');
  assert.deepEqual(exportsOf(committedWasm), [...pin.exports].sort(),
    'the published ABI surface drifted from the one the pin describes');
  console.log(`WASM_PIN tag=${pin.tag} bytes=${bytes.length} sha256=${digest.slice(0, 16)}… exports=${pin.exports.length}`);
});
