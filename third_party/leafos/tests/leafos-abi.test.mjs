// leafos ABI-surface gate — toolchain-free, C-free, still dead-strip-loud.
//
// The hole this closes: a door can disappear from the published wasm while
// the AS guest still imports it, and every frame-parity proof still passes.
// The OLD row parsed LK_WASM_EXPORT declarations, CMake's link list and the
// C bridge to catch that. Those files are the product C lane being retired;
// the surface they protected lives in tools/sketch-api.json (the door table),
// src/generated/abi.generated.ts (the handshake) and the published wasm.
// This row compares those three in both directions and proves the host-only
// helpers are bound by Node, not by a C export.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { root } from './harness.mjs';
import {
  API, compileSketch, createCore, instantiateSketch, withStateLanes,
  importNames, EXPECTED_SHIPPED_IMPORTS, AUTHORED_BYTES, AUTHORED_REFUSALS,
  RECORDS
} from '../tools/sketch-host.mjs';

const committedWasm = join(root, 'dist', 'leafos-core.wasm');
const MIN_PLAUSIBLE_SYMBOLS = 20;

function moduleExports() {
  const mod = new WebAssembly.Module(readFileSync(committedWasm));
  return new Set(WebAssembly.Module.exports(mod).map((e) => e.name).sort());
}
function generatedAbi() {
  const src = readFileSync(join(root, 'src', 'generated', 'abi.generated.ts'), 'utf8');
  const m = /export const ABI: i32 = (\d+);/.exec(src);
  assert.ok(m, 'src/generated/abi.generated.ts has no generated ABI handshake');
  return Number(m[1]);
}
let guestPromise;
const shippedImports = () => (guestPromise ??= (async () => {
  const wasm = compileSketch(join(root, 'src', 'entry.ts'), 'abi-guest');
  return new Set(importNames(new WebAssembly.Module(readFileSync(wasm))));
})());

test('ABI surface: every core door is published, every host helper is host-side, none is lost', async () => {
  const exported = moduleExports();
  assert.ok(exported.size > MIN_PLAUSIBLE_SYMBOLS,
    `committed module parse found only ${exported.size} exports — the parser is broken`);
  const missing = API.imports.filter((e) => !exported.has(e.export)).map((e) => e.export);
  assert.deepEqual(missing, [],
    `${missing.length} core door(s) in the table are absent from the published wasm: ${missing.join(', ')}`);
  const hostInCore = API.hostImports.filter((e) => exported.has(e.export)).map((e) => e.export);
  assert.deepEqual(hostInCore, [],
    `host helpers must not be core exports: ${hostInCore.join(', ')}`);
  /* The handshake is DERIVED from the table: high half is the wire version,
   * low half the door count (core imports + host helpers). A door added in one
   * place and not the other is a red, not a mismatch a consumer discovers. */
  const wireVersion = 8;
  assert.equal(API.abi, (wireVersion << 16) | (API.imports.length + API.hostImports.length),
    'the ABI handshake does not match the door table it describes');
  assert.equal(generatedAbi(), API.abi,
    'the generated AS handshake does not match the door table');
  /* The guest's real import set is the other half: a door in the table that
   * the shipped module never calls is fine (older guests), but a door the
   * guest DOES call must be in the table and, for core doors, in the wasm. */
  const guest = await shippedImports();
  const unmapped = [...guest].filter((name) =>
    !API.imports.some((e) => `leafos.${e.export}` === name) &&
    !API.hostImports.some((e) => `leafos.${e.export}` === name) &&
    !name.startsWith('albatross.'));
  assert.deepEqual(unmapped, [], `the guest imports doors absent from the table: ${unmapped.join(', ')}`);
  assert.deepEqual([...guest].sort(), [...EXPECTED_SHIPPED_IMPORTS],
    'the shipped guest import set drifted from the one the host binds');
  console.log(`ABI_SURFACE published=${exported.size} core_doors=${API.imports.length} ` +
              `host_helpers=${API.hostImports.length} guest_imports=${guest.size}`);
});

test('Albatross ms→s door: a host-callable additive core export, never a guest door', () => {
  const door = 'lk_wasm_alb_ms_to_s';
  assert.equal(moduleExports().has(door), true,
    'the published core must carry the host-only ms-to-s door');
  for (const [kind, list] of [['imports', API.imports], ['hostImports', API.hostImports],
    ['refusedDoors', API.refusedDoors]]) {
    assert.equal(list.includes(door) || list.some((e) => e.export === door), false,
      `${door} must not become a ${kind}: it is a host-callable core export`);
  }
  assert.equal([...EXPECTED_SHIPPED_IMPORTS].some((n) => n.endsWith(`.${door}`)), false,
    'the additive core export is not a guest import');
  assert.equal(generatedAbi(), API.abi, 'the handshake moved without the door table');
});

test('lane-read host helper: declared once, bound in the host, never a core export', async () => {
  const door = API.hostImports.find((e) => e.export === 'lk_wasm_state_read_lane');
  assert.ok(door, 'the door table has no lane helper');
  assert.equal(door.as, 'stateReadLane');
  assert.equal(API.imports.some((e) => e.export === 'lk_wasm_state_read_lane'), false,
    'the helper is not a core import');
  assert.equal(moduleExports().has('lk_wasm_state_read_lane'), false,
    'a host helper must not become a core wasm export');
  const facade = readFileSync(join(root, 'src', 'generated', 'sketch.generated.ts'), 'utf8');
  assert.match(facade,
    /declare function raw_stateReadLane\(ptr: i32, cap: i32, laneMask: i32\): i32;/,
    'the generated façade does not emit the three-argument import');
  assert.equal((await shippedImports()).has('leafos.lk_wasm_state_read_lane'), true,
    'the shipped guest must actually import the lane helper the host binds');
  assert.equal(generatedAbi(), API.abi, 'the handshake moved without the door table');
});

test('authored-world host helper: verbatim publish, named refusals, no core export', async () => {
  const door = API.hostImports.find((e) => e.export === 'lk_wasm_world_authored');
  assert.ok(door, 'the door table has no authored-world publish helper');
  assert.equal(door.as, 'worldAuthored', 'the AS façade name is wrong');
  assert.equal(API.imports.some((e) => e.export === 'lk_wasm_world_authored'), false,
    'the authored-world door is guest→host, not a core import');
  assert.deepEqual(door.externParams.map(([name, type]) => [name, type]),
    [['ptr', 'i32'], ['len', 'i32'], ['present', 'i32']],
    'the door carries exactly the guest bytes, their length and the named presence flag');
  assert.deepEqual(door.publicParams, door.externParams,
    'the public wrapper forwards ptr, len and present unchanged');
  assert.equal(door.call, 'ptr, len, present', 'the wrapper must not re-encode anything');
  const facade = readFileSync(join(root, 'src', 'generated', 'sketch.generated.ts'), 'utf8');
  assert.match(facade,
    /declare function raw_worldAuthored\(ptr: i32, len: i32, present: i32\): i32;/,
    'the generated façade emits the three-argument publish door');
  assert.equal((await shippedImports()).has('leafos.lk_wasm_world_authored'), true,
    'the shipped guest must actually import the publish door the host binds');
  assert.equal(moduleExports().has('lk_wasm_world_authored'), false,
    'the authored-world door is host-provided, not a core export');
  assert.equal(generatedAbi(), API.abi, 'the handshake moved without the door table');
  assert.equal(API.hostImports.length, 7, 'the host half grew by exactly one door');

  /* The cap and the refusals are the HOST's contract now: the cap must cover
   * the pin's whole record + CRC, and a bad publish must be refused by name
   * without replacing the last honest bytes. */
  const AUTHORED_HOST = [
    'media_status', 'media_release_id', 'media_track_no', 'queue_index',
    'queue_count', 'queue_repeat', 'queue_context', 'media_refusal'
  ];
  const record = RECORDS.state_core.reduce((n, f) => n + 2 + f.width, 0) +
    RECORDS.state_host.filter((f) => AUTHORED_HOST.includes(f.name))
      .reduce((n, f) => n + 2 + f.width, 0) + 4;
  assert.ok(AUTHORED_BYTES >= record,
    `the host cap ${AUTHORED_BYTES} B no longer covers the pinned record ${record} B`);
  assert.deepEqual([...new Set(Object.values(AUTHORED_REFUSALS))].sort((a, b) => a - b),
    [-4, -1, -2, -3].sort((a, b) => a - b), 'the named refusals must stay distinct');

  const module = new WebAssembly.Module(readFileSync(
    compileSketch(join(root, 'src', 'entry.ts'), 'abi-authored')));
  const core = await createCore();
  const withLanes = withStateLanes(core, { coreFields: { screen: 3, nav_seq: 1 } });
  const sketch = await instantiateSketch(module, withLanes);
  assert.ok(sketch.exports.present(0) > 0, 'the guest published one authored record');
  const publish = sketch.host.lk_wasm_world_authored;
  const before = publish.published;
  assert.ok(before && before.bytes.length === record, 'the publish carried the pinned record');
  assert.equal(publish(0, 0, 2), AUTHORED_REFUSALS.present, 'a bad present flag is refused by name');
  assert.equal(publish(0, AUTHORED_BYTES + 1, 1), AUTHORED_REFUSALS.len,
    'an oversized length is refused by name');
  assert.equal(publish(0x7fffffff, 1, 1), AUTHORED_REFUSALS.ptr,
    'an out-of-range pointer is refused by name');
  assert.equal(publish.published, before, 'a refusal must not replace the last published bytes');
});
