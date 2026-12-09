// tests/leafos-nav-parity.test.mjs — Phase 4: one scripted log, two cores.
//
// The native runner (tests/test_nav.c --parity-log) prints one PARITY line per
// tick. This test builds a FRESH wasm module in a temp dir, runs the same log,
// and asserts every line is byte-for-byte the same: screen, nav depth, record
// fields, tick index and an FNV-1a computed locally over the framebuffer bytes.
// The eight state_core nav fields (ids 16..23: nav_screen, nav_zone,
// nav_angle_bam16, nav_seq, nav_radius and the core-resolved hit sector, target
// and action) are read from the emitted TLV in both cores, so a byte that
// differs in one lane fails the line. st_sector/st_target/st_action are the
// byte-equal parity columns for the single-authority resolved nav fields. The hash is not read from
// either core's hash export — a shared hash routine could not prove frames.
//
// Open surface gap: no wasm export reads nav depth (lk_wasm_nav_event has
// fields 0..8 only). The wasm depth here is reconstructed from the public
// screen readback and the generated nav view's declared push/pop rule; the native line reads
// lk_nav_depth itself. A stack divergence that changed the screen is caught;
// a readback of wasm's private depth byte is not available without a new
// export, which this test's contract does not allow.
import assert from 'node:assert/strict';
import test from 'node:test';
import { execFileSync } from 'node:child_process';
import { existsSync, mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { root } from './harness.mjs';

const PINNED_CLANG = '/opt/homebrew/bin/wasm32-clang';
const WASM_CLANG = process.env.LEAFOS_WASM_CLANG ?? PINNED_CLANG;
const ci = /^(1|true|yes|on)$/i.test(process.env.CI ?? '');
const HOME = 0;

// lk_evtype (include/leafos/leafos_core_events.h) and the generated HOME ring
// sector angle (generated sector angles in the C compatibility view).
const EV = { NONE: 0, ROTATE: 1, TAP: 2, LONGPRESS: 3 };
const SECTOR_PLAY = 21845;
const RING_RADIUS = 130;
const LOG = [
  null,
  [EV.TAP, -10923, RING_RADIUS, 0], // 54613 BAM wraps on the int16 wire
  [EV.TAP, SECTOR_PLAY, RING_RADIUS, 0],
  [EV.ROTATE, 5, 0, 0],
  [EV.LONGPRESS, 0, RING_RADIUS, 0],
  [EV.TAP, 0, RING_RADIUS, 0],
  null,
  null,
  [EV.TAP, 0, RING_RADIUS, 0]
];

const LINE = /^PARITY tick=(\d+) screen=(-?\d+) depth=(-?\d+) seq=(\d+) kind=(\d+) sector=(\d+) action=(\d+) zone=(\d+) target=(\d+) angle=(\d+) steps=(-?\d+) rectick=(\d+) st_screen=(\d+) st_zone=(\d+) st_angle=(\d+) st_seq=(\d+) st_radius=(\d+) st_sector=(\d+) st_target=(\d+) st_action=(\d+) hash=([0-9a-f]{16})$/;
const KEYS = ['tick', 'screen', 'depth', 'seq', 'kind', 'sector', 'action',
  'zone', 'target', 'angle', 'steps', 'rectick', 'st_screen', 'st_zone',
  'st_angle', 'st_seq', 'st_radius', 'st_sector', 'st_target', 'st_action'];

/* The core lane is [0xCD, len, id, width, value...]; ids 16..23 are the eight
 * nav facts. A missing id is a named -1 refusal, never a zero that could pass. */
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

function parseNative(out) {
  const lines = [];
  for (const line of out.split('\n')) {
    if (!line.startsWith('PARITY ')) continue;
    const m = LINE.exec(line);
    assert.ok(m, `unparseable native parity line: ${line}`);
    const row = {};
    KEYS.forEach((key, i) => { row[key] = Number(m[i + 1]); });
    row.hash = m[KEYS.length + 1];
    lines.push(row);
  }
  return lines;
}

const MASK64 = (1n << 64n) - 1n;
function fnv1a(bytes) {
  let h = 14695981039346656037n;
  for (const b of bytes) {
    h = ((h ^ BigInt(b)) * 1099511628211n) & MASK64;
  }
  return h.toString(16).padStart(16, '0');
}

test('native and wasm agree on every tick of the scripted parity log', (t) => {
  const tmpRoot = mkdtempSync(join(tmpdir(), 'leafos-nav-parity-'));
  t.after(() => rmSync(tmpRoot, { recursive: true, force: true }));

  if (!existsSync(WASM_CLANG)) {
    const reason = `wasm compiler missing (${WASM_CLANG})`;
    if (!ci) {
      t.skip(`${reason}; set LEAFOS_WASM_CLANG or run under CI to require it`);
      return;
    }
    assert.fail(reason); // F16: a check that skips under CI is not a check.
  }

  const nativeDir = join(tmpRoot, 'native');
  execFileSync('cmake', ['-S', root, '-B', nativeDir,
    '-DCMAKE_BUILD_TYPE=Release'], { stdio: 'inherit' });
  execFileSync('cmake', ['--build', nativeDir, '--target', 'leafos-nav-tests',
    '-j'], { stdio: 'inherit' });
  const nativeOut = execFileSync(join(nativeDir, 'leafos-nav-tests'),
    ['--parity-log'], { cwd: root, encoding: 'utf8' });
  const native = parseNative(nativeOut);

  const wasmDir = join(tmpRoot, 'wasm');
  execFileSync('node', [join(root, 'scripts', 'build-leafos-wasm.mjs'),
    '--out', wasmDir], { stdio: 'inherit', cwd: root });
  const wasmPath = join(wasmDir, 'leafos-core.wasm');
  assert.ok(existsSync(wasmPath), `fresh wasm module missing: ${wasmPath}`);
  const wasm = new WebAssembly.Instance(new WebAssembly.Module(
    readFileSync(wasmPath)), {}).exports;
  assert.equal(wasm.lk_wasm_init(), 1, 'wasm init carves the static arena');

  let depth = 1; // kestrel depth includes the root; init parks at HOME.
  let lastScreen = HOME;
  const observed = [];
  for (const step of LOG) {
    if (step !== null) {
      wasm.lk_wasm_event(step[0], step[1], step[2], step[3]);
    }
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
    const row = {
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
    };
    observed.push(row);
  }

  for (let i = 0; i < observed.length; i++) {
    for (const key of ['st_sector', 'st_target', 'st_action']) {
      assert.ok(observed[i][key] >= 0, `tick ${i}: ${key} was read from the wasm wire`);
      assert.ok(native[i][key] >= 0, `tick ${i}: ${key} was read from the native wire`);
    }
  }
  const bumps = observed.filter((row) => row.st_action === 1);
  assert.equal(bumps.length, 1, 'one parity tick carried a nonzero generated @action id');
  assert.equal(bumps[0].st_target, 254,
    'the same tick carried the ACTION sentinel');
  assert.equal(native.length, LOG.length, 'native emitted one line per tick');
  assert.equal(observed.length, LOG.length, 'wasm ran one line per tick');
  for (let i = 0; i < LOG.length; i++) {
    assert.deepEqual(observed[i], native[i], `tick ${i} diverged`);
  }
  console.log(`leafos-nav-parity: compared ${observed.length} ticks (native vs wasm)`);
});
