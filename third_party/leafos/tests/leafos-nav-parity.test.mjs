// tests/leafos-nav-parity.test.mjs — one scripted log, two instances of the
// PUBLISHED core (determinism, not independent producers).
//
// The old row built a native C runner and a fresh C-built wasm and compared a
// line per tick: screen, nav depth, record fields, tick index and an FNV-1a
// over the framebuffer. That independent-producer parity claim is gone with the
// C build; the determinism invariant is not. This row now instantiates the
// PINNED artefact twice and compares the SAME line over the same log, with the
// action/target columns checked against src/generated/nav.generated.ts instead
// of a second producer. A divergence in any lane, hash or readback is a red.
//
// No wasm export reads nav depth: it is reconstructed from the public screen
// readback and the generated nav view's push/pop rule on BOTH sides, so the
// column is still an honest observation of the public surface.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import { root } from './harness.mjs';

const HOME = 0;
const EV = { NONE: 0, ROTATE: 1, TAP: 2, LONGPRESS: 3 };
const RING_RADIUS = 130;
const NAV = readFileSync(join(root, 'src', 'generated', 'nav.generated.ts'), 'utf8');
const grid = (name) => {
  const m = new RegExp(`export const ${name}(?:: [^=]+)? = \\[([\\s\\S]*?)\\n\\];`).exec(NAV);
  assert.ok(m, `the generated nav view has no ${name}`);
  return m[1].split('\n').map((line) => line.trim()).filter(Boolean)
    .map((line) => JSON.parse(line.replace(/,$/, '')));
};
const navConst = (name) => {
  const m = new RegExp(`export const ${name}: i32 = (\\d+);`).exec(NAV);
  assert.ok(m, `the generated nav view has no ${name}`);
  return Number(m[1]);
};
const ANGLES = grid('RING_ANGLES')[HOME];
const TARGETS = grid('RING_TARGETS')[HOME];
const ACTIONS = grid('ACTION_NAMES');
/* The page rows are TS object literals (unquoted keys), not JSON arrays. */
const pageRows = /export const LK_NAV_PAGES: NavPage\[\] = \[([\s\S]*?)\n\];/.exec(NAV);
assert.ok(pageRows, 'the generated nav view has no LK_NAV_PAGES');
const PAGES = pageRows[1].split('\n').map((line) => line.trim())
  .filter(Boolean).map((line) =>
    JSON.parse(line.replace(/,$/, '').replace(/([A-Za-z_]\w*):/g, '"$1":')));
const LINK_ACTION = navConst('LK_NAV_LINK_ACTION');
const SECTOR_PLAY = ANGLES.indexOf(21845);
assert.ok(SECTOR_PLAY > 0, 'the generated HOME ring declares the play sector');
const BUMP_SECTOR = TARGETS.indexOf('@bump');
assert.ok(BUMP_SECTOR > 0, 'the generated HOME ring declares a @bump sector');
const PLAY_SCREEN = PAGES.findIndex((p) => p.screen === 'play');
assert.ok(PLAY_SCREEN > 0, 'the generated registry names PLAYING');

const LOG = [
  null,
  [EV.TAP, -10923, RING_RADIUS, 0], // 54613 BAM wraps on the int16 wire
  [EV.TAP, 21845, RING_RADIUS, 0],
  [EV.ROTATE, 5, 0, 0],
  [EV.LONGPRESS, 0, RING_RADIUS, 0],
  [EV.TAP, 0, RING_RADIUS, 0],
  null,
  null,
  [EV.TAP, 0, RING_RADIUS, 0]
];

/* The core lane is [0xCD, len, id, width, value...]; ids 16..23 are the eight
 * nav facts, from the pin's generated reader. A missing id is a named -1
 * refusal, never a zero that could pass. */
function stateNavFields(wasm) {
  const ptr = wasm.lk_wasm_state_ptr() >>> 0;
  const len = wasm.lk_wasm_state_len() | 0;
  const bytes = new Uint8Array(wasm.memory.buffer, ptr, len);
  const out = { st_screen: -1, st_zone: -1, st_angle: -1, st_seq: -1,
    st_radius: -1, st_sector: -1, st_target: -1, st_action: -1 };
  const wanted = { 16: 'st_screen', 17: 'st_zone', 18: 'st_angle',
    19: 'st_seq', 20: 'st_radius', 21: 'st_sector', 22: 'st_target',
    23: 'st_action' };
  if (len < 2 || bytes[0] !== 0xcd) return out;
  const end = 2 + bytes[1];
  let at = 2;
  while (at + 2 <= end) {
    const id = bytes[at];
    const width = bytes[at + 1];
    if (at + 2 + width > end) break;
    const key = wanted[id];
    if (key) {
      let v = 0;
      for (let i = 0; i < width && i < 4; i++) v += bytes[at + 2 + i] * 2 ** (8 * i);
      out[key] = v;
    }
    at += 2 + width;
  }
  return out;
}

const MASK64 = (1n << 64n) - 1n;
function fnv1a(bytes) {
  let h = 14695981039346656037n;
  for (const b of bytes) h = ((h ^ BigInt(b)) * 1099511628211n) & MASK64;
  return h.toString(16).padStart(16, '0');
}

function runLog() {
  const wasm = new WebAssembly.Instance(new WebAssembly.Module(
    readFileSync(join(root, 'dist', 'leafos-core.wasm'))), {}).exports;
  assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');
  let depth = 1; // depth includes the root; init parks at HOME.
  let lastScreen = HOME;
  const observed = [];
  for (const step of LOG) {
    if (step !== null) wasm.lk_wasm_event(step[0], step[1], step[2], step[3]);
    wasm.lk_wasm_tick();
    const screen = wasm.lk_wasm_screen();
    if (screen !== lastScreen) {
      depth += screen === HOME ? -1 : 1;
      lastScreen = screen;
    }
    const frameOff = wasm.lk_wasm_frame();
    const frameLen = wasm.lk_wasm_frame_len();
    assert.ok(frameOff > 0 && frameLen === 57600,
      `bad wasm frame window: off=${frameOff} len=${frameLen}`);
    observed.push({
      tick: wasm.lk_wasm_tick_index(),
      screen,
      depth,
      seq: wasm.lk_wasm_nav_event(0),
      kind: wasm.lk_wasm_nav_event(1),
      sector: wasm.lk_wasm_nav_event(2),
      action: wasm.lk_wasm_nav_event(3),
      zone: wasm.lk_wasm_nav_event(4),
      target: wasm.lk_wasm_nav_event(5),
      angle: wasm.lk_wasm_nav_event(6),
      steps: wasm.lk_wasm_nav_event(7),
      rectick: wasm.lk_wasm_nav_event(8),
      ...stateNavFields(wasm),
      hash: fnv1a(new Uint8Array(wasm.memory.buffer, frameOff, frameLen))
    });
  }
  return observed;
}

test('two instances of the published wasm agree on every tick of the scripted determinism log', () => {
  const a = runLog(), b = runLog();
  assert.equal(a.length, LOG.length, 'instance A ran one line per tick');
  assert.equal(b.length, LOG.length, 'instance B ran one line per tick');
  for (let i = 0; i < LOG.length; i++) {
    assert.ok(a[i].st_sector >= 0 && a[i].st_target >= 0 && a[i].st_action >= 0,
      `tick ${i}: the nav hit was read from the state lane`);
    assert.deepEqual(a[i], b[i], `tick ${i} diverged between two instances of the pinned artefact`);
  }
  /* The generated view is the second authority for the tap columns: the
   * PLAY sector and target id, and the @bump tick's @action link. */
  const play = a[2];
  assert.equal(play.st_sector, SECTOR_PLAY,
    'the play tap names the generated HOME sector index');
  assert.equal(play.st_target, PLAY_SCREEN,
    'the play tap targets the generated PLAYING id');
  assert.equal(play.screen, PLAY_SCREEN, 'the published core navigated to PLAYING');
  const bumps = a.filter((row) => row.st_action === ACTIONS.indexOf('bump'));
  assert.equal(bumps.length, 1, 'one determinism tick carried the generated @bump id');
  assert.equal(bumps[0].st_target, LINK_ACTION,
    'that tick carried the generated @action sentinel');
  console.log(`leafos-nav-parity: compared ${a.length} ticks (determinism: instance A vs instance B) ` +
              `sector=${SECTOR_PLAY} action=${ACTIONS.indexOf('bump')}`);
});
