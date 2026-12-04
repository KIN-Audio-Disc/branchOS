// leafos-nav.test.mjs — the AS page registry is generated, not hand-maintained.
import test from 'node:test';
import assert from 'node:assert/strict';
import { existsSync, readFileSync } from 'node:fs';
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { join } from 'node:path';
import { parsePageRing } from '../tools/parse-page-ring.mjs';

const root = fileURLToPath(new URL('..', import.meta.url));
/* The pin is the default, but a sibling kin-engines checkout is the local
 * integration lane for a page-ring change that has not been pinned yet — the
 * same override build-leafos-wasm.mjs and the C gates honour. Without the
 * sibling, the checked-in pin is the only source and remains the authority. */
const sibling = join(root, '..', 'kin-engines');
const kin = process.env.LEAFOS_KIN_ENGINES_DIR ||
  (existsSync(join(sibling, 'kestrel', 'views', 'generated', 'pages.generated.ts'))
    ? sibling : join(root, 'third_party', 'kin-engines'));
const kinEnv = { ...process.env, LEAFOS_KIN_ENGINES_DIR: kin };

test('generated page registry and pages.ts match the Kestrel table', () => {
  const out = execFileSync('node',
    [join(root, 'tools', 'gen-nav-registry.mjs'), '--check'],
    { cwd: root, encoding: 'utf8', env: kinEnv });
  assert.match(out, /6 pages from /);

  const table = readFileSync(
    join(kin, 'kestrel', 'views', 'generated', 'pages.generated.ts'), 'utf8');
  const pages = [...table.matchAll(
    /\{\s*id:\s*(\d+),\s*screen:\s*"([^"]+)",\s*module:\s*"([^"]+)"\s*\}/g)]
    .map((m) => ({ id: Number(m[1]), screen: m[2], module: m[3] }));
  assert.equal(pages.length, 6, 'Kestrel owns six pages in this pin');
  assert.deepEqual(pages.map((p) => p.id), [0, 1, 2, 3, 4, 5]);

  const generated = readFileSync(join(root, 'as', 'pages.ts'), 'utf8');
  for (const p of pages) {
    const cls = p.module === 'play' ? 'PlayingPage'
      : p.module.charAt(0).toUpperCase() + p.module.slice(1) + 'Page';
    const file = p.module === 'play' ? 'playing' : p.module;
    assert.ok(generated.includes(`import { ${cls} } from "./pages/${file}";`),
      `${p.module}: generated import missing`);
    assert.ok(generated.includes(`new ${cls}(),`), `${p.module}: generated entry missing`);
  }
});

test('each AS page owns its ring and the generated table carries it', () => {
  const table = readFileSync(
    join(kin, 'kestrel', 'views', 'generated', 'pages.generated.ts'), 'utf8');
  const row = (name) => {
    const match = new RegExp(`export const ${name} = \\[([\\s\\S]*?)\\];`).exec(table);
    assert.ok(match, `Kestrel table has no ${name}`);
    return match[1].split('\n').map((line) => line.replace(/\/\/.*/, '').trim())
      .filter(Boolean).map((line) => line.replace(/^\[/, '').replace(/\],?$/, '')
        .split(',').map((cell) => cell.trim()).filter(Boolean));
  };
  const ids = row('RING_IDS').map((r) => r.map((c) => JSON.parse(c)));
  const counts = row('RING_COUNTS')[0].map(Number);
  const angles = row('RING_ANGLES').map((r) => r.map(Number));
  const targets = row('RING_TARGETS').map((r) => r.map((c) => JSON.parse(c)));
  const gestureBlock = /export const RING_GESTURES = \[([\s\S]*?)\n\];/.exec(table);
  assert.ok(gestureBlock, 'Kestrel table has no RING_GESTURES');
  const gestures = gestureBlock[1].split('\n').map((line) => line.replace(/\/\/.*/, '').trim())
    .filter(Boolean).map((line) => [...line.matchAll(/\[([^\[\]]*)\]/g)]
      .map((m) => m[1].split(',').map((cell) => JSON.parse(cell.trim())).filter(Boolean)));
  const actionBlock = /export const RING_ACTIONS = \[([\s\S]*?)\n\];/.exec(table);
  assert.ok(actionBlock, 'Kestrel table has no RING_ACTIONS');
  const actions = actionBlock[1].split('\n').map((line) => line.replace(/\/\/.*/, '').trim())
    .filter(Boolean).map((line) => [...line.matchAll(/\[([^\[\]]*)\]/g)]
      .map((m) => m[1].split(',').map((cell) => JSON.parse(cell.trim()))));
  for (const [id, module] of ['home', 'browse', 'play', 'playlist', 'history',
                             'settings'].entries()) {
    const file = join(root, 'as', 'pages',
      module === 'play' ? 'playing.ts' : `${module}.ts`);
    const declared = parsePageRing(readFileSync(file, 'utf8'), file);
    assert.deepEqual(declared.ids, ids[id], `${module}: sector id drift`);
    assert.equal(declared.ids.length, counts[id], `${module}: sector count drift`);
    assert.deepEqual(declared.angles, angles[id], `${module}: degree drift`);
    assert.deepEqual(declared.targets.map((t) => t === '' ? module : t),
      targets[id], `${module}: target drift`);
    assert.deepEqual(declared.gestures, gestures[id], `${module}: gesture drift`);
    assert.equal(actions[id].length, declared.ids.length,
      `${module}: gesture-binding table width`);
    declared.ids.forEach((_sectorId, index) => {
      const bound = declared.bindings[index];
      assert.deepEqual([bound.tap, bound.hold, bound.motion], actions[id][index],
        `${module}: sector ${index} gesture-binding drift`);
    });
  }
  const check = execFileSync('node',
    [join(root, 'tools', 'sync-page-rings.mjs'), '--check'],
    { cwd: root, encoding: 'utf8', env: kinEnv });
  assert.match(check, /6 page\(s\)/);
});

test('the parser accepts old rows and rejects bad gesture bindings', () => {
  const source = (row) => `export const RING: RingSector[] = [\n${row}\n];\n`;
  const old = parsePageRing(source('{ id: "back", degrees: 0, target: "pop" }'), 'old');
  assert.deepEqual(old.bindings, [{ tap: '', hold: '', motion: '' }]);
  const bound = parsePageRing(source(
    '{ id: "back", degrees: 0, target: "pop", gestures: ["tap", "hold"], ' +
    'on: { hold: "@like" } }'), 'bound');
  assert.deepEqual(bound.bindings, [{ tap: '', hold: 'like', motion: '' }]);
  assert.throws(() => parsePageRing(source(
    '{ id: "back", degrees: 0, target: "pop", on: { spin: "@like" } }'), 'bad'),
  /binds unknown gesture spin/);
  assert.throws(() => parsePageRing(source(
    '{ id: "back", degrees: 0, target: "pop", on: { tap: "browse" } }'), 'bad'),
  /malformed action browse/);
  assert.throws(() => parsePageRing(source(
    '{ id: "back", degrees: 0, target: "pop", on: { tap: like } }'), 'bad'),
  /malformed on binding/);
});

test('the per-core event record has a declared wasm readback', () => {
  const header = readFileSync(
    join(root, 'include', 'leafos', 'leafos_wasm.h'), 'utf8');
  assert.match(header, /lk_wasm_nav_event\(int32_t field\)/,
    'lk_wasm_nav_event is not declared in the exported header');
  const cmake = readFileSync(join(root, 'CMakeLists.txt'), 'utf8');
  assert.match(cmake, /\blk_wasm_nav_event\b/,
    'lk_wasm_nav_event is not in LEAFOS_WASM_EXPORTS');
});

test('the AS facade and the host shipped import set name the nav-event readback', () => {
  const facade = readFileSync(join(root, 'as', 'sketch.generated.ts'), 'utf8');
  const host = readFileSync(join(root, 'tools', 'sketch-host.mjs'), 'utf8');
  const expected = /EXPECTED_SHIPPED_IMPORTS = Object\.freeze\(\[([\s\S]*?)\]/.exec(host);
  assert.ok(
    facade.includes('@external("leafos", "lk_wasm_nav_event")') &&
    facade.includes('declare function raw_navEvent(field: i32): i32;') &&
    expected && expected[1].includes("'lk_wasm_nav_event'"),
    'the generated façade and EXPECTED_SHIPPED_IMPORTS must declare lk_wasm_nav_event');
});

test('the generated registry carries the declarative action links', () => {
  const nav = readFileSync(join(root, 'as', 'nav.generated.ts'), 'utf8');
  assert.match(nav, /export const KESTREL_PAGE_COUNT = 6;/);
  assert.match(nav, /export const ACTION_LINKS = \[/);
  assert.match(nav, /"pop"/, 'the pop link is declared in the generated table');
});
