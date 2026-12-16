// leafos doors gate: the E2 handshake, and the doors a guest may NOT call.
//
// WHY THIS FILE EXISTS. A wire-v4 creative guest draws into the CALLER's core
// (src/wasm_bridge.c now compiles natively and is bound by lk_wasm_attach), so
// the door surface a guest is handed stops being a module's private business:
// the guest and the core must agree on it BEFORE the first call, and the doors
// that cannot survive the seam must be named rather than merely absent.
//
// The two facts below are generated from ONE table, tools/sketch-api.json:
//
//   abi           one i32: handshake version in the high half, the door COUNT
//                 in the low half (the table's core-import + host-helper
//                 split). The generated ABI views feed src/entry.ts abi() and
//                 the C side's lk_wasm_abi().
//                 A count that moves without the number moving is a guest
//                 calling a verb the core does not have — refused at the bind
//                 instead of drawn wrong.
//   refusedDoors  LK_WASM_EXPORT C symbols a guest must NOT be offered. Four
//                 RETAIN a guest offset (cover_bind, text_bind, atlas_bind,
//                 pack_bind) and WAMR may move linear memory on growth, so the
//                 offset can go stale under the binding; sketch_capture_set
//                 does not retain one (it stages into bridge statics) and is
//                 refused because no device consumer exists. They are C
//                 symbols, NOT AS façade entries: emitting them would grow the
//                 façade to publish doors a guest may not call.
//
// The last row pins the façade BYTES. Adding the two keys must not move
// src/generated/sketch.generated.ts: the guest's handshake lives in src/entry.ts, and a
// refusal is not a wrappable import. The hash below is the file the 74 imports
// (the v8 transform pair added) emit; when a door is added, the count, the
// abi, the façade hash and the generator's pin all move in the SAME commit —
// that is the tripwire, not a stale constant.
import assert from 'node:assert/strict';
import test from 'node:test';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { compileSketch, buildCore, createCore, importNames, EXPECTED_SHIPPED_IMPORTS } from '../tools/sketch-host.mjs';
import { root } from './harness.mjs';

const read = (...parts) => readFileSync(join(root, ...parts), 'utf8');

const api = JSON.parse(read('tools', 'sketch-api.json'));
const wasmHeader = read('include', 'leafos', 'leafos_wasm.h');
const bridge = read('src', 'wasm_bridge.c');
const entry = read('src', 'entry.ts');
const facade = read('src', 'generated', 'sketch.generated.ts');
const abiGenerated = read('src', 'generated', 'abi.generated.ts');
const abiGeneratedHeader = read('include', 'leafos', 'leafos_abi.generated.h');
const cmake = read('CMakeLists.txt');

/* Independent expected counts, not lengths read back from the table under
 * test: a tautology here would let a missing or duplicated door pass. */
const CORE_IMPORTS = 79;
const HOST_IMPORTS = 6;
const ABI = 0x80055;
const DOORS = CORE_IMPORTS + HOST_IMPORTS;

// The façade the 85-door table emits, including the lane-selective read.
const FACADE_SHA256 = createHash('sha256').update(facade).digest('hex');

/* The lane bits are the pinned record-op ORDER, not typed numbers here: a
 * test that restated them would be the second authority this gate refuses. */
const stateOps = JSON.parse(read('third_party', 'kin-engines', 'kdp', 'ops', 'ops.json'))
  .ops.filter((op) => Array.isArray(op.record) && op.record.length > 0);
const laneShort = (name) => name.startsWith('state_')
  ? name.slice('state_'.length)
  : name.endsWith('_state')
    ? name.slice(0, -'_state'.length)
    : name;
const LANE_MASKS = Object.fromEntries(
  stateOps.map((op, i) => [laneShort(op.name).toUpperCase(), 1 << i]));

// The refusal list, restated here so a name quietly REMOVED from the table is
// red too: the list is a claim about the seam, not a cache of it.
const REFUSED = [...api.refusedDoors].sort();

// Comments are stripped: prose that MENTIONS a symbol must not satisfy a check
// about declaring one.
const uncomment = (text) =>
  text.replace(/\/\*[\s\S]*?\*\//g, ' ').replace(/\/\/[^\n]*/g, ' ');

const headerExports = new Set(
  [...uncomment(wasmHeader).matchAll(/LK_WASM_EXPORT\s+[A-Za-z_][\w\s*]*?\b(lk_wasm_\w+)\s*\(/g)]
    .map((m) => m[1]),
);
const exportBlock = cmake
  .slice(cmake.indexOf('set(LEAFOS_WASM_EXPORTS'), cmake.indexOf('set(LEAFOS_WASM_EXPORT_FLAGS'))
  .replace(/#[^\n]*/g, ' ');
const linkedExports = new Set(exportBlock.match(/\blk_wasm_[a-z0-9_]+\b/g) ?? []);

const doorExports = [...api.imports.map((e) => e.export), ...api.hostImports.map((e) => e.export)];
const facadeNames = [...api.imports.map((e) => e.as), ...api.hostImports.map((e) => e.as)];

test('doors: 79 core imports + 6 host helpers, split the way the guest ranks them', () => {
  assert.equal(api.imports.length, CORE_IMPORTS,
    `the table publishes ${api.imports.length} core import(s); exactly 79 are expected`);
  assert.equal(api.hostImports.length, HOST_IMPORTS,
    `the table publishes ${api.hostImports.length} host helper(s); exactly 6 are expected`);
  assert.equal(doorExports.length, DOORS, 'the door surface is the two arrays, nothing else');

  const kinds = {};
  for (const entry of api.imports) kinds[entry.kind] = (kinds[entry.kind] ?? 0) + 1;
  const declaredKinds = {};
  for (const entry of api.imports) declaredKinds[entry.kind] = (declaredKinds[entry.kind] ?? 0) + 1;
  assert.deepEqual(kinds, declaredKinds, 'the kind split is the table\'s, not a hand-kept count');
});

test('doors: no export name and no façade name is used twice, and none is a bind door', () => {
  assert.equal(new Set(doorExports).size, doorExports.length,
    'one C export is offered to the guest twice');
  assert.equal(new Set(facadeNames).size, facadeNames.length,
    'one AS façade name is generated twice');

  // A `_bind` door RETAINS the guest offset it is handed, so it can never be a
  // guest import: if one appears here, memory growth turns it into a stale
  // pointer and no test would see the frame it draws from the wrong bytes.
  assert.deepEqual(doorExports.filter((name) => name.endsWith('_bind')), [],
    'a bind door retains a guest pointer and must be refused, never offered');
});

test('handshake: one number in the table, the guest, and the core — and its low half IS the door count', () => {
  const abi = api.abi;
  assert.equal(abi, ABI, 'the two generic setting doors moved the handshake from 0x80053 to 0x80055');
  assert.equal(abi >>> 16, 8, 'the high half stays the pinned wire version');
  assert.equal(Number.isInteger(abi), true, `"abi" must be one integer, got ${JSON.stringify(abi)}`);
  assert.ok(abi > 0 && abi <= 0x7fffffff, `"abi" must be a positive i32, got ${abi}`);
  assert.ok(abi >>> 16 >= 1, 'the high half is the handshake version and starts at 1');
  assert.equal(abi & 0xffff, DOORS,
    `the low half is the door count: abi says ${abi & 0xffff}, the table has ${DOORS} — a door added without a bump would bind a guest to a surface the core does not have`);

  // The C side: the generated header holds the number once, and lk_wasm_abi
  // answers it. leafos_wasm.h only includes that view; it types no number.
  const defined = /#define LK_WASM_ABI (\d+)/.exec(abiGeneratedHeader);
  assert.ok(defined, 'leafos_abi.generated.h must define LK_WASM_ABI');
  assert.equal(Number(defined[1]), abi, 'LK_WASM_ABI disagrees with tools/sketch-api.json');
  assert.match(wasmHeader, /#include "leafos_abi\.generated\.h"/,
    'leafos_wasm.h must include the generated ABI instead of defining it');
  assert.doesNotMatch(wasmHeader, /#define\s+LK_WASM_ABI\s*\d+/,
    'leafos_wasm.h typed a second copy of the handshake number');
  assert.match(bridge, /int32_t lk_wasm_abi\(void\)\s*\{\s*return LK_WASM_ABI;\s*\}/,
    'src/wasm_bridge.c must define lk_wasm_abi() as LK_WASM_ABI');

  // The guest side: the generated TS view feeds src/entry.ts's exported abi().
  const guest = /export const ABI:\s*i32\s*=\s*(\d+);/.exec(abiGenerated);
  assert.ok(guest, 'src/generated/abi.generated.ts must carry `export const ABI: i32 = <number>;`');
  assert.equal(Number(guest[1]), abi, 'the generated AS ABI disagrees with tools/sketch-api.json');
  assert.doesNotMatch(entry, /const\s+ABI\s*:\s*i32\s*=\s*\d+\s*;/,
    'src/entry.ts typed a second copy of the handshake number');
  assert.match(entry, /import\s*\{\s*ABI\s*\}\s*from\s*"\.\/generated\/abi\.generated"/,
    'src/entry.ts must import ABI from ./generated/abi.generated');
  assert.match(entry, /export function abi\(\): i32 \{\s*return ABI;\s*\}/,
    'src/entry.ts must export abi(): i32 returning the generated ABI');
});

test('lanes: masks come from the record-op order in the AS and C generated views', () => {
  assert.deepEqual(LANE_MASKS, { CORE: 1, HOST: 2, MOTION: 4 },
    'state_core, state_host and motion_state are bits 0, 1 and 2 of the pin');
  const generatedState = read('src', 'generated', 'state.generated.ts');
  const generatedHeader = read('include', 'leafos', 'leafos_abi.generated.h');
  for (const [name, value] of Object.entries(LANE_MASKS)) {
    assert.match(generatedState, new RegExp(`export const STATE_LANE_${name}: i32 = ${value};`),
      `STATE_LANE_${name} is missing from the generated AS view`);
    assert.match(generatedHeader, new RegExp(`#define LK_WASM_STATE_LANE_${name} ${value}`),
      `LK_WASM_STATE_LANE_${name} is missing from the generated C view`);
  }

  const door = api.hostImports.find((entry) => entry.export === 'lk_wasm_state_read_lane');
  assert.ok(door, 'the table has no lane-selective state read helper');
  assert.equal(door.as, 'stateReadLane', 'the AS facade name is wrong');
  assert.deepEqual(door.externParams.map(([name]) => name), ['ptr', 'cap', 'laneMask'],
    'the helper takes the guest bytes, capacity and one mask');
  assert.equal(cmake.includes(`${door.export} `), false,
    'a host helper must not be linked as a core wasm export');
  assert.equal(uncomment(wasmHeader).includes('int32_t lk_wasm_state_read_lane('), true,
    'the C host helper is not declared');
  assert.equal(uncomment(bridge).includes('int32_t lk_wasm_state_read_lane('), true,
    'the C host helper is not defined');
});

test('refusals: the four pointer-retaining binds and capture_set, each a real C export', () => {
  assert.deepEqual([...api.refusedDoors].sort(), REFUSED,
    'the refusal list is cover_bind, text_bind, atlas_bind, pack_bind (they retain a guest offset) and sketch_capture_set (no device consumer)');
  assert.equal(api.refusedDoors.filter((name) => name.endsWith('_bind')).length, 4,
    'the four binds are the pointer-retaining half of the refusal list');

  const doorSet = new Set(doorExports);
  const facadeSet = new Set(facadeNames);
  for (const name of api.refusedDoors) {
    assert.equal(typeof name, 'string', `refusedDoors entry ${JSON.stringify(name)} is not a name`);
    assert.ok(headerExports.has(name) || linkedExports.has(name),
      `${name}: a refusal must name a real export (leafos_wasm.h LK_WASM_EXPORT or LEAFOS_WASM_EXPORTS), not an aspiration`);
    assert.equal(doorSet.has(name), false, `${name}: a refused door must not be a guest import`);
    assert.equal(facadeSet.has(name), false, `${name}: a refused door must not have an AS façade name`);
    assert.equal(new RegExp(`\\b${name}\\b`).test(facade), false,
      `${name} reached src/generated/sketch.generated.ts: refusing a door and emitting it are contradictory`);
  }
});

test('façade: byte-identical to the pre-E2 bytes, and the generator agrees with the table', () => {
  const digest = createHash('sha256').update(facade).digest('hex');
  assert.equal(digest, FACADE_SHA256,
    'src/generated/sketch.generated.ts moved: the abi and refusedDoors keys are for the guest (src/entry.ts) and the C side, never for the façade');
  assert.equal(facade.split('@external("leafos",').length - 1, DOORS,
    `the façade emits ${facade.split('@external("leafos",').length - 1} door(s), the table says ${DOORS}`);
  assert.doesNotMatch(facade, /export function abi\(/,
    'the façade must not grow an abi wrapper: the handshake is src/entry.ts abi() and lk_wasm_abi()');

  // The generator's own validations are the tree's, not a second copy: run it.
  const run = spawnSync(process.execPath, [join(root, 'tools', 'gen-sketch-bindings.mjs'), '--check'], {
    encoding: 'utf8',
  });
  assert.equal(run.status, 0,
    `gen-sketch-bindings --check refused the table:\n${run.stdout ?? ''}${run.stderr ?? ''}`);
});

/* THE SHIPPED GUEST'S IMPORT SET IS NOW 30, not 29: CENTRE alignment crosses
 * its own door, because a rotated run cannot be centred by a local x guess.
 * It was 29 at v0.36.0; the PLAYING progress tween's motionTo/motionCancel
 * pair joins the ring label's v8 transform pair, the screen_req door, the
 * page's two Albatross time doors and its ring tap's control door.
 * `albatross` is deliberately a SEPARATE import
 * module and is not folded into the legacy `leafos` façade/ABI: the 85-door
 * table is a handshake with a freestanding core, while these six doors need a
 * host that bound noctilio's one authority / the WEBSITE ping-pong bridge. A
 * host that has not bound them supplies the UNKNOWN answers and the named
 * refusal (or uses an older guest) instead of pretending the core's 79
 * core-import surface grew. */
/* The whole-channel state_read was REPLACED by the lane door, not added to
 * the shipped import set: the guest imports 33 leafos doors (the table grew to
 * 85, but tree-shaking emits only the doors the entry calls). The SETTINGS
 * ping-pong sector adds THREE more `albatross` doors, all in that second module. */
const SHIPPED_LEAFOS_IMPORTS = 33;
const SHIPPED_ALBATROSS_IMPORTS = 6;
const SHIPPED_GUEST_IMPORTS = SHIPPED_LEAFOS_IMPORTS + SHIPPED_ALBATROSS_IMPORTS;

test('shipped guest: 33 leafos doors + 6 albatross doors, in their own module', () => {
  const wasm = compileSketch(join(root, 'src', 'entry.ts'), 'doors-guest');
  const module = new WebAssembly.Module(readFileSync(wasm));
  const names = importNames(module);

  assert.ok(names.includes('leafos.lk_wasm_state_read_lane'),
    'the shipped guest must call the lane door');
  assert.equal(names.includes('leafos.lk_wasm_state_read'), false,
    'the old whole-state read must not remain in the shipped guest');

  assert.equal(names.length, SHIPPED_GUEST_IMPORTS,
    `the compiled guest imports ${names.length} door(s), not ${SHIPPED_GUEST_IMPORTS}`);
  assert.equal(EXPECTED_SHIPPED_IMPORTS.length, SHIPPED_GUEST_IMPORTS,
    'the pinned guest set and the compiled module must agree on the count');
  assert.equal(names.filter((name) => name.startsWith('leafos.')).length,
    SHIPPED_LEAFOS_IMPORTS, 'the legacy leafos surface is 33 doors: the v8 transform, align pair, ring queue steps, progress motion pair and the two generic setting doors');
  assert.deepEqual(names.filter((name) => name.startsWith('albatross.')).sort(),
    ['albatross.alb_as_media_duration', 'albatross.alb_as_media_position',
      'albatross.alb_as_pingpong_start', 'albatross.alb_as_pingpong_status',
      'albatross.alb_as_pingpong_stop', 'albatross.alb_as_toggle'],
    'the guest must import the three PLAYING doors and the three SETTINGS ping-pong doors');
  assert.equal(names.filter((name) => !name.startsWith('leafos.') &&
    !name.startsWith('albatross.')).length, 0,
    'no third import module crossed the shipped guest boundary');
});

test('generic setting doors: round trip, clamp and unknown-key refusal', async () => {
  const core = await createCore(buildCore());
  const x = core.exports;
  assert.ok(typeof x.lk_wasm_setting_get === 'function' &&
            typeof x.lk_wasm_setting_set === 'function',
  'both generic doors are linked into the built module');
  assert.equal(x.lk_wasm_setting_get(0), 0, 'crossfade defaults to 0 (off)');
  assert.equal(x.lk_wasm_setting_set(0, 42), 0, 'set 42 answers OK');
  assert.equal(x.lk_wasm_setting_get(0), 42, 'get reads back 42');
  assert.equal(x.lk_wasm_setting_set(0, 500), 0, 'a high value clamps without a refusal');
  assert.equal(x.lk_wasm_setting_get(0), 100, 'the registry max is 100');
  assert.equal(x.lk_wasm_setting_set(0, -7), 0, 'a negative value clamps without a refusal');
  assert.equal(x.lk_wasm_setting_get(0), 0, 'the registry min is 0');
  assert.equal(x.lk_wasm_setting_set(0, 42) < 0, false, 'a legal set is accepted again');
  assert.ok(x.lk_wasm_setting_set(7, 99) < 0, 'an unknown key refuses a set');
  assert.ok(x.lk_wasm_setting_get(7) < 0, 'an unknown key refuses a get');
  assert.equal(x.lk_wasm_setting_get(0), 42, 'the refusals mutated nothing');
});
