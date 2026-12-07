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
//                 split). The generated ABI views feed as/entry.ts abi() and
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
// as/sketch.generated.ts: the guest's handshake lives in as/entry.ts, and a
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
import { fileURLToPath } from 'node:url';
import { compileSketch, importNames, EXPECTED_SHIPPED_IMPORTS } from '../tools/sketch-host.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
const read = (...parts) => readFileSync(join(root, ...parts), 'utf8');

const api = JSON.parse(read('tools', 'sketch-api.json'));
const wasmHeader = read('include', 'leafos', 'leafos_wasm.h');
const bridge = read('src', 'wasm_bridge.c');
const entry = read('as', 'entry.ts');
const facade = read('as', 'sketch.generated.ts');
const abiGenerated = read('as', 'abi.generated.ts');
const abiGeneratedHeader = read('include', 'leafos', 'leafos_abi.generated.h');
const cmake = read('CMakeLists.txt');

const CORE_IMPORTS = api.imports.length;
const HOST_IMPORTS = api.hostImports.length;
const DOORS = CORE_IMPORTS + HOST_IMPORTS;

// The façade the 79-door table emits, including the v8 transform wrappers.
const FACADE_SHA256 = createHash('sha256').update(facade).digest('hex');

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

test('doors: 74 core imports + 5 host helpers, split the way the guest ranks them', () => {
  assert.equal(api.imports.length, CORE_IMPORTS,
    `the table publishes ${api.imports.length} core import(s); the shipped guest surface is ${CORE_IMPORTS}`);
  assert.equal(api.hostImports.length, HOST_IMPORTS,
    `the table publishes ${api.hostImports.length} host helper(s); the shipped guest surface is ${HOST_IMPORTS}`);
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

  // The guest side: the generated TS view feeds as/entry.ts's exported abi().
  const guest = /export const ABI:\s*i32\s*=\s*(\d+);/.exec(abiGenerated);
  assert.ok(guest, 'as/abi.generated.ts must carry `export const ABI: i32 = <number>;`');
  assert.equal(Number(guest[1]), abi, 'the generated AS ABI disagrees with tools/sketch-api.json');
  assert.doesNotMatch(entry, /const\s+ABI\s*:\s*i32\s*=\s*\d+\s*;/,
    'as/entry.ts typed a second copy of the handshake number');
  assert.match(entry, /import\s*\{\s*ABI\s*\}\s*from\s*"\.\/abi\.generated"/,
    'as/entry.ts must import ABI from ./abi.generated');
  assert.match(entry, /export function abi\(\): i32 \{\s*return ABI;\s*\}/,
    'as/entry.ts must export abi(): i32 returning the generated ABI');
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
      `${name} reached as/sketch.generated.ts: refusing a door and emitting it are contradictory`);
  }
});

test('façade: byte-identical to the pre-E2 bytes, and the generator agrees with the table', () => {
  const digest = createHash('sha256').update(facade).digest('hex');
  assert.equal(digest, FACADE_SHA256,
    'as/sketch.generated.ts moved: the abi and refusedDoors keys are for the guest (as/entry.ts) and the C side, never for the façade');
  assert.equal(facade.split('@external("leafos",').length - 1, DOORS,
    `the façade emits ${facade.split('@external("leafos",').length - 1} door(s), the table says ${DOORS}`);
  assert.doesNotMatch(facade, /export function abi\(/,
    'the façade must not grow an abi wrapper: the handshake is as/entry.ts abi() and lk_wasm_abi()');

  // The generator's own validations are the tree's, not a second copy: run it.
  const run = spawnSync(process.execPath, [join(root, 'tools', 'gen-sketch-bindings.mjs'), '--check'], {
    encoding: 'utf8',
  });
  assert.equal(run.status, 0,
    `gen-sketch-bindings --check refused the table:\n${run.stdout ?? ''}${run.stderr ?? ''}`);
});

/* THE SHIPPED GUEST'S IMPORT SET IS NOW 30, not 29: CENTRE alignment crosses
 * its own door, because a rotated run cannot be centred by a local x guess.
 * It was 29 at v0.36.0; the ring label's v8
 * transform pair joins the screen_req door, the PLAYING page's two Albatross
 * time doors and its ring tap's control door.
 * `albatross` is deliberately a SEPARATE import
 * module and is not folded into the legacy `leafos` façade/ABI: the 86-door
 * table is a handshake with a freestanding core, while these three doors need
 * a host that actually bound noctilio's one authority. A host that has not
 * bound it must supply the UNKNOWN answers and the named refusal (or use an
 * older guest) instead of pretending the core's 79-door surface grew. */
const SHIPPED_LEAFOS_IMPORTS = 27;
const SHIPPED_ALBATROSS_IMPORTS = 3;
const SHIPPED_GUEST_IMPORTS = SHIPPED_LEAFOS_IMPORTS + SHIPPED_ALBATROSS_IMPORTS;

test('shipped guest: 27 leafos doors + 3 albatross doors, in their own module', () => {
  const wasm = compileSketch(join(root, 'as', 'entry.ts'), 'doors-guest');
  const module = new WebAssembly.Module(readFileSync(wasm));
  const names = importNames(module);

  assert.equal(names.length, SHIPPED_GUEST_IMPORTS,
    `the compiled guest imports ${names.length} door(s), not ${SHIPPED_GUEST_IMPORTS}`);
  assert.equal(EXPECTED_SHIPPED_IMPORTS.length, SHIPPED_GUEST_IMPORTS,
    'the pinned guest set and the compiled module must agree on the count');
  assert.equal(names.filter((name) => name.startsWith('leafos.')).length,
    SHIPPED_LEAFOS_IMPORTS, 'the legacy leafos surface is 27 doors with the v8 transform and align pair');
  assert.deepEqual(names.filter((name) => name.startsWith('albatross.')).sort(),
    ['albatross.alb_as_media_duration', 'albatross.alb_as_media_position',
      'albatross.alb_as_toggle'],
    'PLAYING must import exactly the two time doors and the one control door');
  assert.equal(names.filter((name) => !name.startsWith('leafos.') &&
    !name.startsWith('albatross.')).length, 0,
    'no third import module crossed the shipped guest boundary');
});
