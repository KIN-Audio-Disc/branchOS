// leafos-albatross-binding.test.mjs — the host binding proof for Albatross.
//
// One authority, one projection. The OLD row compiled a C harness against
// libleafos_core.a plus noctilio's transport.c and checked that a loaded key
// and time reached leafOS through the one transport authority. The additive
// ms→s door was exercised by a second compiled C probe linked to that archive.
//
// The C core is going away; the published wasm IS the authority the consumer
// pins. This row calls the same vectors on the pinned bytes and checks the
// projection on the Guest side: the six `albatross.*` doors are guest-only
// imports, the AS surface declares every one, and the shipped guest imports
// exactly the six. No C source, no scratch archive, no second arithmetic.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import {
  API, compileSketch, createCore, importNames, EXPECTED_SHIPPED_IMPORTS
} from '../tools/sketch-host.mjs';
import { root } from './harness.mjs';

test('the published core projects a loaded key and time through the one ms→s door', async () => {
  const core = await createCore();
  const e = core.exports;
  const cases = [
    ['alb door 65000 -> 65', e.lk_wasm_alb_ms_to_s(65000), 65],
    ['alb door -1 -> -1', e.lk_wasm_alb_ms_to_s(-1), -1],
    ['alb door 0 -> 0', e.lk_wasm_alb_ms_to_s(0), 0],
    ['alb door at INT32_MAX forwards', e.lk_wasm_alb_ms_to_s(0x7fffffff),
      Math.trunc(0x7fffffff / 1000)],
  ];
  for (const [name, got, want] of cases) {
    assert.equal(got, want, `CHECK FAILED ${name}: got ${got}, want ${want}`);
    console.log(`CASE ${name}`);
  }
  /* The pair the door feeds is owned by the core: an UNKNOWN duration (-1)
   * stays -1 on the readback, never a measured 0:00. */
  e.lk_wasm_media_set(-1, 0);
  assert.equal(e.lk_wasm_media_duration(), -1, 'UNKNOWN duration is not coerced to 0 s');
  assert.equal(e.lk_wasm_media_position(), 0, 'the position is the element\'s own number');
  e.lk_wasm_media_set(e.lk_wasm_alb_ms_to_s(65000), e.lk_wasm_alb_ms_to_s(2000));
  assert.equal(e.lk_wasm_media_duration(), 65, 'a measured duration reaches the core');
  assert.equal(e.lk_wasm_media_position(), 2, 'a measured position reaches the core');
  assert.equal(API.imports.some((row) => row.export === 'lk_wasm_alb_ms_to_s'), false,
    'the additive core door is not a guest handshake door');
  console.log(`ALBATROSS_BINDING ${cases.length} vectors, published core, no C harness`);
});

test('one AS surface names the six host doors, and the shipped guest imports them', async () => {
  const source = readFileSync(join(root, 'src', 'albatross.ts'), 'utf8');
  const expected = ['load', 'media_duration', 'media_position', 'toggle',
    'current_audio', 'record_ordinal', 'resume'];
  for (const name of expected) {
    assert.match(source, new RegExp(`@external\\(\"albatross\", \"alb_as_${name}\"\\)`),
      `src/albatross.ts must hand-declare alb_as_${name}`);
  }
  assert.equal([...API.imports, ...API.hostImports]
    .filter((entry) => entry.export.startsWith('alb_as_')).length, 0,
  'an Albatross door is a guest import, never a leafos door');

  const module = new WebAssembly.Module(readFileSync(
    compileSketch(join(root, 'src', 'entry.ts'), 'albatross-binding-guest')));
  const imported = importNames(module).filter((name) => name.startsWith('albatross.'));
  /* PLAYING binds three doors; SETTINGS binds the ping-pong three. The
   * remaining four are the caller surface's, proved by the fixture sketch. */
  const shipped = new Set(EXPECTED_SHIPPED_IMPORTS.filter((n) => n.startsWith('albatross.')));
  assert.deepEqual(imported, [...shipped].sort(),
    'the shipped guest must import exactly the host-bound Albatross doors');
  assert.equal(imported.length, 6, 'the six host doors are the whole Albatross boundary');
  console.log(`ALBATROSS_SURFACE ${expected.length} declared, ${imported.length} shipped imports`);
});
