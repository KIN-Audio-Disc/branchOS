#!/usr/bin/env node
// gen-sketch-bindings.mjs — the ONE generator behind src/generated/sketch.generated.ts,
// src/generated/state.generated.ts and the handshake pair src/generated/abi.generated.ts /
// include/leafos/leafos_abi.generated.h. The lane masks are derived here too,
// from the pinned record-op order, and emitted into BOTH generated views.
//
// Usage: node tools/gen-sketch-bindings.mjs [--check] [--strict]
//        LEAFOS_KIN_ENGINES_DIR=/path/to/kin-engines node tools/gen-sketch-bindings.mjs --check
//
// sketch.generated.ts is the sketch import mapping, checked against three
// authorities: the C semantic authority (include/leafos/leafos_sketch.h), the
// bridge definitions (src/wasm_bridge.c) for the host-only emitters, and the
// published export list plus the CMake link list. --strict adds the dist wasm
// export comparison, allowing doors that are linked and declared but not yet
// published in that last-release artefact; the release lane proves the bytes
// when they ship. A wrapper that is not linked cannot pass as "generated".
//
// state.generated.ts is the READER for the table's state records (state_core,
// state_host and motion_state). Its opcodes, field ids and widths are the table's
// table's, and each is cross-checked against the generated ops_wire.h the C
// emitter compiles against — so the reader and the producer cannot disagree
// about a number.
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = fileURLToPath(new URL('..', import.meta.url));
const mapPath = join(root, 'tools', 'sketch-api.json');
const outPath = join(root, 'src', 'generated', 'sketch.generated.ts');
const statePath = join(root, 'src', 'generated', 'state.generated.ts');
const abiPath = join(root, 'src', 'generated', 'abi.generated.ts');
const abiHeaderPath = join(root, 'include', 'leafos', 'leafos_abi.generated.h');
/* The pin is the default; the LOCAL OVERRIDE lets the one generator prove an
 * additive table change before the owner moves the pin. */
const kin = process.env.LEAFOS_KIN_ENGINES_DIR ||
            join(root, 'third_party', 'kin-engines');
const opsPath = join(kin, 'kdp', 'ops', 'ops.json');
const wirePath = join(kin, 'kdp', 'ops', 'generated', 'ops_wire.h');
const argv = process.argv.slice(2);
const check = argv.includes('--check');
const strict = argv.includes('--strict');

const api = JSON.parse(readFileSync(mapPath, 'utf8'));
const opTable = JSON.parse(readFileSync(join(kin, 'kdp', 'ops', 'ops.json'), 'utf8'));
const header = readFileSync(join(root, 'include', 'leafos', 'leafos_sketch.h'), 'utf8');
const wasmHeader = readFileSync(join(root, 'include', 'leafos', 'leafos_wasm.h'), 'utf8');
const entry = readFileSync(join(root, 'src', 'entry.ts'), 'utf8');
const bridge = readFileSync(join(root, 'src', 'wasm_bridge.c'), 'utf8');
const cmake = readFileSync(join(root, 'CMakeLists.txt'), 'utf8');

// Declaration names and arities, with comments stripped so prose cannot
// satisfy a check that is supposed to find a function.
const uncomment = (text) => text.replace(/\/\*[\s\S]*?\*\//g, ' ').replace(/\/\/[^\n]*/g, ' ');
function arity(source, name) {
  const pattern = new RegExp(`\\b${name}\\s*\\(([^;{]*?)\\)\\s*(?:;|\\{)`, 'm');
  const match = pattern.exec(uncomment(source));
  if (!match) return -1;
  const inside = match[1].trim();
  if (inside === '' || inside === 'void') return 0;
  // Count top-level comma separators; nested parameter types use none here.
  return inside.split(',').length;
}

for (const entry of api.imports) {
  assert.ok(entry.c, `${entry.export}: mapping has no C authority`);
  const source = entry.c.startsWith('lk_wasm_') ? bridge : header;
  const found = arity(source, entry.c);
  assert.ok(found >= 0, `${entry.export}: ${entry.c} is not declared in ${source === header ? 'leafos_sketch.h' : 'wasm_bridge.c'}`);
  assert.equal(found, entry.cArity,
    `${entry.export}: ${entry.c} arity drifted from the checked-in mapping`);
  assert.ok(cmake.includes(entry.export),
    `${entry.export}: missing from the CMake LEAFOS_WASM_EXPORTS link list`);
}
for (const entry of api.hostImports) {
  assert.ok(!cmake.includes(`${entry.export} `),
    `${entry.export}: a host helper must not be named as a core export`);
}

const all = [...api.imports, ...api.hostImports];
const names = all.map((e) => e.as);
assert.equal(new Set(names).size, names.length, 'the mapping uses a generated name twice');
assert.equal(new Set(all.map((e) => e.export)).size, all.length,
  'the mapping uses an export name twice');

// ── THE HANDSHAKE AND THE REFUSAL LIST (E2) ───────────────────────────────
// Two facts are DERIVED from this one table and are allowed no other home:
//
//   abi           the handshake version in the high half and the door COUNT in
//                 the low half. The count comes from the same arrays the
//                 façade is generated from, so a door added or removed without
//                 bumping this number is an arithmetic disagreement here —
//                 not a guest discovering it at the first call.
//   refusedDoors  LK_WASM_EXPORT C symbols a guest must NOT be handed: four
//                 that RETAIN a guest offset (WAMR may move linear memory on
//                 growth, so the offset can go stale: cover_bind, text_bind,
//                 atlas_bind, pack_bind) and sketch_capture_set, which stages
//                 into bridge statics and is refused only because no device
//                 consumer exists. They are C symbols, NOT AS façade entries:
//                 emitting them would grow the façade (and invalidate
//                 src/generated/sketch.generated.ts) to publish doors a guest may not
//                 call, so both are checked to stay out of `generated` below.
const refused = api.refusedDoors;
assert.ok(Array.isArray(refused) && refused.length > 0,
  'the table declares no refusedDoors: an empty refusal list is a claim nothing checks');
assert.equal(new Set(refused).size, refused.length, 'refusedDoors names one door twice');
assert.ok(api.imports.length > 0 && api.hostImports.length > 0,
  'the door table has an empty core-import or host-helper half; no door-count split can be derived from it');

// The export set as the two C authorities declare it. Comments are stripped:
// prose that MENTIONS a symbol must not satisfy a check about linking one.
const declaredExports = new Set(
  [...uncomment(wasmHeader).matchAll(/LK_WASM_EXPORT\s+[A-Za-z_][\w\s*]*?\b(lk_wasm_\w+)\s*\(/g)]
    .map((m) => m[1]));
const exportBlock = cmake.slice(cmake.indexOf('set(LEAFOS_WASM_EXPORTS'),
                                cmake.indexOf('set(LEAFOS_WASM_EXPORT_FLAGS'))
  .replace(/#[^\n]*/g, ' ');
const linkedExports = new Set(exportBlock.match(/\blk_wasm_[a-z0-9_]+\b/g) ?? []);

/* The committed artefact is the LAST RELEASE's bytes. Between a source change
 * and the release that publishes it, a new door is necessarily absent there;
 * rebuilding dist by hand would contradict the pin. Strict mode therefore
 * allows a door to be PENDING when it is explicitly in the CMake link list and
 * declared in this table; every already-published door is still checked
 * against the actual module. The release lane compares fresh bytes to the
 * committed artefact when the release lands. */
if (strict) {
  const bytes = readFileSync(join(root, 'dist', 'leafos-core.wasm'));
  const exports = new Set(WebAssembly.Module.exports(new WebAssembly.Module(bytes))
    .map((e) => e.name));
  const pending = [];
  for (const entry of api.imports) {
    if (exports.has(entry.export)) continue;
    assert.ok(linkedExports.has(entry.export),
      `${entry.export}: neither exported by dist/leafos-core.wasm nor linked into the wasm build`);
    assert.ok(declaredExports.has(entry.export),
      `${entry.export}: pending door is not declared LK_WASM_EXPORT in leafos_wasm.h`);
    pending.push(entry.export);
  }
  console.log(`strict: ${pending.length} pending door(s) linked but not yet published (${pending.join(', ') || 'none'})`);
}

const doorExports = new Set(all.map((e) => e.export));
for (const name of refused) {
  assert.equal(typeof name, 'string', `refusedDoors entry ${JSON.stringify(name)} is not a name`);
  assert.ok(declaredExports.has(name) || linkedExports.has(name),
    `${name}: refusedDoors must name a real export (leafos_wasm.h LK_WASM_EXPORT or LEAFOS_WASM_EXPORTS)`);
  assert.ok(!doorExports.has(name),
    `${name}: a refused door cannot also be a door the guest is offered`);
  assert.ok(!names.includes(name), `${name}: a refused door has no AS façade entry`);
}

const abi = api.abi;
assert.ok(Number.isInteger(abi) && abi > 0 && abi <= 0x7fffffff,
  `abi must be one positive i32, got ${JSON.stringify(api.abi)}`);
assert.equal(abi >>> 16, opTable.wire.version,
  'the abi high half IS the pinned wire version, not a hand-picked handshake number');
// The core/host split is the table's own two arrays; the abi's low half must
// equal their SUM, so neither half can gain a door without a handshake bump.
assert.equal(abi & 0xffff, api.imports.length + api.hostImports.length,
  `the abi low half ${abi & 0xffff} is not the table's ${api.imports.length} imports + ${api.hostImports.length} host helpers`);
assert.equal(all.length, abi & 0xffff,
  'the emitted door list and the abi low half disagree');

// The number has ONE home, generated below, and two readers: the guest's
// abi() and the core's lk_wasm_abi(). Neither entry.ts nor leafos_wasm.h may
// carry a typed copy of it, and the façade must not grow an abi wrapper.
assert.doesNotMatch(entry, /const\s+ABI\s*:\s*i32\s*=\s*\d+\s*;/,
  'src/entry.ts must import ABI from ./generated/abi.generated, not declare a second copy');
assert.match(entry, /import\s*\{\s*ABI\s*\}\s*from\s*"\.\/generated\/abi\.generated"/,
  'src/entry.ts must import ABI from ./generated/abi.generated');
assert.ok(/export function abi\(\): i32 \{\s*return ABI;\s*\}/.test(entry),
  'src/entry.ts must export abi(): i32 returning the generated ABI');
assert.doesNotMatch(wasmHeader, /#define\s+LK_WASM_ABI\s*\d+/,
  'include/leafos/leafos_wasm.h must include leafos_abi.generated.h, not define LK_WASM_ABI');
assert.ok(/int32_t lk_wasm_abi\(void\)\s*\{\s*return LK_WASM_ABI;\s*\}/.test(bridge),
  'src/wasm_bridge.c must define lk_wasm_abi() as LK_WASM_ABI');

const abiBanner = '// GENERATED by tools/gen-sketch-bindings.mjs from tools/sketch-api.json — DO NOT EDIT.\n' +
  '// Regenerate: node tools/gen-sketch-bindings.mjs\n';
const abiSource = `${abiBanner}export const ABI: i32 = ${abi};\n`;

const params = (list) => list.map(([name, type]) => `${name}: ${type}`).join(', ');
const lines = [];
lines.push('/* GENERATED by tools/gen-sketch-bindings.mjs from tools/sketch-api.json.');
lines.push(' * Do not edit. The C sketch header is the semantic authority; the generator');
lines.push(' * checks the mapping against it, the bridge and the published export list. */');
lines.push('');
lines.push('export type SketchRectMode = u8;');
lines.push('export type SketchAlignMode = u8;');
lines.push('export type SketchColourMode = u8;');
lines.push('export type SketchColourChannel = u8;');
lines.push('');
const typed = {
  CORNER: 'SketchRectMode', CORNERS: 'SketchRectMode', RADIUS: 'SketchRectMode',
  CENTER: 'SketchRectMode', LEFT: 'SketchAlignMode', CENTRE: 'SketchAlignMode',
  RIGHT: 'SketchAlignMode', RGB: 'SketchColourMode', HSB: 'SketchColourMode',
  HSL: 'SketchColourMode', VERTEX_MAX: 'i32'
};
for (const [name, value] of Object.entries(api.constants)) {
  lines.push(`export const ${name}: ${typed[name]} = ${value};`);
}
lines.push('');
lines.push('/* A transported RGBA value, not a second colour implementation: the C');
lines.push(' * sketch owns HSB/HSL conversion and writes these four bytes. */');
lines.push('export class Colour {');
lines.push('  r: SketchColourChannel = 0;');
lines.push('  g: SketchColourChannel = 0;');
lines.push('  b: SketchColourChannel = 0;');
lines.push('  a: SketchColourChannel = 0;');
lines.push('}');
lines.push('');

for (const entry of all) {
  const raw = `raw_${entry.as}`;
  const result = entry.result ?? 'i32';
  lines.push(`@external("${api.module}", "${entry.export}")`);
  lines.push(`declare function ${raw}(${params(entry.externParams)}): ${result};`);
  if (entry.kind === 'color') {
    lines.push(`export function ${entry.as}(out: Colour, r: i32, g: i32, b: i32, a: i32): void {`);
    lines.push(`  const v: u32 = <u32>${raw}(${entry.call});`);
    lines.push('  out.r = <u8>(v & 0xff);');
    lines.push('  out.g = <u8>((v >> 8) & 0xff);');
    lines.push('  out.b = <u8>((v >> 16) & 0xff);');
    lines.push('  out.a = <u8>((v >> 24) & 0xff);');
    lines.push('}');
  } else if (result === 'void') {
    lines.push(`export function ${entry.as}(${params(entry.publicParams)}): void {`);
    lines.push(`  ${raw}(${entry.call});`);
    lines.push('}');
  } else {
    lines.push(`export function ${entry.as}(${params(entry.publicParams)}): ${result} {`);
    lines.push(`  return ${raw}(${entry.call});`);
    lines.push('}');
  }
  lines.push('');
}

const generated = `${lines.join('\n')}\n`;

// The façade is the table's imports + host helpers and NOTHING else: the
// handshake lives in the generated ABI files, and a refused door is not a
// door. Both are asserted on the EMITTED text, so new keys cannot move it.
for (const name of refused) {
  assert.ok(!new RegExp(`\\b${name}\\b`).test(generated),
    `${name} reached the AS façade: a refused door must never be offered to a guest`);
}
assert.ok(generated.split('@external("leafos",').length - 1 === all.length,
  `the façade emits ${generated.split('@external("leafos",').length - 1} door(s), the table says ${all.length}`);

// ── src/generated/state.generated.ts: the pin's state records, and the walk a page reads
// Opcodes, ids and widths come from the table's own `record` rows; nothing here
// types a number. A record op is extension-range and its payload IS the record,
// so the lane is the wire's own framing: opcode, u8 payload length, record.
const opsDoc = JSON.parse(readFileSync(opsPath, 'utf8'));
const wireHeader = readFileSync(wirePath, 'utf8');
const fieldTypes = opsDoc.field_types ?? {};
const recordOps = opsDoc.ops.filter((op) => Array.isArray(op.record) && op.record.length > 0);
assert.ok(recordOps.length >= 2,
  `the pinned table declares ${recordOps.length} record op(s); the state channel needs state_core and state_host`);

const camel = (snake) => snake.split('_').map((part) => part.charAt(0).toUpperCase() + part.slice(1)).join('');
const lanes = recordOps.map((op) => {
  const upper = op.name.toUpperCase();
  assert.ok(Number.isInteger(op.opcode) && op.opcode >= 0xC0,
    `${op.name}: a record op must be extension-range (0xC0+) so its payload length is on the wire`);
  const fields = op.record.map((row) => {
    const [id, type, name] = row.split(' ');
    const kind = fieldTypes[type];
    assert.ok(kind, `${op.name}.${name}: "${type}" is not a field type of the pinned table`);
    assert.ok(Number.isInteger(Number(id)), `${op.name}.${name}: "${row}" has no leading id`);
    // The C emitter compiles against the generated header, so a reader that
    // disagreed with it would be a SECOND authority for the same number.
    const macro = `#define GFX_OP_${upper}_ID_${name.toUpperCase()} `;
    const line = wireHeader.split('\n').find((l) => l.startsWith(macro));
    assert.ok(line, `ops_wire.h has no ${macro.trim()} — the generated header and this reader disagree`);
    assert.equal(line.slice(macro.length).trim(), `${Number(id)}U`,
      `${op.name}.${name}: ops_wire.h says id ${line.slice(macro.length).trim()}, the table says ${Number(id)}`);
    return { id: Number(id), type, name, width: kind.variable ? 0 : kind.bytes, signed: kind.signed === true, variable: kind.variable === true };
  });
  // A function prefix reads lower-first (`stateCoreSeek`); a constant prefix
  // reads upper (`STATE_CORE_ID_SEEK`). Both derive from the table's own name.
  const fn = camel(op.name);
  return { op, upper, camel: fn.charAt(0).toLowerCase() + fn.slice(1), fields };
});

/* A lane's bit is its POSITION in the pin's record-op order, never a typed
 * number: core, host, motion. Both generated views and the C/JS hosts read
 * the same authority, so adding a record op moves every mask arithmetically. */
const laneShort = (name) => name.startsWith('state_')
  ? name.slice('state_'.length)
  : name.endsWith('_state')
    ? name.slice(0, -'_state'.length)
    : name;
const laneMasks = lanes.map((lane, i) => {
  const name = laneShort(lane.op.name).toUpperCase();
  assert.ok(/^[A-Z][A-Z0-9_]*$/.test(name), `${lane.op.name}: no short lane name`);
  return { name, value: 1 << i, op: lane.op.name };
});
assert.equal(new Set(laneMasks.map((m) => m.name)).size, laneMasks.length,
  'two record ops map to the same lane name');
assert.deepEqual(laneMasks.map((m) => m.name), ['CORE', 'HOST', 'MOTION'],
  'the state channel needs exactly the core, host and motion lanes in table order');

const abiHeader = '/* GENERATED by tools/gen-sketch-bindings.mjs from tools/sketch-api.json — DO NOT EDIT.\n' +
  ' * Regenerate: node tools/gen-sketch-bindings.mjs */\n' +
  '#ifndef LEAFOS_ABI_GENERATED_H\n' +
  '#define LEAFOS_ABI_GENERATED_H\n' +
  `#define LK_WASM_ABI ${abi}\n` +
  laneMasks.map((m) => `#define LK_WASM_STATE_LANE_${m.name} ${m.value}\n`).join('') +
  '#endif\n';

const sl = [];
sl.push('// GENERATED by tools/gen-sketch-bindings.mjs from the pinned ops.json — DO NOT EDIT.');
sl.push('// Regenerate: node tools/gen-sketch-bindings.mjs');
sl.push('/* state.generated.ts — the state channel, read the way the pin defines it.');
sl.push(' *');
sl.push(' * The core emits its own state as the pin\'s TLV records and a sketch');
sl.push(' * cannot see the core\'s memory, so the host copies all lanes into this');
sl.push(' * module by lane mask (sk.stateReadLane). A LANE is the wire\'s own framing:');
sl.push(' * opcode, u8 payload length, then the record — repeated (id u8, width u8,');
sl.push(' * value[width]), little-endian, never a struct cast.');
sl.push(' *');
sl.push(' * THE RULE: an id this build does not know is SKIPPED by its declared width,');
sl.push(' * so a field the table appends later neither breaks this reader nor shifts');
sl.push(' * another field. Every accessor answers STATE_ABSENT for a field that is');
sl.push(' * not there — never 0, because a screen, a selection and a volume are all');
sl.push(' * legitimately 0, and a page that cannot tell "no state" from "screen 0"');
sl.push(' * draws HOME from facts nobody supplied. */');
sl.push('');
for (const lane of lanes) {
  sl.push(`export const ${lane.upper}_OP: u8 = 0x${lane.op.opcode.toString(16).toUpperCase()};`);
}
sl.push('/* Lane bits are the record-op order: core, host, motion. */');
for (const mask of laneMasks) {
  sl.push(`export const STATE_LANE_${mask.name}: i32 = ${mask.value};`);
}
sl.push('/* No such field in this tick (or no lane at all). */');
sl.push('export const STATE_ABSENT: i32 = 0x7fffffff;');
sl.push('');
for (const lane of lanes) {
  sl.push(`/* ${lane.op.name} (0x${lane.op.opcode.toString(16).toUpperCase()}) field ids. */`);
  for (const f of lane.fields) {
    sl.push(`export const ${lane.upper}_ID_${f.name.toUpperCase()}: i32 = ${f.id};`);
  }
  sl.push('');
}
sl.push('/* A lane\'s offset in the buffer, or -1 when the bytes there are not that');
sl.push(' * lane — which is how "no state" is NAMED rather than read as a zero. */');
sl.push('function laneAt(b: Uint8Array, len: i32, at: i32, op: i32): i32 {');
sl.push('  if (at < 0 || at + 2 > len || len > b.length) return -1;');
sl.push('  if (<i32>b[at] != op) return -1;');
sl.push('  const n: i32 = <i32>b[at + 1];');
sl.push('  return at + 2 + n <= len ? at : -1;');
sl.push('}');
const byName = new Map(lanes.map((lane) => [lane.op.name, lane]));
const coreLane = byName.get('state_core');
assert.ok(coreLane, 'the pinned table has no state_core record');
sl.push('');
sl.push(`export function ${coreLane.camel}At(b: Uint8Array, len: i32): i32 {`);
sl.push(`  return laneAt(b, len, 0, <i32>${coreLane.upper}_OP);`);
sl.push('}');
let previousLane = coreLane;
for (const lane of lanes) {
  if (lane === coreLane) continue;
  sl.push('');
  sl.push(`export function ${lane.camel}At(b: Uint8Array, len: i32): i32 {`);
  sl.push(`  const prev: i32 = ${previousLane.camel}At(b, len);`);
  sl.push(`  const core: i32 = ${coreLane.camel}At(b, len);`);
  sl.push('  if (core < 0) return -1;');
  sl.push('  const at: i32 = prev >= 0 ? prev + 2 + <i32>b[prev + 1] : core + 2 + <i32>b[core + 1];');
  sl.push(`  return laneAt(b, len, at, <i32>${lane.upper}_OP);`);
  sl.push('}');
  previousLane = lane;
}
sl.push('');
sl.push('/* Is there a core record this tick? A page asks THIS, never `screen == 0`. */');
sl.push(`export function statePresent(b: Uint8Array, len: i32): bool { return ${coreLane.camel}At(b, len) >= 0; }`);
sl.push('');
sl.push('/* Little-endian value bytes, widened; the sign is applied by the caller. */');
sl.push('function leValue(b: Uint8Array, at: i32, width: i32): i32 {');
sl.push('  let v: i32 = 0;');
sl.push('  if (width >= 1) v |= <i32>b[at];');
sl.push('  if (width >= 2) v |= <i32>b[at + 1] << 8;');
sl.push('  if (width >= 3) v |= <i32>b[at + 2] << 16;');
sl.push('  if (width >= 4) v |= <i32>b[at + 3] << 24;');
sl.push('  return v;');
sl.push('}');
sl.push('');
sl.push('/* The bounded walk. Returns the VALUE\'s offset, or -1: an id the table does');
sl.push(' * not declare is stepped over by its own width, and a triple that overruns');
sl.push(' * the lane refuses the WHOLE record — never a value read past its end. */');
sl.push('function fieldAt(b: Uint8Array, lane: i32, id: i32): i32 {');
sl.push('  if (lane < 0) return -1;');
sl.push('  const end: i32 = lane + 2 + <i32>b[lane + 1];');
sl.push('  let at: i32 = lane + 2;');
sl.push('  while (at + 2 <= end) {');
sl.push('    const width: i32 = <i32>b[at + 1];');
sl.push('    if (at + 2 + width > end) return -1;');
sl.push('    if (<i32>b[at] == id) return at + 2;');
sl.push('    at += 2 + width;');
sl.push('  }');
sl.push('  return -1;');
sl.push('}');
sl.push('');
for (const lane of lanes) {
  for (const f of lane.fields) {
    const fn = `${lane.camel}${camel(f.name)}`;
    if (f.variable) {
      sl.push(`/* ${lane.op.name}.${f.name}: a str8 span inside the buffer (no copy). */`);
      sl.push(`export function ${fn}At(b: Uint8Array, len: i32): i32 {`);
      sl.push(`  return fieldAt(b, ${lane.camel}At(b, len), ${lane.upper}_ID_${f.name.toUpperCase()});`);
      sl.push('}');
      sl.push(`export function ${fn}Len(b: Uint8Array, len: i32): i32 {`);
      sl.push(`  const at: i32 = ${fn}At(b, len);`);
      sl.push('  return at < 0 ? 0 : <i32>b[at - 1];');
      sl.push('}');
    } else {
      sl.push(`/* ${lane.op.name}.${f.name}: ${f.type}, ${f.width} wire byte(s). */`);
      sl.push(`export function ${fn}(b: Uint8Array, len: i32): i32 {`);
      sl.push(`  const at: i32 = fieldAt(b, ${lane.camel}At(b, len), ${lane.upper}_ID_${f.name.toUpperCase()});`);
      sl.push('  if (at < 0) return STATE_ABSENT;');
      sl.push(`  const v: i32 = leValue(b, at, ${f.width});`);
      if (f.signed && f.width < 4) {
        sl.push(`  return (v << ${32 - f.width * 8}) >> ${32 - f.width * 8};`);
      } else {
        sl.push('  return v;');
      }
      sl.push('}');
    }
    sl.push('');
  }
}
const stateGenerated = `${sl.join('\n').replace(/\n+$/, '')}\n`;

if (check) {
  const current = readFileSync(outPath, 'utf8');
  assert.equal(current, generated,
    'src/generated/sketch.generated.ts is stale: run node tools/gen-sketch-bindings.mjs');
  const currentState = readFileSync(statePath, 'utf8');
  assert.equal(currentState, stateGenerated,
    'src/generated/state.generated.ts is stale: run node tools/gen-sketch-bindings.mjs');
  const fields = lanes.reduce((n, lane) => n + lane.fields.length, 0);
  const currentAbi = readFileSync(abiPath, 'utf8');
  assert.equal(currentAbi, abiSource,
    'src/generated/abi.generated.ts is stale: run node tools/gen-sketch-bindings.mjs');
  const currentAbiHeader = readFileSync(abiHeaderPath, 'utf8');
  assert.equal(currentAbiHeader, abiHeader,
    'include/leafos/leafos_abi.generated.h is stale: run node tools/gen-sketch-bindings.mjs');
  console.log(`sketch-bindings --check: ${api.imports.length} core imports + ${api.hostImports.length} host helpers match`);
  console.log(`handshake --check: abi 0x${abi.toString(16)} (version ${abi >>> 16}, ${all.length} doors), ${refused.length} refused door(s) absent from the façade`);
  console.log(`abi-bindings --check: ${abi} in the AS and C generated views`);
  console.log(`state-bindings --check: ${lanes.length} record(s), ${fields} field(s) and their walk match the pinned table`);
  console.log(`lane masks --check: ${laneMasks.map((m) => `${m.name}=${m.value}`).join(', ')} in both generated views`);
} else {
  writeFileSync(outPath, generated);
  writeFileSync(statePath, stateGenerated);
  writeFileSync(abiPath, abiSource);
  writeFileSync(abiHeaderPath, abiHeader);
  console.log(`sketch-bindings: wrote ${outPath} (${api.imports.length} core imports, ${api.hostImports.length} host helpers)`);
  console.log(`handshake: abi 0x${abi.toString(16)} (version ${abi >>> 16}, ${all.length} doors), ${refused.length} refused door(s) kept out of the façade`);
  console.log(`abi-bindings: wrote ${abiPath} and ${abiHeaderPath} (${abi})`);
  console.log(`state-bindings: wrote ${statePath} (${lanes.length} records)`);
}
