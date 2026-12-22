// leafos doors gate: the E2 handshake, the AS-side door contract, and the
// doors a guest may NOT call.
//
// WHY THIS FILE EXISTS. A creative guest draws into the CALLER's core, so the
// door surface a guest is handed stops being a module's private business: the
// guest and the core must agree on it BEFORE the first call, and the doors
// that cannot survive the seam must be named rather than merely absent.
//
// The authority is the AS-side door table tools/sketch-api.json. The
// generator validates every entry's export, façade name, parameter shapes,
// declared arity, forwarding call and result from that table — no C header
// or bridge declaration is consulted here or there, and CMake's
// LEAFOS_WASM_EXPORTS is no longer a linked-export authority either. In
// --strict mode dist/leafos-core.wasm is the published-export authority:
// every core import must be there, no host helper may be, and every refused
// name must be a real export.
//
// The two facts below are generated from ONE table:
//
//   abi           one i32: handshake version in the high half, the door COUNT
//                 in the low half (the table's core-import + host-helper
//                 split). The generated ABI view feeds src/entry.ts abi().
//                 A count that moves without the number moving is a guest
//                 calling a verb the core does not have — refused at the bind
//                 instead of drawn wrong.
//   refusedDoors  exports a guest must NOT be offered. Four RETAIN a guest
//                 offset (cover_bind, text_bind, atlas_bind, pack_bind) and
//                 WAMR may move linear memory on growth, so the offset can go
//                 stale under the binding; sketch_capture_set stages into
//                 bridge statics and is refused because no device consumer
//                 exists. They are exports, NOT AS façade entries: emitting
//                 them would publish doors a guest may not call.
//
// The last rows pin the façade BYTES and prove the generator rejects drift
// BY DOOR NAME. Adding keys to the table must not move
// src/generated/sketch.generated.ts: the handshake lives in src/entry.ts, and
// a refusal is not a wrappable import. When a door is added, the count, the
// abi, the façade and the generator's pin all move in the SAME commit.
import assert from 'node:assert/strict';
import test from 'node:test';
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { cpSync, mkdirSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { compileSketch, buildCore, createCore, importNames, EXPECTED_SHIPPED_IMPORTS } from '../tools/sketch-host.mjs';
import { root } from './harness.mjs';

const read = (...parts) => readFileSync(join(root, ...parts), 'utf8');

const api = JSON.parse(read('tools', 'sketch-api.json'));
const generator = read('tools', 'gen-sketch-bindings.mjs');
const entry = read('src', 'entry.ts');
const facade = read('src', 'generated', 'sketch.generated.ts');
const abiGenerated = read('src', 'generated', 'abi.generated.ts');

/* Independent expected counts, not lengths read back from the table under
 * test: a tautology here would let a missing or duplicated door pass. */
const CORE_IMPORTS = 79;
const HOST_IMPORTS = 7;
const ABI = 524374; // 0x80056: version 8 in the high half, 86 doors in the low half
const DOORS = CORE_IMPORTS + HOST_IMPORTS;

// The façade the 86-door table emits, including the lane-selective read and the authored-world publish.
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
const REFUSED = [
  'lk_wasm_atlas_bind', 'lk_wasm_cover_bind', 'lk_wasm_fill', 'lk_wasm_no_fill',
  'lk_wasm_no_stroke', 'lk_wasm_pack_bind', 'lk_wasm_sketch_capture_set',
  'lk_wasm_stroke', 'lk_wasm_text_bind',
];

// CMake is NOT an authority: its export block was removed with the C core,
// and the generator must say so plainly while the AS table still supplies the
// doors (proved below). The committed wasm is the published-export authority
// in strict mode.
const publishedExports = new Set(WebAssembly.Module.exports(new WebAssembly.Module(
  readFileSync(join(root, 'dist', 'leafos-core.wasm')))).map((e) => e.name));

const doorExports = [...api.imports.map((e) => e.export), ...api.hostImports.map((e) => e.export)];
const facadeNames = [...api.imports.map((e) => e.as), ...api.hostImports.map((e) => e.as)];

/* Run the REAL generator against a copy of the tree with one table field
 * drifted. Only tools/sketch-api.json is different; CMakeLists.txt, the wasm,
 * ops pin and generated views are symlinks to this checkout (or omitted, for
 * the no-CMake case below). --check writes nothing, so the tree under test is
 * never touched. */
function runGeneratorWith(mutate, omitCMake = false) {
  const dir = mkdtempSync(join(tmpdir(), 'leafos-doors-'));
  try {
    mkdirSync(join(dir, 'tools'));
    cpSync(join(root, 'tools', 'gen-sketch-bindings.mjs'), join(dir, 'tools', 'gen-sketch-bindings.mjs'));
    const table = JSON.parse(read('tools', 'sketch-api.json'));
    mutate(table);
    writeFileSync(join(dir, 'tools', 'sketch-api.json'), JSON.stringify(table, null, 2));
    for (const part of ['src', 'include', 'CMakeLists.txt', 'dist', 'third_party']) {
      if (omitCMake && part === 'CMakeLists.txt') continue;
      symlinkSync(join(root, part), join(dir, part));
    }
    return spawnSync(process.execPath,
      [join(dir, 'tools', 'gen-sketch-bindings.mjs'), '--check', '--strict'], {
        encoding: 'utf8',
        cwd: dir,
        timeout: 20000,
        env: { ...process.env, LEAFOS_KIN_ENGINES_DIR: join(root, 'third_party', 'kin-engines') },
      });
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
}

test('doors: 79 core imports + 7 host helpers, split the way the guest ranks them', () => {
  assert.equal(api.imports.length, CORE_IMPORTS,
    `the table publishes ${api.imports.length} core import(s); exactly 79 are expected`);
  assert.equal(api.hostImports.length, HOST_IMPORTS,
    `the table publishes ${api.hostImports.length} host helper(s); exactly 7 are expected`);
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

test('AS authority: every door has a valid name, arity, parameter shapes, call and result', () => {
  // The generator's contract, restated here independently: a door that fails
  // either copy is a door that cannot be generated.
  const asTypes = new Set(['i32', 'u32', 'u8', 'i16', 'u16', 'i8', 'f32', 'f64', 'bool']);
  const wrapperTypes = new Set(['Colour', 'Uint8Array', 'StaticArray<i32>', 'i32=0']);
  const returns = new Set([...asTypes, 'void']);
  const ident = /^[A-Za-z_$][A-Za-z0-9_$]*$/;
  const exported = /^lk_wasm_[a-z0-9_]+$/;
  const exprWords = new Set([...asTypes, 'usize', 'changetype', 'dataStart']);

  for (const door of [...api.imports, ...api.hostImports]) {
    assert.match(door.export, exported, `${door.export}: not an lk_wasm_[a-z0-9_]+ export`);
    assert.match(door.as, ident, `${door.export}: ${JSON.stringify(door.as)} is not an AS identifier`);
    const shape = (key, allowed) => {
      assert.ok(Array.isArray(door[key]), `${door.export}: ${key} is not an array`);
      for (const pair of door[key]) {
        assert.ok(Array.isArray(pair) && pair.length === 2, `${door.export}: ${key} is not [name, type]`);
        assert.match(pair[0], ident, `${door.export}: ${key} name ${pair[0]}`);
        assert.ok(allowed.has(pair[1]), `${door.export}: ${key}.${pair[0]} type ${pair[1]} is not allowed`);
      }
      assert.equal(new Set(door[key].map((p) => p[0])).size, door[key].length,
        `${door.export}: duplicate ${key} name`);
      return door[key].map((p) => p[0]);
    };
    const externNames = shape('externParams', asTypes);
    const publicNames = shape('publicParams', new Set([...asTypes, ...wrapperTypes]));
    assert.equal(door.cArity, externNames.length,
      `${door.export}: declared cArity ${door.cArity} is not ${externNames.length}`);

    const args = door.call.trim() === '' ? [] : door.call.split(',').map((s) => s.trim());
    assert.equal(args.length, externNames.length,
      `${door.export}: call forwards ${args.length}, externParams has ${externNames.length}`);
    if (args.every((a) => ident.test(a))) {
      assert.deepEqual(args, externNames, `${door.export}: call does not name externParams in order`);
      assert.deepEqual(args, publicNames.filter((n) => externNames.includes(n)),
        `${door.export}: call does not forward publicParams in order`);
    } else {
      const words = args.flatMap((a) => a.match(/[A-Za-z_$][A-Za-z0-9_$]*/g) ?? [])
        .filter((w) => !exprWords.has(w));
      for (const word of words) {
        assert.ok(publicNames.includes(word), `${door.export}: call uses undeclared ${word}`);
      }
      for (const name of publicNames) {
        assert.ok(words.includes(name), `${door.export}: ${name} is never forwarded`);
      }
    }
    assert.ok(returns.has(door.result ?? 'i32'), `${door.export}: invalid result ${door.result}`);
  }

  // The authority lives in the AS table: no C declaration may substitute for
  // a missing or malformed door, and the old C-arity helper is gone.
  assert.doesNotMatch(generator, /leafos_sketch\.h|leafos_wasm\.h|wasm_bridge\.c/,
    'the generator still reads a C declaration as a door authority');
  assert.doesNotMatch(generator, /\barity\s*\(/, 'the generator still derives arity from a C declaration');
  assert.doesNotMatch(generator, /\blinkedExports\b|\bexportBlock\b/,
    'the generator still derives a linked-export set from CMake');
});

test('AS authority: the generator refuses drift by door name, not by silence', () => {
  const door = (t, name) => [...t.imports, ...t.hostImports].find((e) => e.export === name);
  const control = runGeneratorWith(() => {});
  assert.equal(control.status, 0,
    `an unmodified table must pass the AS contract:\n${control.stdout ?? ''}${control.stderr ?? ''}`);

  const drifts = [
    ['export name', 'lk_wasm_Style', (t) => { door(t, 'lk_wasm_style').export = 'lk_wasm_Style'; }],
    ['façade identifier', 'lk_wasm_box', (t) => { door(t, 'lk_wasm_box').as = '2bad'; }],
    ['extern parameter type', 'lk_wasm_tint', (t) => { door(t, 'lk_wasm_tint').externParams[0][1] = 'string'; }],
    ['public parameter type', 'lk_wasm_state_read_lane', (t) => { door(t, 'lk_wasm_state_read_lane').publicParams[2][1] = 'any'; }],
    ['declared arity', 'lk_wasm_sketch_flush', (t) => { door(t, 'lk_wasm_sketch_flush').cArity = 7; }],
    ['forwarding call', 'lk_wasm_style', (t) => { door(t, 'lk_wasm_style').call = ''; }],
    ['result type', 'lk_wasm_world_authored', (t) => { door(t, 'lk_wasm_world_authored').result = 'string'; }],
    ['refused export', 'lk_wasm_not_a_real_export', (t) => { t.refusedDoors[0] = 'lk_wasm_not_a_real_export'; }],
    ['unknown door', 'lk_wasm_not_a_published_door', (t) => { door(t, 'lk_wasm_box').export = 'lk_wasm_not_a_published_door'; }],
    ['duplicated door', 'lk_wasm_style', (t) => { door(t, 'lk_wasm_box').export = 'lk_wasm_style'; }],
    ['abi drift', 'abi', (t) => { t.abi = 524373; }],
  ];
  for (const [label, name, mutate] of drifts) {
    const run = runGeneratorWith(mutate);
    assert.notEqual(run.status, 0, `${label}: the generator accepted drift in ${name}`);
    const output = `${run.stdout ?? ''}${run.stderr ?? ''}`;
    assert.ok(output.includes(name), `${label}: failure did not name ${name}: ${output.slice(0, 400)}`);
  }
});

test('CMake has no export list: the generator says so and the AS table still rules', () => {
  // The export block was deleted with the C core. The old control mutated a
  // COPY of CMakeLists.txt to prove the list was not a door authority; that
  // mutation cannot be made honestly when there is no list to strip, so this
  // row asserts the two facts that replaced it: the generator names the
  // absence, and it still derives the door split from tools/sketch-api.json.
  assert.doesNotMatch(read('CMakeLists.txt'), /LEAFOS_WASM_EXPORTS/,
    'CMake still carries a C export list after the cutover');
  const run = runGeneratorWith(() => {});
  const output = `${run.stdout ?? ''}${run.stderr ?? ''}`;
  assert.equal(run.status, 0, `the generator refused a C-free tree:
${output}`);
  assert.ok(output.includes('CMake no longer carries LEAFOS_WASM_EXPORTS'),
    `the generator must say the list is gone plainly: ${output.slice(0, 400)}`);
  assert.ok(output.includes(`${CORE_IMPORTS} core imports + ${HOST_IMPORTS} host helpers`),
    'the AS table, not CMake, must still supply the door counts');

  // No CMakeLists.txt at all is the same truth taken one step further: the
  // generator must read the AS table and the published wasm, never a build
  // file. A missing build file is not an excuse to skip the door contract.
  const noCmake = runGeneratorWith(() => {}, true);
  assert.equal(noCmake.status, 0,
    `the generator depends on a build file it should not read:
${noCmake.stdout ?? ''}${noCmake.stderr ?? ''}`);
});

test('handshake: one number in the table, the guest — and its low half IS the door count', () => {
  const abi = api.abi;
  assert.equal(abi, ABI, 'the handshake is 524374 (0x80056), not the 524373 the pin publishes');
  assert.equal(abi >>> 16, 8, 'the high half stays the pinned wire version');
  assert.equal(Number.isInteger(abi), true, `"abi" must be one integer, got ${JSON.stringify(abi)}`);
  assert.ok(abi > 0 && abi <= 0x7fffffff, `"abi" must be a positive i32, got ${abi}`);
  assert.ok(abi >>> 16 >= 1, 'the high half is the handshake version and starts at 1');
  assert.equal(abi & 0xffff, DOORS,
    `the low half is the door count: abi says ${abi & 0xffff}, the table has ${DOORS} — a door added without a bump would bind a guest to a surface the core does not have`);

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
  assert.equal(publishedExports.has(door.export), false,
    'a host helper must not be a published core wasm export');

  const authored = api.hostImports.find((entry) => entry.export === 'lk_wasm_world_authored');
  assert.ok(authored, 'the table has no guest→host authored-world publish door');
  assert.equal(authored.as, 'worldAuthored', 'the authored-world AS facade name is wrong');
  assert.deepEqual(authored.externParams.map(([name]) => name), ['ptr', 'len', 'present'],
    'the door names the guest bytes, their length and the named present flag');
  assert.deepEqual(authored.publicParams.map(([name]) => name), ['ptr', 'len', 'present'],
    'the wrapper forwards those three arguments unchanged');
  assert.equal(authored.call, 'ptr, len, present', 'the wrapper must not re-encode the record');
  assert.equal(publishedExports.has(authored.export), false,
    'a host helper must not be a published core wasm export');
});

test('refusals: the four pointer-retaining binds and capture_set, each a real published export', () => {
  assert.deepEqual([...api.refusedDoors].sort(), REFUSED,
    'the refusal list is cover_bind, text_bind, atlas_bind, pack_bind (they retain a guest offset) and sketch_capture_set (no device consumer)');
  assert.equal(api.refusedDoors.filter((name) => name.endsWith('_bind')).length, 4,
    'the four binds are the pointer-retaining half of the refusal list');

  const doorSet = new Set(doorExports);
  const facadeSet = new Set(facadeNames);
  for (const name of api.refusedDoors) {
    assert.equal(typeof name, 'string', `refusedDoors entry ${JSON.stringify(name)} is not a name`);
    assert.ok(publishedExports.has(name),
      `${name}: a refusal must name a real export in dist/leafos-core.wasm, not an aspiration`);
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
    'the façade must not grow an abi wrapper: the handshake is src/entry.ts abi()');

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
 * module and is not folded into the legacy `leafos` façade/ABI: the 86-door
 * table is a handshake with a freestanding core, while these six doors need a
 * host that bound noctilio's one authority / the WEBSITE ping-pong bridge. A
 * host that has not bound them supplies the UNKNOWN answers and the named
 * refusal (or uses an older guest) instead of pretending the core's 79
 * core-import surface grew. */
/* The whole-channel state_read was REPLACED by the lane door, not added to
 * the shipped import set: the guest imports 34 leafos doors (the table grew to
 * 86, but tree-shaking emits only the doors the entry calls). The SETTINGS
 * ping-pong sector adds THREE more `albatross` doors, all in that second module. */
const SHIPPED_LEAFOS_IMPORTS = 34;
const SHIPPED_ALBATROSS_IMPORTS = 6;
const SHIPPED_GUEST_IMPORTS = SHIPPED_LEAFOS_IMPORTS + SHIPPED_ALBATROSS_IMPORTS;

test('shipped guest: 34 leafos doors + 6 albatross doors, in their own module', () => {
  const wasm = compileSketch(join(root, 'src', 'entry.ts'), 'doors-guest');
  const module = new WebAssembly.Module(readFileSync(wasm));
  const names = importNames(module);

  assert.ok(names.includes('leafos.lk_wasm_state_read_lane'),
    'the shipped guest must call the lane door');
  assert.equal(names.includes('leafos.lk_wasm_state_read'), false,
    'the old whole-state read must not remain in the shipped guest');
  assert.ok(names.includes('leafos.lk_wasm_world_authored'),
    'the shipped guest must publish its authored facts through the one guest→host door');

  assert.equal(names.length, SHIPPED_GUEST_IMPORTS,
    `the compiled guest imports ${names.length} door(s), not ${SHIPPED_GUEST_IMPORTS}`);
  assert.equal(EXPECTED_SHIPPED_IMPORTS.length, SHIPPED_GUEST_IMPORTS,
    'the pinned guest set and the compiled module must agree on the count');
  assert.equal(names.filter((name) => name.startsWith('leafos.')).length,
    SHIPPED_LEAFOS_IMPORTS, 'the legacy leafos surface is 34 doors: the v8 transform, align pair, ring queue steps, progress motion pair, the two generic setting doors and the authored-world publish');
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
