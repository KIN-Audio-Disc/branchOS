// leafos-albatross-player.test.mjs — the SHIPPED guest as an Albatross caller.
//
// The fixture AS sketch proves src/albatross.ts in isolation; this row proves the
// player that actually ships. It compiles src/entry.ts, binds the two doors the
// PLAYING page imports to the native host fixture (noctilio's one authority +
// the leafOS projection), and replays the guest's OWN call log one line at a
// time into that fixture. The leafOS core is a second, independent instance:
// its media pair is deliberately DIFFERENT from the projected one, so a frame
// that moves only when the guest calls the doors cannot pass by drawing the
// core's old facts.
//
// The canonical key belongs to the host, never to a page: the fixture's load
// line is the first line of the replay log and is asserted with the guest's
// calls. UNKNOWN time is a named answer (-1), and the page must fall back to
// the core record instead of printing a measured-looking zero.
import assert from 'node:assert/strict';
import test from 'node:test';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import {
  compileSketch, buildCore, createCore, instantiateSketch, assertShippedImportSet,
  appendStateHost, decodeRecord, frameBytes, RECORDS, rgba, UNBOUND_ALBATROSS
} from '../tools/sketch-host.mjs';
import { parsePageRing } from '../tools/parse-page-ring.mjs';
import { missingTool, root } from './harness.mjs';

const NOCTILIO = join(process.env.LEAFOS_KIN_ENGINES_DIR ??
  join(root, 'third_party', 'kin-engines'), 'noctilio');
const TRANSPORT_C = join(NOCTILIO, 'src', 'core', 'transport.c');
const ADAPTER = join(root, 'tests', 'fixtures', 'albatross_binding.c');
const HOST_C = join(root, 'tests', 'fixtures', 'albatross_as_host.c');
const ENTRY = join(root, 'src', 'entry.ts');
const CC = process.env.CC ?? 'clang';
const ci = /^(1|true|yes|on)$/i.test(process.env.CI ?? '');
const kinEngines = process.env.LEAFOS_KIN_ENGINES_DIR ??
  join(root, 'third_party', 'kin-engines');

const RELEASE_ID = 0x4b494e55;          /* KINU: the fixture's canonical key */
const TRACK_NO = 7;
const PROJECTED_DURATION_MS = 65000;    /* 65 whole seconds at the door */
const PROJECTED_POSITION_MS = 26000;    /* 26 whole seconds at the door */
const CORE_DURATION_S = 30;             /* the core's DIFFERENT answer */
const CORE_POSITION_S = 5;
const SCREEN_PLAYING = 2;
const EV_TAP = 2;                       /* LK_EV_TAP */
const LK_NAV_HIT_SECTOR = 1;
const RING_RADIUS = 130;                /* outside the medallion, in the ring */

/* The shipped guest imports six Albatross doors. A host map must name all six:
 * a door this test does not prove gets an EXPLICIT unbound wrapper, never
 * sketch-host's silent default. `claim` names the doors the test says it bound;
 * assertExactAlbatrossMap refuses a claim that still holds an unbound answer. */
const unboundPingpong = () => ({
  alb_as_pingpong_status: () => UNBOUND_ALBATROSS.alb_as_pingpong_status(),
  alb_as_pingpong_start: () => UNBOUND_ALBATROSS.alb_as_pingpong_start(),
  alb_as_pingpong_stop: () => UNBOUND_ALBATROSS.alb_as_pingpong_stop()
});
const unboundMedia = () => ({
  alb_as_media_duration: () => UNBOUND_ALBATROSS.alb_as_media_duration(),
  alb_as_media_position: () => UNBOUND_ALBATROSS.alb_as_media_position(),
  alb_as_toggle: () => UNBOUND_ALBATROSS.alb_as_toggle()
});
const MEDIA_CLAIM = ['alb_as_media_duration', 'alb_as_media_position', 'alb_as_toggle'];
const PINGPONG_CLAIM = ['alb_as_pingpong_status', 'alb_as_pingpong_start', 'alb_as_pingpong_stop'];

function run(command, args, options = {}) {
  const r = spawnSync(command, args, {
    cwd: root, encoding: 'utf8', maxBuffer: 32 * 1024 * 1024, ...options
  });
  if (r.error) throw r.error;
  return r;
}

function ok(command, args, options = {}) {
  const r = run(command, args, options);
  assert.equal(r.status, 0,
    `${command} ${args.join(' ')} failed:\n${r.stdout ?? ''}\n${r.stderr ?? ''}`);
  assert.equal(r.stderr, '', `${command} wrote to stderr: ${r.stderr}`);
  return r.stdout;
}

const toolchainMissing = missingTool('cmake') || missingTool(CC);

function buildHost(binary, scratch) {
  const buildDir = join(scratch, 'build');
  ok('cmake', ['-S', root, '-B', buildDir, '-DCMAKE_BUILD_TYPE=Release']);
  ok('cmake', ['--build', buildDir, '--target', 'leafos_core', '-j']);
  const include = [
    join(root, 'include'), join(root, 'include', 'leafos'), join(root, 'src'),
    join(root, 'src', 'screens'), join(root, 'tests'), join(root, 'tests', 'fixtures'),
    join(kinEngines, 'gyrfalcon', 'include'),
    join(kinEngines, 'gyrfalcon', 'ops', 'generated'),
    join(kinEngines, 'sepia', 'include'),
    join(kinEngines, 'nautilus', 'include'),
    join(kinEngines, 'morpho', 'include'),
    join(kinEngines, 'pica', 'include'),
    join(kinEngines, 'weaver', 'include'),
    join(NOCTILIO, 'include')
  ].flatMap((dir) => ['-I', dir]);
  const archives = [
    join(buildDir, 'libleafos_core.a'),
    join(buildDir, 'nautilus-build', 'libnautilus.a'),
    '-lm',
    join(buildDir, 'morpho-build', 'libmorpho.a'),
    join(buildDir, 'gfx-build', 'libgyrfalcon.a'),
    join(buildDir, 'pica-build', 'libpica.a'),
    join(buildDir, 'weaver-build', 'libweaver.a'),
    join(buildDir, 'weaver-build', 'libweaver-pica.a')
  ];
  ok(CC, [
    '-std=gnu11', '-Wall', '-Wextra', '-Werror',
    '-ffreestanding', '-fno-builtin', '-Werror=float-conversion',
    '-DLEAFOS_HOST_RESOURCE_STORE=1',
    ...include, HOST_C, ADAPTER, TRANSPORT_C, ...archives, '-o', binary
  ]);
}

/* PLAYING's progression is the RING: one full background ring plus one
 * coloured arc at the same centre/radius. Read both opcodes from the pinned
 * generated ops header; the arc body is [i16 cx][i16 cy][u16 r][u16 a0][u16 a1],
 * so a1 is the sweep the page actually presented. An UNKNOWN pair draws NO
 * arc — no second clock — but the background ring stays. */
const opsWire = readFileSync(
  join(kinEngines, 'kdp', 'ops', 'generated', 'ops_wire.h'), 'utf8');
const opcode = (name) => {
  const m = new RegExp(`#define\\s+GFX_OP_${name}\\s+0x([0-9A-Fa-f]+)U`).exec(opsWire);
  assert.ok(m, `the pinned ops header names ${name}`);
  return Number.parseInt(m[1], 16);
};
const ringOp = opcode('RING');
const arcOp = opcode('ARC');
const motionStateOp = opcode('MOTION_STATE');

function rings(bytes, op, payload) {
  const out = [];
  for (let at = 0; at + 1 + payload <= bytes.length; at++) {
    if (bytes[at] !== op) continue;
    const cx = bytes[at + 1] | (bytes[at + 2] << 8);
    const cy = bytes[at + 3] | (bytes[at + 4] << 8);
    const r = bytes[at + 5] | (bytes[at + 6] << 8);
    const a0 = payload >= 10 ? bytes[at + 7] | (bytes[at + 8] << 8) : 0;
    const a1 = payload >= 10 ? bytes[at + 9] | (bytes[at + 10] << 8) : 0;
    if (cx === 120 && cy === 120) out.push({ r, a0, a1 });
  }
  return out;
}

const progressRings = (bytes) => rings(bytes, ringOp, 6);
const progressArcs = (bytes) => rings(bytes, arcOp, 10);
/* Other pages draw sector arcs at the same radius; only a0 == 0 is the
 * PLAYING sweep that starts at twelve o'clock. */
const playingArcs = (bytes) => progressArcs(bytes).filter((arc) => arc.a0 === 0);

/* The first motion record is the active registry slot; when no slot is active
 * the only record is the transition pseudo-slot (id 255). Read it from the
 * SAME state bytes the guest is handed, never from a second core model. */
const MOTION_RECORD_BYTES = Object.values(RECORDS.motion_state)
  .reduce((n, field) => n + 2 + field.width, 0);
function firstMotionRecord(core) {
  const ptr = core.exports.lk_wasm_state_ptr() >>> 0;
  const len = core.exports.lk_wasm_state_len() | 0;
  const coreLen = core.exports.lk_wasm_state_core_len() | 0;
  assert.ok(len > coreLen + 2, 'the core emitted no motion lane');
  const bytes = new Uint8Array(core.exports.memory.buffer, ptr, len);
  const at = coreLen + bytes[coreLen + 1] + 2;
  assert.equal(bytes[at], motionStateOp, 'the motion lane follows the host lane');
  const fields = decodeRecord('motion_state',
    bytes.subarray(at + 2, at + 2 + MOTION_RECORD_BYTES)).fields;
  const i32 = (b) => (b[0] | (b[1] << 8) | (b[2] << 16) | (b[3] << 24)) | 0;
  return {
    slot: fields.motion_slot[0],
    mask: fields.motion_active_mask[0],
    value: i32(fields.motion_value_q16),
    target: i32(fields.motion_cursor_reset_target_q16),
    to: i32(fields.motion_to_q16),
    duration: fields.motion_duration_ticks[0] | (fields.motion_duration_ticks[1] << 8),
    curve: fields.motion_curve[0],
    generation: fields.motion_cursor_reset_generation[0] |
      (fields.motion_cursor_reset_generation[1] << 8)
  };
}

function generationOf(core) { return firstMotionRecord(core).generation; }

function transitionOf(core) {
  const ptr = core.exports.lk_wasm_state_ptr() >>> 0;
  const len = core.exports.lk_wasm_state_len() | 0;
  const coreLen = core.exports.lk_wasm_state_core_len() | 0;
  const bytes = new Uint8Array(core.exports.memory.buffer, ptr, len);
  const hostLen = bytes[coreLen + 1] + 2;
  const { fields } = decodeRecord('motion_state',
    bytes.subarray(coreLen + hostLen + 2));
  const read32 = (b) => (b[0] | (b[1] << 8) | (b[2] << 16) | (b[3] << 24)) | 0;
  return {
    active: fields.transition_active[0],
    from: fields.transition_from[0],
    to: fields.transition_to[0],
    prog: read32(fields.transition_prog_q16)
  };
}

/* 144 degrees over 60 core ticks at 30 Hz presentation. The sampler truncates
 * elapsed<<16 / 60 BEFORE scaling the 144-degree delta, just as the shipped
 * player's own animation row does. */
/* The pinned LINEAR sampler starts a retarget from the slot's CURRENT value,
 * so a later sample ramps from the jumped target, not from zero. */
const rampBam = (frame, fromDegrees, toDegrees) => {
  const elapsed = 2 * frame;
  const fraction = elapsed >= 60 ? 65536 : Math.floor((elapsed * 65536) / 60);
  const from = fromDegrees * 65536;
  const delta = (toDegrees - fromDegrees) * 65536;
  return Math.floor((from + Math.floor((delta * fraction) / 65536)) / 360);
};
const targetBam = (degrees) => Math.floor((degrees * 65536) / 360);
/* The target the CORE will publish for a seek: the page must draw exactly
 * this arc on the gesture frame, not the interrupted slot's stale value. */
const seekedDegrees = (core) => {
  const dur = core.exports.lk_wasm_media_duration();
  const pos = core.exports.lk_wasm_media_position();
  assert.ok(dur > 0, 'the seek proof needs a known duration');
  return Math.min(359, Math.floor((360 * pos) / dur));
};

test('the shipped PLAYING page reads only the projection and refuses UNKNOWN', async (t) => {
  const scratch = mkdtempSync(join(tmpdir(), 'leafos-albatross-player-'));
  t.after(() => rmSync(scratch, { recursive: true, force: true }));

  if (toolchainMissing) {
    const reason = `cmake + ${CC} are required to replay the shipped guest's doors`;
    if (ci) assert.fail(`${reason} — under CI=true this gate must fail, never skip`);
    t.skip(`${reason}; skipped locally`);
    return;
  }
  for (const file of [TRANSPORT_C, ADAPTER, HOST_C, ENTRY]) {
    assert.ok(existsSync(file), `the shipped-player proof is missing a source: ${file}`);
  }

  const binary = join(scratch, 'albatross-player-host');
  buildHost(binary, scratch);

  const wasm = compileSketch(ENTRY, 'albatross-player');
  const module = new WebAssembly.Module(readFileSync(wasm));
  assertShippedImportSet(module);
  const albatrossImports = WebAssembly.Module.imports(module)
    .filter((i) => i.module === 'albatross').map((i) => i.name).sort();
  assert.deepEqual(albatrossImports,
    ['alb_as_media_duration', 'alb_as_media_position', 'alb_as_pingpong_start',
     'alb_as_pingpong_status', 'alb_as_pingpong_stop', 'alb_as_toggle'],
    'the shipped guest must import the three PLAYING doors and the three SETTINGS ping-pong doors');

  const core = await createCore(buildCore(join(scratch, 'core')));
  assert.equal(core.exports.lk_wasm_screen_req(SCREEN_PLAYING), 0, 'PLAYING requested');
  assert.equal(core.exports.lk_wasm_playing(), 1, 'the core starts in PLAYING');
  core.exports.lk_wasm_media_set(CORE_DURATION_S, CORE_POSITION_S);
  /* The page transition is a device-side fade-out then fade-in. Wait for the
   * destination page to be the one on screen before pinning its door calls. */
  for (let i = 0; i < 31; i++) core.exports.lk_wasm_tick();
  appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
  assert.equal(core.exports.lk_wasm_media_duration(), CORE_DURATION_S,
    'the core kept its own different duration');

  const loadLine = `load ${RELEASE_ID} ${TRACK_NO} ${PROJECTED_DURATION_MS} ${PROJECTED_POSITION_MS}`;
  const guestCalls = [];
  const fixtureLog = [];
  const answers = {};

  function replay() {
    const input = `${fixtureLog.map((line) => `${line}\n`).join('')}`;
    const r = run(binary, [], { input });
    assert.equal(r.status, 0,
      `the native host refused the shipped guest's call log:\n${input}\n${r.stderr ?? ''}`);
    assert.equal(r.stderr, '', `the native host wrote to stderr: ${r.stderr}`);
    const lines = r.stdout.trim().split('\n');
    assert.equal(lines.length, 1, 'the host must answer one scalar per door call');
    const parts = lines[0].split(' ');
    const value = Number(parts[1]);
    assert.ok(Number.isInteger(value), `the host answered ${lines[0]}`);
    return value;
  }

  function bind(name, line) {
    return () => {
      guestCalls.push(line);
      fixtureLog.push(line);
      const value = replay();
      answers[line] = value;
      return value;
    };
  }

  /* The key is installed by the host fixture BEFORE any guest call. Replaying
   * the load first means a page that invented a different key, or read the
   * core's media instead of the doors, cannot produce the expected frame. */
  fixtureLog.push(loadLine);
  const sketch = await instantiateSketch(module, core, undefined, {
    albatross: {
      ...unboundPingpong(),
      alb_as_media_duration: bind('media_duration', 'media_duration'),
      alb_as_media_position: bind('media_position', 'media_position'),
      alb_as_toggle: () => assert.fail('a draw-only frame must not flip transport')
    },
    claim: MEDIA_CLAIM
  });
  const x = sketch.exports;
  const len = x.present(2);
  assert.ok(len > 0, 'the shipped guest emitted no ops');
  assert.equal(x.overflow(), 0, 'the shipped guest overflowed its op arena');
  assert.equal(x.active_sketch(), 2, 'PLAYING was the active sketch');

  assert.deepEqual(guestCalls, ['media_duration', 'media_position'],
    'the shipped page did not call BOTH projection time doors, in order');
  assert.deepEqual(fixtureLog,
    [loadLine, 'media_duration', 'media_position'],
    'the canonical key and the guest calls must replay exactly, in that order');
  assert.deepEqual(answers, { media_duration: 65, media_position: 26 },
    'the one authority did not project 65 s / 26 s into the two doors');
  const frames = frameBytes(sketch, len);
  assert.deepEqual(progressRings(frames), [{ r: 116, a0: 0, a1: 0 }],
    'PLAYING drew one full background ring at the navigation radius');
  assert.deepEqual(progressArcs(frames), [],
    'the first frame COMMANDS the tween from the drawn state; it does not jump');
  assert.equal(sketch.crossings.byName.lk_wasm_motion_to, 1,
    'the first sampled position commissioned slot 0 after the draw');

  /* The one sampled position is a 60-tick LINEAR tween in the core, presented
   * every two ticks. Drive two lk_tick calls per present and read the ARC end
   * the guest actually emitted: 26/65 -> 144 degrees -> 26214 BAM16, advanced
   * by 2.4 degrees per tick (873 BAM16 per 30 Hz frame). The final frame is
   * drawn from the page's target latch after slot 0 settles and leaves the
   * motion lane. */
  const animated = [];
  const expectedBam = (frame) => {
    const elapsed = 2 * frame;
    /* The sampler truncates elapsed<<16 / duration BEFORE it scales the
     * delta; 144<<16 is an exact number of whole Q16 degrees, so the
     * second truncation is simply 144 * that Q16 fraction. */
    const fraction = elapsed >= 60 ? 65536 : Math.floor((elapsed * 65536) / 60);
    return Math.floor((144 * fraction) / 360);
  };
  for (let frame = 1; frame <= 30; frame++) {
    const before = guestCalls.length;
    core.exports.lk_wasm_tick();
    core.exports.lk_wasm_tick();
    appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
    const lenFrame = x.present(2 + 2 * frame);
    assert.ok(lenFrame > 0, `animation frame ${frame} emitted no ops`);
    assert.deepEqual(guestCalls.slice(before),
      ['media_duration', 'media_position'],
      `frame ${frame} read the projection once per door, not a second clock`);
    const arcs = progressArcs(frameBytes(sketch, lenFrame));
    assert.equal(arcs.length, 1, `frame ${frame} drew no single progress arc`);
    assert.equal(arcs[0].a1, expectedBam(frame),
      `frame ${frame}: BAM16 ${arcs[0].a1} is not the LINEAR sample`);
    animated.push(arcs[0].a1);
  }
  assert.deepEqual(animated.slice(0, 3), [873, 1747, 2621],
    'the first three 30 Hz frames are 4.8-degree steps, not a 1 Hz snap');
  assert.equal(animated[29], 26214, 'frame 30 settles at the existing whole-second endpoint');
  assert.equal(new Set(animated).size, 30,
    'two presentation frames reported the same arc end');
  assert.equal(sketch.crossings.byName.lk_wasm_motion_to, 1,
    'one new authority sample commissioned one tween');
  assert.equal(sketch.crossings.byName.lk_wasm_motion_cancel ?? 0, 0,
    'a still-playing single sample never cancels the tween');

  const pageSource = readFileSync(join(root, 'src', 'pages', 'playing.ts'), 'utf8');
  assert.ok(!pageSource.includes('world.mediaDur') && !pageSource.includes('world.mediaPos'),
    'the page must not mix a second media clock into the projection');
  assert.match(pageSource, /name == "next"\) alb\.next\(\)/,
    'NEXT is assigned to the Albatross transport, not the raw queue door');
  assert.match(pageSource, /name == "prev"\) alb\.prev\(\)/,
    'PREV is assigned to the same transport');
  assert.ok(!pageSource.includes('resetPending'),
    'the page keeps no page-local reset latch');
  assert.match(pageSource, /motionStateMotionCursorResetTargetQ16/,
    'a reset frame reads the generation-scoped id-49 target');
  assert.doesNotMatch(pageSource, /lastTargetQ16\s*=\s*liveQ16/,
    'a reset frame must not latch the generic motion_value_q16');
  assert.ok(!pageSource.includes('motionTo(PROGRESS_SLOT, 0, 1'),
    'the page never issues the core-owned reset command');
  assert.match(pageSource, /private drawTrack\([\s\S]*?resetTransform\(\)[\s\S]*?\.ring\(/,
    'the full track ring resets the inherited label transform before drawing');
  assert.match(pageSource, /private drawProgress\([\s\S]*?resetTransform\(\)[\s\S]*?\.arc\(/,
    'the progress sweep resets the same transform before drawing');
  const bridge = readFileSync(join(root, 'src', 'wasm_bridge.c'), 'utf8');
  assert.match(bridge, /lk_wasm_queue_next[\s\S]*?lk_pb_step\(g_core, 1\)/,
    'the guest step door runs the same playback state machine as a tap');
  assert.match(bridge, /lk_wasm_queue_prev[\s\S]*?lk_pb_step\(g_core, -1\)/,
    'and the same machine handles PREV');

  /* A host that did not bind the authority answers UNKNOWN, and the shipped
   * page must draw no measured position at all. */
  const unboundLog = [];
  const unboundCalls = [];
  const unboundAnswer = {};
  const unbound = await instantiateSketch(module, core, undefined, {
    albatross: {
      alb_as_media_duration: () => {
        unboundCalls.push('media_duration');
        unboundLog.push('media_duration');
        const r = run(binary, [], { input: `${unboundLog.join('\n')}\n` });
        assert.equal(r.status, 0, `the unbound replay failed:\n${r.stderr ?? ''}`);
        const value = Number(r.stdout.trim().split(' ')[1]);
        unboundAnswer.duration = value;
        return value;
      },
      alb_as_media_position: () => {
        unboundCalls.push('media_position');
        assert.fail('an UNKNOWN duration must not be followed by a position read');
      },
      alb_as_toggle: () => assert.fail('a draw-only frame must not flip transport'),
      ...unboundPingpong()
    },
    claim: []
  });
  const unboundLen = unbound.exports.present(2);
  assert.ok(unboundLen > 0, 'the unbound guest emitted no ops');
  assert.equal(unboundAnswer.duration, -1, 'an unbound host answers UNKNOWN, not 0');
  assert.deepEqual(unboundCalls, ['media_duration'],
    'the page must refuse the UNKNOWN pair without asking for a position');
  assert.deepEqual(unboundLog, ['media_duration'],
    'no canonical load and no time projection happened on the unbound path');
  const unboundFrames = frameBytes(unbound, unboundLen);
  assert.equal(progressRings(unboundFrames).length, 1,
    'the background ring is always present');
  assert.deepEqual(progressArcs(unboundFrames), [],
    'UNKNOWN time is a named refusal, never a core-media fallback');
  assert.equal(core.exports.lk_wasm_media_duration(), CORE_DURATION_S,
    'the core kept its own time; the page simply did not read it');

  console.log(`ALBATROSS_PLAYER guest=${guestCalls.length} calls, ` +
              `fixture=${fixtureLog.length} lines, unbound=${unboundCalls.length} call, ` +
              `keys=${RELEASE_ID}/${TRACK_NO}, source=${ENTRY}, ` +
              `animation=${animated.length} frames (${animated.slice(0, 3).join(',')}...` +
              `${animated[animated.length - 1]})`);
});

test('core-owned cursor jumps PLAYING progress to the seeked position and ramps on a later sample', async (t) => {
  const scratch = mkdtempSync(join(tmpdir(), 'leafos-albatross-reset-'));
  t.after(() => rmSync(scratch, { recursive: true, force: true }));

  if (toolchainMissing) {
    const reason = `cmake + ${CC} are required to build the core for the reset gestures`;
    if (ci) assert.fail(`${reason} — under CI=true this gate must fail, never skip`);
    t.skip(`${reason}; skipped locally`);
    return;
  }
  assert.ok(existsSync(ENTRY), `the reset-gesture proof is missing a source: ${ENTRY}`);
  const corePath = buildCore(join(scratch, 'core'));

  const playingFile = join(root, 'src', 'pages', 'playing.ts');
  const declared = parsePageRing(readFileSync(playingFile, 'utf8'), playingFile);
  const wasm = compileSketch(ENTRY, 'albatross-reset');
  const module = new WebAssembly.Module(readFileSync(wasm));
  assertShippedImportSet(module);
  /* Both seek gestures are accepted on a core with a KNOWN duration: the
   * position must move before the jump can be derived. NEXT/PREV acceptances
   * are proved in the C transport gate; on this fixture they are refusals. */
  const resetTargets = ['@ff', '@rewind'];
  const observed = [];

  for (const target of resetTargets) {
    const sector = declared.targets.indexOf(target);
    assert.ok(sector >= 0, `the PLAYING ring has no ${target} sector`);
    const core = await createCore(corePath);
    assert.equal(core.exports.lk_wasm_screen_req(SCREEN_PLAYING), 0, 'PLAYING requested');
    /* media_set derives a live seek of 102, so BOTH directions have room
     * to move: FF to 134, REWIND to 70. Neither needs a pre-seed write. */
    core.exports.lk_wasm_media_set(PROJECTED_DURATION_MS / 1000, PROJECTED_POSITION_MS / 1000);
    for (let i = 0; i < 31; i++) core.exports.lk_wasm_tick();
    appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });

    /* The crossing spy records the ARGUMENTS: the page must NOT command a
     * jump of its own. Only the ordinary sample and the later genuine sample
     * may call motionTo, both before the arc they command. */
    const commands = [];
    const spied = {
      ...core,
      exports: {
        ...core.exports,
        lk_wasm_motion_to: (...args) => {
          commands.push(args);
          return core.exports.lk_wasm_motion_to(...args);
        }
      }
    };
    /* The projection reads the SAME core the gesture moves: the page's
     * lastSample latch must name the new seeked position on the jump frame. */
    let override = null;
    const sketch = await instantiateSketch(module, spied, undefined, {
      albatross: {
        ...unboundPingpong(),
        alb_as_media_duration: () => PROJECTED_DURATION_MS / 1000,
        alb_as_media_position: () => override ?? core.exports.lk_wasm_media_position(),
        alb_as_toggle: () => assert.fail(`${target} must not flip transport`)
      },
      claim: MEDIA_CLAIM
    });
    const x = sketch.exports;

    /* Commission the ordinary 26/65 -> 144-degree tween, then let two core
     * ticks put it mid-flight before the ring gesture lands. */
    const firstLen = x.present(2);
    assert.ok(firstLen > 0, `${target}: the first present emitted no ops`);
    assert.deepEqual(progressArcs(frameBytes(sketch, firstLen)), [],
      `${target}: the commissioning frame must not jump to the target`);
    assert.deepEqual(commands, [[0, 144 << 16, 60, 0]],
      `${target}: the ordinary sample must commission one 60-tick LINEAR tween`);
    core.exports.lk_wasm_tick();
    core.exports.lk_wasm_tick();
    appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
    const midArcs = progressArcs(frameBytes(sketch, x.present(4)));
    assert.equal(midArcs.length, 1, `${target}: no mid-tween arc to interrupt`);
    assert.equal(midArcs[0].a1, rampBam(1, 0, 144),
      `${target}: the interrupted arc is not the expected 30 Hz sample`);

    /* lk_wasm_event takes the angle as a SIGNED i16: the last two sectors
     * cross the door as negative BAM16 offsets, not as 43691/54613, which
     * would saturate to 32767 and hit SELECT instead. */
    const bam = declared.angles[sector];
    const tapAngle = bam > 32767 ? bam - 65536 : bam;
    core.exports.lk_wasm_event(EV_TAP, tapAngle, RING_RADIUS, 0);
    core.exports.lk_wasm_tick();
    appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
    const stale = firstMotionRecord(core);
    assert.equal(stale.slot, 0, `${target}: the captured state lost slot 0`);
    assert.ok(stale.value > 0, `${target}: the captured slot has no old value to override`);
    const beforeCommands = commands.length;
    const beforeGen = generationOf(core);
    const beforePos = core.exports.lk_wasm_media_position();
    const jumpArcs = progressArcs(frameBytes(sketch, x.present(6)));
    const degrees = seekedDegrees(core);
    assert.notEqual(core.exports.lk_wasm_media_position(), beforePos,
      `${target}: the accepted seek did not move the tab`);
    assert.equal(jumpArcs.length, 1, `${target}: the jump frame drew no arc`);
    assert.equal(jumpArcs[0].a1, targetBam(degrees),
      `${target}: the jump frame drew the stale ${stale.value} Q16 slot`);
    assert.ok(jumpArcs[0].a1 > 0, `${target}: the seeked target is not a non-zero arc`);
    const published = firstMotionRecord(core);
    assert.equal(published.target, degrees << 16,
      `${target}: the command frame did not publish the id-49 Q16 target`);
    assert.equal(published.generation, beforeGen + 1,
      `${target}: generation and target are not one published pair`);
    assert.equal(commands.length, beforeCommands,
      `${target}: the page commanded a tween instead of drawing the core jump`);
    assert.equal(generationOf(core), beforeGen + 1,
      `${target}: the accepted command did not bump the generation`);

    /* Two core ticks later the jump has left the motion lane and the same
     * position is STILL the sample: no stale ramp may be commissioned. */
    core.exports.lk_wasm_tick();
    core.exports.lk_wasm_tick();
    appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
    const cleared = firstMotionRecord(core);
    assert.notEqual(cleared.slot, 0, `${target}: slot 0 is still active after the jump`);
    assert.equal(cleared.mask & 1, 0, `${target}: the jumped slot is still active`);
    const stableArcs = progressArcs(frameBytes(sketch, x.present(8)));
    assert.equal(stableArcs[0]?.a1, targetBam(degrees),
      `${target}: the unchanged sample lost the jumped arc`);
    assert.equal(commands.length, beforeCommands,
      `${target}: an unchanged position commissioned a stale ramp`);

    /* A later GENUINE position sample may animate LINEAR/30 Hz from the
     * jumped target, not from zero and not from the interrupted slot. */
    override = 45;
    const laterDegrees = Math.floor((360 * override) / 65);
    const freshLen = x.present(10);
    const freshArcs = progressArcs(frameBytes(sketch, freshLen));
    assert.equal(freshArcs[0]?.a1, targetBam(degrees),
      `${target}: the sample frame drew before commissioning the new tween`);
    assert.deepEqual(commands[commands.length - 1],
      [0, laterDegrees << 16, 60, 0],
      `${target}: the later sample did not start a 60-tick LINEAR ramp`);
    const ramp = [];
    for (let frame = 1; frame <= 30; frame++) {
      core.exports.lk_wasm_tick();
      core.exports.lk_wasm_tick();
      appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
      const arcs = progressArcs(frameBytes(sketch, x.present(10 + 2 * frame)));
      assert.equal(arcs.length, 1, `${target}: ramp frame ${frame} drew no arc`);
      assert.equal(arcs[0].a1, rampBam(frame, degrees, laterDegrees),
        `${target}: ramp frame ${frame} is not the LINEAR sample from the jump`);
      ramp.push(arcs[0].a1);
    }
    assert.equal(ramp[29], targetBam(laterDegrees),
      `${target}: the ramp does not settle at the later sample`);
    assert.equal(commands.length, beforeCommands + 1,
      `${target}: exactly one fresh ramp followed the core-owned jump`);
    observed.push(`${target.slice(1)}=${beforePos}->` +
                  `${core.exports.lk_wasm_media_position()}` +
                  `:${degrees}deg:${jumpArcs[0].a1}:${ramp[0]}`);
  }

  console.log(`ALBATROSS_JUMP ${resetTargets.length} gestures, ` +
              `pos:degrees:arc:first-ramp ${observed.join(' ')}`);
});

test('the first presentation observes a pre-existing FF jump and snaps to its id-49 target', async (t) => {
  const scratch = mkdtempSync(join(tmpdir(), 'leafos-first-observation-'));
  t.after(() => rmSync(scratch, { recursive: true, force: true }));

  if (toolchainMissing) {
    const reason = `cmake + ${CC} are required to build the core for the first observation`;
    if (ci) assert.fail(`${reason} — under CI=true this gate must fail, never skip`);
    t.skip(`${reason}; skipped locally`);
    return;
  }
  const core = await createCore(buildCore(join(scratch, 'core')));
  assert.equal(core.exports.lk_wasm_screen_req(SCREEN_PLAYING), 0, 'PLAYING requested');
  core.exports.lk_wasm_media_set(PROJECTED_DURATION_MS / 1000, PROJECTED_POSITION_MS / 1000);
  for (let i = 0; i < 31; i++) core.exports.lk_wasm_tick();

  /* The FF gesture lands BEFORE the first present: generation 1 is the first
   * value CursorPresentation ever observes, so a baseline-only observe would
   * swallow it. Use the seek door directly so no un-consumed nav hit is left
   * for the first present to dispatch a SECOND gesture. */
  core.exports.lk_wasm_seek_set(core.exports.lk_wasm_seek() + 32);
  core.exports.lk_wasm_tick();
  appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
  const published = firstMotionRecord(core);
  assert.equal(published.generation, 1, 'FF bumped generation before any present');
  const degrees = seekedDegrees(core);
  assert.equal(published.target, degrees << 16,
    'the id-49 target was published with the first generation');

  const commands = [];
  const spied = {
    ...core,
    exports: {
      ...core.exports,
      lk_wasm_motion_to: (...args) => {
        commands.push(args);
        return core.exports.lk_wasm_motion_to(...args);
      }
    }
  };
  const module = new WebAssembly.Module(readFileSync(compileSketch(ENTRY, 'first-observation')));
  assertShippedImportSet(module);
  const sketch = await instantiateSketch(module, spied, undefined, {
    albatross: {
      ...unboundPingpong(),
      alb_as_media_duration: () => PROJECTED_DURATION_MS / 1000,
      alb_as_media_position: () => core.exports.lk_wasm_media_position(),
      alb_as_toggle: () => assert.fail('a presentation must not flip transport')
    },
    claim: MEDIA_CLAIM
  });
  const len = sketch.exports.present(2);
  assert.ok(len > 0, 'the first present emitted no ops');
  const arcs = progressArcs(frameBytes(sketch, len));
  assert.equal(arcs.length, 1, 'the first frame drew no progress arc');
  assert.equal(arcs[0].a1, targetBam(degrees),
    'the first observation swallowed the pre-existing jump');
  assert.deepEqual(commands, [], 'the first observation issued no motionTo');
  console.log(`FIRST_OBSERVATION gen=${published.generation} target=${published.target} ` +
              `degrees=${degrees} arc=${arcs[0].a1} motionTo=${commands.length}`);
});

test('an accepted no-delta seek publishes no jump and draws no arc', async (t) => {
  const scratch = mkdtempSync(join(tmpdir(), 'leafos-no-delta-seek-'));
  t.after(() => rmSync(scratch, { recursive: true, force: true }));

  if (toolchainMissing) {
    const reason = `cmake + ${CC} are required to build the core for the no-delta seek`;
    if (ci) assert.fail(`${reason} — under CI=true this gate must fail, never skip`);
    t.skip(`${reason}; skipped locally`);
    return;
  }
  const core = await createCore(buildCore(join(scratch, 'core')));
  assert.equal(core.exports.lk_wasm_screen_req(SCREEN_PLAYING), 0, 'PLAYING requested');
  /* A one-second track maps many seek steps onto the SAME whole second. */
  core.exports.lk_wasm_media_set(1, 0);
  for (let i = 0; i < 31; i++) core.exports.lk_wasm_tick();
  appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });

  const commands = [];
  const spied = {
    ...core,
    exports: {
      ...core.exports,
      lk_wasm_motion_to: (...args) => {
        commands.push(args);
        return core.exports.lk_wasm_motion_to(...args);
      }
    }
  };
  const module = new WebAssembly.Module(readFileSync(compileSketch(ENTRY, 'no-delta-seek')));
  assertShippedImportSet(module);
  const sketch = await instantiateSketch(module, spied, undefined, {
    albatross: {
      ...unboundPingpong(),
      alb_as_media_duration: () => 1,
      alb_as_media_position: () => 0,
      alb_as_toggle: () => assert.fail('a seek must not flip transport')
    },
    claim: MEDIA_CLAIM
  });
  const x = sketch.exports;
  assert.ok(x.present(2) > 0, 'the commissioning frame emitted no ops');
  assert.deepEqual(commands, [[0, 0, 60, 0]],
    'the ordinary zero sample commissioned one tween');
  core.exports.lk_wasm_tick();
  core.exports.lk_wasm_tick();
  appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
  assert.ok(x.present(4) > 0, 'the settled frame emitted no ops');

  const before = firstMotionRecord(core);
  const seekBefore = core.exports.lk_wasm_seek();
  const genBefore = before.generation;
  core.exports.lk_wasm_seek_set(seekBefore + 32);
  core.exports.lk_wasm_tick();
  appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
  const after = firstMotionRecord(core);
  const pos = core.exports.lk_wasm_media_position();
  assert.equal(core.exports.lk_wasm_seek(), 32, 'the in-range seek was accepted');
  assert.equal(pos, 0, 'the short track stayed at the same measured second');
  assert.equal(after.generation, genBefore, 'no-delta seek bumped the generation');
  assert.equal(after.target, before.target, 'no-delta seek published a new id-49 target');
  assert.deepEqual(progressArcs(frameBytes(sketch, x.present(6))), [],
    'no-delta seek snapped a progress arc');
  assert.equal(commands.length, 1, 'no-delta seek commissioned a tween');
  console.log(`NO_DELTA_SEEK seek=${seekBefore}->32 pos=0->${pos} ` +
              `generation=${genBefore}->${after.generation} target=${after.target}`);
});

test('the generation latch outranks hidden layers, crossfades, pause and repeats', async (t) => {
  const scratch = mkdtempSync(join(tmpdir(), 'leafos-generation-latch-'));
  t.after(() => rmSync(scratch, { recursive: true, force: true }));

  if (toolchainMissing) {
    const reason = `cmake + ${CC} are required to build the core for the generation latch`;
    if (ci) assert.fail(`${reason} — under CI=true this gate must fail, never skip`);
    t.skip(`${reason}; skipped locally`);
    return;
  }
  const corePath = buildCore(join(scratch, 'core'));
  const declared = parsePageRing(readFileSync(join(root, 'src', 'pages', 'playing.ts'), 'utf8'),
    join(root, 'src', 'pages', 'playing.ts'));
  const module = new WebAssembly.Module(readFileSync(compileSketch(ENTRY, 'generation-latch')));
  const host = (core, layers = 0x01010101) => appendStateHost(core, {
    bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN', layers
  });

  async function open() {
    const core = await createCore(corePath);
    assert.equal(core.exports.lk_wasm_screen_req(SCREEN_PLAYING), 0, 'PLAYING requested');
    /* FF needs a known duration for the core to derive the seeked target. */
    core.exports.lk_wasm_media_set(PROJECTED_DURATION_MS / 1000, PROJECTED_POSITION_MS / 1000);
    for (let i = 0; i < 31; i++) core.exports.lk_wasm_tick();
    appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
    const commands = [];
    const cancels = [];
    const spied = {
      ...core,
      exports: {
        ...core.exports,
        lk_wasm_motion_to: (...args) => {
          commands.push(args);
          return core.exports.lk_wasm_motion_to(...args);
        },
        lk_wasm_motion_cancel: (...args) => {
          cancels.push(args);
          return core.exports.lk_wasm_motion_cancel(...args);
        }
      }
    };
    const calls = { duration: 0, position: 0, toggle: 0 };
    const projection = { unknown: false, unknownPosition: false, override: null };
    const sketch = await instantiateSketch(module, spied, undefined, {
      albatross: {
        alb_as_media_duration: () => {
          calls.duration++;
          return projection.unknown ? -1 : PROJECTED_DURATION_MS / 1000;
        },
        alb_as_media_position: () => {
          calls.position++;
          if (projection.unknownPosition) return -1;
          return projection.override ?? core.exports.lk_wasm_media_position();
        },
        alb_as_toggle: () => { calls.toggle++; return 1; },
        ...unboundPingpong()
      },
      claim: MEDIA_CLAIM
    });
    const s = { core, sketch, x: sketch.exports, commands, cancels, calls, projection };
    assert.deepEqual(playingArcs(frameBytes(sketch, s.x.present(2))), [],
      'the commissioning frame draws no jump');
    assert.deepEqual(commands, [[0, 144 << 16, 60, 0]],
      'the ordinary sample commissioned one 60-tick LINEAR ramp');
    core.exports.lk_wasm_tick();
    core.exports.lk_wasm_tick();
    appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
    const mid = playingArcs(frameBytes(sketch, s.x.present(4)));
    assert.equal(mid[0]?.a1, rampBam(1, 0, 144), 'the interrupted ramp is mid-flight');
    return s;
  }

  function tap(s, target, layers = 0x01010101) {
    const sector = declared.targets.indexOf(target);
    assert.ok(sector >= 0, `PLAYING has no ${target} sector`);
    const bam = declared.angles[sector];
    const tapAngle = bam > 32767 ? bam - 65536 : bam;
    s.core.exports.lk_wasm_event(EV_TAP, tapAngle, RING_RADIUS, 0);
    s.core.exports.lk_wasm_tick();
    host(s.core, layers);
  }

  /* An unchanged position after a core jump holds the published target:
   * the page must not commission a ramp from a stale sample. */
  function expectHeld(s, tick, degrees, commandCount) {
    s.core.exports.lk_wasm_tick();
    s.core.exports.lk_wasm_tick();
    host(s.core);
    const arcs = playingArcs(frameBytes(s.sketch, s.x.present(tick)));
    assert.equal(arcs[0]?.a1, targetBam(degrees),
      'the unchanged sample holds the jumped target');
    assert.equal(s.commands.length, commandCount,
      'an unchanged position commissioned no stale ramp');
  }

  /* A genuine later position sample draws the held target FIRST, commissions
   * one 60-tick LINEAR ramp from it, then advances at 30 Hz. */
  function expectRamp(s, tick, fromDegrees, toDegrees, commandCount) {
    s.core.exports.lk_wasm_tick();
    s.core.exports.lk_wasm_tick();
    host(s.core);
    const first = playingArcs(frameBytes(s.sketch, s.x.present(tick)));
    assert.equal(first[0]?.a1, targetBam(fromDegrees),
      'the sample frame still draws the held target');
    assert.deepEqual(s.commands.at(-1), [0, toDegrees << 16, 60, 0],
      'the next ordinary sample commissions a 60-tick LINEAR ramp');
    assert.equal(s.commands.length, commandCount, 'exactly one new ramp was commissioned');
    s.core.exports.lk_wasm_tick();
    s.core.exports.lk_wasm_tick();
    host(s.core);
    const arcs = playingArcs(frameBytes(s.sketch, s.x.present(tick + 2)));
    assert.equal(arcs[0]?.a1, rampBam(1, fromDegrees, toDegrees),
      'the fresh ramp advances LINEAR from the held target');
  }

  /* 1. A hidden IND layer cannot swallow the generation: the event is held
   * centrally until the indicator is shown again, and no stale ramp is
   * commissioned on the hidden frame. */
  {
    const s = await open();
    const gen = generationOf(s.core);
    const commands = s.commands.length;
    host(s.core, 0x00010101);
    tap(s, '@ff', 0x00010101);
    assert.deepEqual(playingArcs(frameBytes(s.sketch, s.x.present(6))), [],
      'a hidden indicator emits no sweep at all');
    const degrees = seekedDegrees(s.core);
    assert.equal(generationOf(s.core), gen + 1, 'the core accepted the hidden gesture');
    assert.equal(s.commands.length, commands, 'the hidden frame commanded no stale ramp');
    host(s.core);
    const arcs = playingArcs(frameBytes(s.sketch, s.x.present(8)));
    assert.equal(arcs[0]?.a1, targetBam(degrees),
      'the first visible frame after the jump draws its published target');
    assert.equal(s.commands.length, commands, 'the observed jump frame issued no motionTo');
    expectHeld(s, 10, degrees, commands);
  }

  /* 2. A crossfade can present another page on the gesture frame: no PLAYING
   * time doors are called, but the generation is still observed centrally and
   * applies when PLAYING is presented again. */
  {
    const s = await open();
    assert.equal(s.core.exports.lk_wasm_screen_req(0), 0, 'HOME requested');
    for (let i = 0; i < 32; i++) s.core.exports.lk_wasm_tick();
    host(s.core);
    assert.equal(s.core.exports.lk_wasm_screen(), 0, 'HOME settled');
    /* Re-enter PLAYING: the core switches the route at once, while the
     * first half of the crossfade still PRESENTS the page being left. */
    assert.equal(s.core.exports.lk_wasm_screen_req(SCREEN_PLAYING), 0,
      'PLAYING re-entered');
    for (let i = 0; i < 8; i++) s.core.exports.lk_wasm_tick();
    host(s.core);
    const tr = transitionOf(s.core);
    assert.equal(tr.active, 1, 'the crossfade is live');
    assert.equal(tr.from, 0, 'HOME is the page being presented');
    assert.equal(tr.to, SCREEN_PLAYING, 'PLAYING is the route and the action owner');
    assert.ok(tr.prog < 32768, 'the fade has not reached its midpoint');
    assert.equal(s.core.exports.lk_wasm_screen(), SCREEN_PLAYING,
      'the route still belongs to the page that owns the action');
    const gen = generationOf(s.core);
    const commands = s.commands.length;
    const calls = s.calls.duration;
    tap(s, '@ff');
    assert.deepEqual(playingArcs(frameBytes(s.sketch, s.x.present(6))), [],
      'the crossfade frame drew no PLAYING sweep');
    const degrees = seekedDegrees(s.core);
    assert.equal(s.calls.duration, calls, 'the other page was presented, not PLAYING');
    assert.equal(generationOf(s.core), gen + 1, 'the core jumped during the crossfade');
    assert.equal(s.commands.length, commands, 'no stale ramp crossed the fade');
    /* Wait for the crossfade to finish: the held notice applies when PLAYING
     * is actually presented again, not while HOME is still on screen. */
    for (let i = 0; i < 64; i++) s.core.exports.lk_wasm_tick();
    host(s.core);
    const arcs = playingArcs(frameBytes(s.sketch, s.x.present(8)));
    assert.equal(arcs[0]?.a1, targetBam(degrees),
      'the held generation draws the published target on the first PLAYING frame');
    assert.equal(s.commands.length, commands, 'the crossfade did not resurrect an old ramp');
    expectHeld(s, 10, degrees, commands);
  }

  /* 3. PAUSE and an UNKNOWN duration on the jump frame must not cancel the
   * accepted jump: the generation branch runs before both refusal paths. */
  {
    const s = await open();
    s.projection.unknown = true;
    s.core.exports.lk_wasm_toggle_play();
    assert.equal(s.core.exports.lk_wasm_playing(), 0, 'the core is paused');
    const gen = generationOf(s.core);
    const commands = s.commands.length;
    tap(s, '@ff');
    const arcs = playingArcs(frameBytes(s.sketch, s.x.present(6)));
    const degrees = seekedDegrees(s.core);
    assert.equal(arcs[0]?.a1, targetBam(degrees),
      'an UNKNOWN, paused jump frame still draws the target');
    assert.deepEqual(s.cancels, [], 'the jump was not cancelled by pause or UNKNOWN');
    assert.equal(generationOf(s.core), gen + 1, 'the generation outranked the refusals');
    assert.equal(s.commands.length, commands, 'no ramp was commissioned on the jump frame');
    /* Restore the projection and the transport. UNKNOWN left lastSample at
     * -1, so the next valid position is a genuine sample and may ramp. */
    s.projection.unknown = false;
    s.core.exports.lk_wasm_toggle_play();
    s.core.exports.lk_wasm_tick();
    host(s.core);
    assert.equal(s.core.exports.lk_wasm_playing(), 1, 'the core plays again');
    expectRamp(s, 8, degrees, degrees, commands + 1);
  }

  /* 3b. A known duration with an UNKNOWN position is the other refusal:
   * it cannot cancel or undo an accepted jump either. */
  {
    const s = await open();
    s.projection.unknownPosition = true;
    const gen = generationOf(s.core);
    const commands = s.commands.length;
    tap(s, '@ff');
    const arcs = playingArcs(frameBytes(s.sketch, s.x.present(6)));
    const degrees = seekedDegrees(s.core);
    assert.equal(arcs[0]?.a1, targetBam(degrees),
      'an UNKNOWN position on the jump frame still draws the target');
    assert.deepEqual(s.cancels, [], 'the UNKNOWN position did not cancel the jump');
    assert.equal(generationOf(s.core), gen + 1, 'the generation outranked UNKNOWN');
    assert.equal(s.commands.length, commands, 'no ramp was commissioned on the jump frame');
    s.projection.unknownPosition = false;
    expectRamp(s, 8, degrees, degrees, commands + 1);
  }

  /* 4. Two accepted gestures before a visible present produce ONE generation
   * observation and the LAST published target, not two competing commands. */
  {
    const s = await open();
    const gen = generationOf(s.core);
    const commands = s.commands.length;
    host(s.core, 0x00010101);
    tap(s, '@ff', 0x00010101);
    assert.deepEqual(playingArcs(frameBytes(s.sketch, s.x.present(6))), [],
      'first hidden gesture presented nothing');
    tap(s, '@ff', 0x00010101);
    assert.deepEqual(playingArcs(frameBytes(s.sketch, s.x.present(8))), [],
      'second hidden gesture presented nothing');
    const degrees = seekedDegrees(s.core);
    assert.equal(generationOf(s.core), gen + 2, 'both commands bumped the generation');
    host(s.core);
    const arcs = playingArcs(frameBytes(s.sketch, s.x.present(10)));
    assert.equal(arcs[0]?.a1, targetBam(degrees),
      'one observation drew the last target, not a resurrected value');
    assert.equal(s.commands.length, commands, 'no stale ramp survived two gestures');
    expectHeld(s, 12, degrees, commands);
  }

  /* 5. SELECT and a refused NEXT are not jumps: no generation, no snap. */
  {
    const s = await open();
    const gen = generationOf(s.core);
    tap(s, '@select');
    const selectArcs = playingArcs(frameBytes(s.sketch, s.x.present(6)));
    assert.equal(selectArcs.length, 1, 'SELECT keeps the sweep on screen');
    assert.equal(generationOf(s.core), gen, 'SELECT did not bump the generation');
    assert.equal(s.calls.toggle, 1, 'SELECT reached the one authority');
    tap(s, '@next');
    const refusedArcs = playingArcs(frameBytes(s.sketch, s.x.present(8)));
    assert.equal(refusedArcs.length, 1, 'a refused NEXT keeps the current ramp');
    assert.ok(refusedArcs[0].a1 > selectArcs[0].a1, 'the ordinary ramp advanced');
    assert.equal(generationOf(s.core), gen, 'a refused command did not bump the generation');
    assert.deepEqual(s.cancels, [], 'neither path cancelled the tween');
  }

  /* 6. Later genuine position samples may animate LINEAR/30 Hz from the
   * jumped target; the unchanged seeked position itself never does. */
  {
    const s = await open();
    const commands = s.commands.length;
    tap(s, '@ff');
    const arcs = playingArcs(frameBytes(s.sketch, s.x.present(6)));
    const degrees = seekedDegrees(s.core);
    assert.equal(arcs[0]?.a1, targetBam(degrees), 'the jump drew its target');
    assert.equal(s.commands.length, commands, 'the jump frame issued no motionTo');
    const laterDegrees = Math.floor((360 * 45) / 65);
    s.projection.override = 45;
    expectRamp(s, 8, degrees, laterDegrees, commands + 1);
  }

  console.log('GENERATION_LATCH hidden=target crossfade=held pause=target ' +
              'repeats=last select=no-reset refusal=inert later-sample=ramp');
});

/* The control path: one PLAYING ring tap is ONE authority call, the resulting
 * bit is projected through lk_wasm_toggle_play only when the core differs, and
 * a host with no authority names its refusal instead of inventing a flip. The
 * fixture log begins with the canonical load, so a page that named another key
 * cannot pass; the core's own toggle door is spied, so a second flip shows up.
 */
test('a PLAYING ring tap toggles Albatross once and an unbound host refuses', async (t) => {
  const scratch = mkdtempSync(join(tmpdir(), 'leafos-albatross-ring-'));
  t.after(() => rmSync(scratch, { recursive: true, force: true }));

  if (toolchainMissing) {
    const reason = `cmake + ${CC} are required to replay the ring tap`;
    if (ci) assert.fail(`${reason} — under CI=true this gate must fail, never skip`);
    t.skip(`${reason}; skipped locally`);
    return;
  }
  for (const file of [TRANSPORT_C, ADAPTER, HOST_C, ENTRY]) {
    assert.ok(existsSync(file), `the ring-tap proof is missing a source: ${file}`);
  }
  const binary = join(scratch, 'albatross-ring-host');
  buildHost(binary, scratch);

  /* The angle and the binding come from the page's own declaration, not a
   * second copy of the ring in this test. */
  const playingFile = join(root, 'src', 'pages', 'playing.ts');
  const declared = parsePageRing(readFileSync(playingFile, 'utf8'), playingFile);
  const select = declared.ids.indexOf('select');
  assert.equal(select, 3, 'the select sector is the ring index PLAYING dispatches');
  assert.equal(declared.targets[select], '@select',
    'the page binds the select tap to @select, like HOME binds its action sector');
  const playAngle = declared.angles[select];

  const wasm = compileSketch(ENTRY, 'albatross-ring');
  const module = new WebAssembly.Module(readFileSync(wasm));
  assertShippedImportSet(module);
  assert.deepEqual(WebAssembly.Module.imports(module)
    .filter((i) => i.module === 'albatross').map((i) => i.name).sort(),
  ['alb_as_media_duration', 'alb_as_media_position', 'alb_as_pingpong_start',
   'alb_as_pingpong_status', 'alb_as_pingpong_stop', 'alb_as_toggle'],
  'the shipped guest must import the control door, the two reads and the three ping-pong doors');

  const core = await createCore(buildCore(join(scratch, 'core')));
  assert.equal(core.exports.lk_wasm_screen_req(SCREEN_PLAYING), 0, 'PLAYING requested');
  core.exports.lk_wasm_tick();
  assert.equal(core.exports.lk_wasm_screen(), SCREEN_PLAYING, 'the core is on PLAYING');
  assert.equal(core.exports.lk_wasm_nav_event(0), 0, 'no hit was recorded before the tap');
  assert.equal(core.exports.lk_wasm_playing(), 1, 'the core starts playing');
  /* The authority's load leaves it PAUSED. Pausing this independent core makes
   * the two states differ, so the host's one projection is required. */
  assert.equal(core.exports.lk_wasm_toggle_play(), 0, 'core set to paused before the tap');
  let guestCoreToggles = 0;
  const spiedCore = {
    ...core,
    exports: {
      ...core.exports,
      lk_wasm_toggle_play: (...args) => {
        guestCoreToggles++;
        return core.exports.lk_wasm_toggle_play(...args);
      }
    }
  };

  const loadLine = `load ${RELEASE_ID} ${TRACK_NO} ${PROJECTED_DURATION_MS} ${PROJECTED_POSITION_MS}`;
  const guestCalls = [];
  const fixtureLog = [loadLine];
  const answers = {};
  const answerLines = [];
  function replay(log) {
    const r = run(binary, [], { input: `${log.join('\n')}\n` });
    assert.equal(r.status, 0,
      `the native host refused the guest's call log:\n${log.join('\n')}\n${r.stderr ?? ''}`);
    assert.equal(r.stderr, '', `the native host wrote to stderr: ${r.stderr}`);
    const lines = r.stdout.trim().split('\n');
    assert.equal(lines.length, 1, 'the host must answer one scalar per door call');
    const value = Number(lines[0].split(' ')[1]);
    assert.ok(Number.isInteger(value), `the host answered ${lines[0]}`);
    answerLines.push(lines[0]);
    return value;
  }
  function bind(name, line) {
    return () => {
      guestCalls.push(line);
      fixtureLog.push(line);
      const value = replay(fixtureLog);
      answers[line] = value;
      return value;
    };
  }

  /* Setup only: the core starts playing and the authority's load is PAUSED,
   * so pause the native core before the tap to require one projection. */
  fixtureLog.push('corepause');
  replay(fixtureLog);

  const sketch = await instantiateSketch(module, spiedCore, undefined, {
    albatross: {
      ...unboundPingpong(),
      alb_as_media_duration: bind('media_duration', 'media_duration'),
      alb_as_media_position: bind('media_position', 'media_position'),
      alb_as_toggle: bind('toggle', 'toggle')
    },
    claim: MEDIA_CLAIM
  });

  core.exports.lk_wasm_event(EV_TAP, playAngle, RING_RADIUS, 0);
  core.exports.lk_wasm_tick();
  assert.equal(core.exports.lk_wasm_nav_event(0), 1, 'the tap got a new seq');
  assert.equal(core.exports.lk_wasm_nav_event(1), LK_NAV_HIT_SECTOR,
    'the core recorded a ring sector hit');
  assert.equal(core.exports.lk_wasm_nav_event(2), select,
    'the hit names the select sector of the page declaration');
  appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
  const len = sketch.exports.present(0);
  assert.ok(len > 0, 'the ring-tap guest emitted no ops');
  assert.equal(sketch.exports.overflow(), 0, 'the guest overflowed its op arena');
  assert.equal(sketch.exports.active_sketch(), SCREEN_PLAYING, 'PLAYING was active');
  /* The host's projection lands in the NATIVE fixture core, which counts its
   * own lk_wasm_toggle_play calls; the guest's core is a separate instance,
   * spied here to prove the guest called no core toggle of its own. */
  fixtureLog.push('projections');
  const projections = replay(fixtureLog);
  assert.deepEqual(guestCalls, ['toggle'],
    'one tap must call exactly one Albatross toggle, and nothing else');
  assert.deepEqual(fixtureLog, [loadLine, 'corepause', 'toggle', 'projections'],
    'the canonical key, the setup difference and the tap replay in that order');
  assert.deepEqual(answerLines, ['corepause 0', 'toggle 1 2', 'projections 1'],
    'the authority paused -> played and projected the bit exactly once');
  assert.deepEqual(answers, { toggle: 1 },
    'the one authority answered playing from PAUSED');
  assert.equal(sketch.crossings.byName.alb_as_toggle, 1, 'one control crossing');
  assert.equal(projections, 1, 'the core toggle door was called once, not twice');
  assert.equal(guestCoreToggles, 0, 'the guest never toggled its own core directly');
  assert.equal(core.exports.lk_wasm_screen(), SCREEN_PLAYING,
    'a guest-owned action hit did not navigate');

  /* Now the honest refusal. The helper's -1 is the named answer, not zero:
   * the guest still dispatches the tap, but nothing reaches the core. */
  const unboundCalls = [];
  const unboundLog = [loadLine, 'corepause'];
  const unboundAnswers = [];
  function replayUnbound(log) {
    const r = run(binary, [], { input: `${log.join('\n')}\n` });
    assert.equal(r.status, 0, `the unbound replay failed:\n${r.stderr ?? ''}`);
    assert.equal(r.stderr, '', `the unbound host wrote to stderr: ${r.stderr}`);
    const lines = r.stdout.trim().split('\n');
    assert.equal(lines.length, 1, 'the unbound host must answer one scalar');
    unboundAnswers.push(lines[0]);
    return Number(lines[0].split(' ')[1]);
  }
  function bindUnbound(line) {
    return () => {
      unboundCalls.push(line);
      unboundLog.push(line);
      return replayUnbound(unboundLog);
    };
  }
  replayUnbound(unboundLog);
  const unbound = await instantiateSketch(module, spiedCore, undefined, {
    albatross: {
      alb_as_media_duration: bindUnbound('media_duration'),
      alb_as_media_position: bindUnbound('media_position'),
      alb_as_toggle: () => {
        unboundCalls.push('toggle');
        const refused = UNBOUND_ALBATROSS.alb_as_toggle();
        assert.equal(refused, -1, 'an unbound host names NO_AUTHORITY, not paused');
        return refused;
      },
      ...unboundPingpong()
    },
    claim: []
  });
  core.exports.lk_wasm_event(EV_TAP, playAngle, RING_RADIUS, 0);
  core.exports.lk_wasm_tick();
  appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
  const unboundLen = unbound.exports.present(0);
  assert.ok(unboundLen > 0, 'the unbound ring-tap guest emitted no ops');
  assert.deepEqual(unboundCalls, ['toggle'],
    'the tap reached the control door once; a refused flip leaves the page paused');
  unboundLog.push('projections');
  const refusedProjections = replayUnbound(unboundLog);
  assert.deepEqual(unboundLog, [loadLine, 'corepause', 'projections'],
    'the refused flip was never replayed into the authority');
  assert.deepEqual(unboundAnswers, ['corepause 0', 'projections 0']);
  assert.equal(refusedProjections, 0,
    'a NO_AUTHORITY answer never calls the core toggle door');
  assert.equal(guestCoreToggles, 0, 'a refusal still never toggles the guest core');
  assert.equal(core.exports.lk_wasm_playing(), 0, 'a refusal leaves the core paused');

  /* The native door itself refuses both no-authority states and flips both
   * legal directions through the same authority. */
  const idle = run(binary, [], { input: 'toggle\n' });
  assert.equal(idle.status, 0, `the IDLE refusal failed:\n${idle.stderr ?? ''}`);
  assert.equal(idle.stderr, '', `the IDLE refusal wrote to stderr: ${idle.stderr}`);
  assert.equal(idle.stdout.trim(), 'toggle -1 0', 'IDLE is a named NO_AUTHORITY refusal');
  const unavailable = run(binary, ['--all'], { input: 'unavailable\ntoggle\n' });
  assert.equal(unavailable.status, 0,
    `the UNAVAILABLE refusal failed:\n${unavailable.stderr ?? ''}`);
  assert.equal(unavailable.stderr, '',
    `the UNAVAILABLE refusal wrote to stderr: ${unavailable.stderr}`);
  assert.deepEqual(unavailable.stdout.trim().split('\n'),
    ['unavailable 5', 'toggle -1 5'],
    'UNAVAILABLE is refused without a flip');
  const bothWays = run(binary, ['--all'],
    { input: `${loadLine}\ntoggle\ntoggle\n` });
  assert.equal(bothWays.status, 0, `the two flips failed:\n${bothWays.stderr ?? ''}`);
  assert.equal(bothWays.stderr, '', `the two flips wrote to stderr: ${bothWays.stderr}`);
  assert.deepEqual(bothWays.stdout.trim().split('\n'), [
    `load 1 ${RELEASE_ID} ${TRACK_NO} ${PROJECTED_DURATION_MS} ${PROJECTED_POSITION_MS}`,
    'toggle 1 2', 'toggle 0 3'
  ], 'the one authority flips PAUSED -> PLAYING -> PAUSED in order');

  console.log(`ALBATROSS_RING key=${RELEASE_ID}/${TRACK_NO} guest=${guestCalls.length} call, ` +
              `core_toggles=${projections}, unbound=${unboundCalls.length} call`);
});

/* The SETTINGS ring's one @pingpong target is a host action, not a core verb.
 * The page reads status first and only then starts (inactive) or stops
 * (active). A start carries start_track 0 and the crossfade registry value in
 * milliseconds; no loop, current track or fade lives in the guest. */
test('the SETTINGS ping-pong sector starts from status with fade = setting * 100', async (t) => {
  const scratch = mkdtempSync(join(tmpdir(), 'leafos-albatross-settings-pingpong-'));
  t.after(() => rmSync(scratch, { recursive: true, force: true }));
  if (toolchainMissing) {
    const reason = `cmake + ${CC} are required to build the core for the SETTINGS ring`;
    if (ci) assert.fail(`${reason} — under CI=true this gate must fail, never skip`);
    t.skip(`${reason}; skipped locally`);
    return;
  }

  const settingsFile = join(root, 'src', 'pages', 'settings.ts');
  const declared = parsePageRing(readFileSync(settingsFile, 'utf8'), settingsFile);
  const sector = declared.ids.indexOf('settings');
  assert.ok(sector >= 0, 'the SETTINGS ring has no settings sector');
  assert.equal(declared.targets[sector], '@pingpong',
    'the settings sector binds the ping-pong action, not a self-navigation');
  const bam = declared.angles[sector];
  const tapAngle = bam > 32767 ? bam - 65536 : bam; // signed i16 on the wire

  const module = new WebAssembly.Module(
    readFileSync(compileSketch(ENTRY, 'albatross-settings-pingpong')));
  assertShippedImportSet(module);
  const core = await createCore(buildCore(join(scratch, 'core')));
  const x = core.exports;
  assert.equal(x.lk_wasm_setting_set(0, 42), 0, 'crossfade 42 accepted');
  assert.equal(x.lk_wasm_setting_get(0), 42, 'the registry holds 42');
  assert.equal(x.lk_wasm_screen_req(5), 0, 'SETTINGS requested');
  for (let i = 0; i < 31; i++) x.lk_wasm_tick();
  assert.equal(x.lk_wasm_screen(), 5, 'the core is on SETTINGS');
  appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });

  const calls = [];
  let statusAnswer = -1;
  const albatross = {
    ...unboundMedia(),
    alb_as_pingpong_status: (...args) => {
      calls.push(['status', ...args]);
      return statusAnswer;
    },
    /* OPEN: the PUBLISHED artefact's NO_AUTHORITY refusal is stubbed here by
     * this host (-1); it is NOT exercised against the real bridge. No bridge
     * proof is claimed by this row. */
    alb_as_pingpong_start: (...args) => {
      calls.push(['start', ...args]);
      return -1;
    },
    alb_as_pingpong_stop: (...args) => {
      calls.push(['stop', ...args]);
      return 0;
    }
  };
  const sketch = await instantiateSketch(module, core, undefined,
    { albatross, claim: PINGPONG_CLAIM });
  const tickFrame = (tick) => {
    x.lk_wasm_event(EV_TAP, tapAngle, RING_RADIUS, 0);
    x.lk_wasm_tick();
    appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
    const len = sketch.exports.present(tick);
    assert.ok(len > 0, `ping-pong frame ${tick} emitted no ops`);
  };

  const firstLen = sketch.exports.present(0);
  assert.ok(firstLen > 0, 'the first SETTINGS present emitted no ops');
  assert.equal(sketch.exports.active_sketch(), 5, 'SETTINGS was the active page');
  assert.deepEqual(calls, [], 'a draw-only frame must not touch ping-pong');

  tickFrame(2);
  assert.deepEqual(calls, [['status'], ['start', 0, 4200]],
    'inactive status starts at track 0 with fade_ms = 42 * 100, once');
  assert.equal(sketch.crossings.byName.alb_as_pingpong_status, 1, 'one status crossing');
  assert.equal(sketch.crossings.byName.alb_as_pingpong_start, 1, 'one start crossing');
  assert.equal(sketch.crossings.byName.alb_as_pingpong_stop ?? 0, 0,
    'a refused start never stops');

  /* Active with a current track: the same sector must stop, never start a
   * second loop. */
  calls.length = 0;
  statusAnswer = 1;
  tickFrame(4);
  assert.deepEqual(calls, [['status'], ['stop']],
    'an active status stops once, with no start');

  /* The fade is read from the registry on every start, not latched: change
   * the setting and the next start carries the new value * 100. */
  calls.length = 0;
  statusAnswer = -1;
  assert.equal(x.lk_wasm_setting_set(0, 7), 0, 'crossfade 7 accepted');
  tickFrame(6);
  assert.deepEqual(calls, [['status'], ['start', 0, 700]],
    'the crossfade setting value reaches fade_ms as value * 100');

  /* A host with no authority / no local exports answers the same refusal on
   * all three doors: it never fabricates a status, a loop or a stop. */
  assert.equal(UNBOUND_ALBATROSS.alb_as_pingpong_status(), -1,
    'an unbound host reports inactive, never a guessed current track');
  assert.equal(UNBOUND_ALBATROSS.alb_as_pingpong_start(0, 4200), -1,
    'an unbound start names NO_AUTHORITY');
  assert.equal(UNBOUND_ALBATROSS.alb_as_pingpong_stop(), -1,
    'an unbound stop names NO_AUTHORITY');

  console.log(`SETTINGS_PINGPONG sector=${sector} angle=${tapAngle} ` +
              `calls=${calls.length} fade=7*100 start_track=0`);
});

/* The SETTINGS ring's tap pair is the only crossfade writer in the guest:
 * each sector binds @crossfade, and the sector id chooses the sign of a fixed
 * ±5 step. This row replays those two ACTUAL sectors into the shipped guest
 * and reads the registry door back, so a page-local counter, a wrong id or a
 * missing clamp cannot pass by drawing a plausible number. LK01 byte 38 is
 * checked as a COPY of the registry, never as a second authority. */
test('the SETTINGS seekUp/seekDown tap pair steps crossfade by 5 and clamps 0..100', async (t) => {
  const scratch = mkdtempSync(join(tmpdir(), 'leafos-settings-crossfade-'));
  t.after(() => rmSync(scratch, { recursive: true, force: true }));
  if (toolchainMissing) {
    const reason = `cmake + ${CC} are required to build the core for the crossfade ring`;
    if (ci) assert.fail(`${reason} — under CI=true this gate must fail, never skip`);
    t.skip(`${reason}; skipped locally`);
    return;
  }

  const settingsFile = join(root, 'src', 'pages', 'settings.ts');
  const declared = parsePageRing(readFileSync(settingsFile, 'utf8'), settingsFile);
  const up = declared.ids.indexOf('seekUp');
  const down = declared.ids.indexOf('seekDown');
  assert.ok(up >= 0 && down >= 0, 'SETTINGS must declare both seek sectors');
  assert.equal(declared.bindings[up].tap, 'crossfade', 'seekUp binds @crossfade on tap');
  assert.equal(declared.bindings[down].tap, 'crossfade', 'seekDown binds @crossfade on tap');

  const module = new WebAssembly.Module(
    readFileSync(compileSketch(ENTRY, 'settings-crossfade')));
  assertShippedImportSet(module);
  const core = await createCore(buildCore(join(scratch, 'core')));
  const x = core.exports;
  /* Exact host map: every Albatross door is named, none is claimed as bound. */
  const sketch = await instantiateSketch(module, core, undefined, {
    albatross: { ...unboundMedia(), ...unboundPingpong() },
    claim: []
  });
  assert.equal(x.lk_wasm_screen_req(5), 0, 'SETTINGS requested');
  for (let i = 0; i < 31; i++) x.lk_wasm_tick();
  assert.equal(x.lk_wasm_screen(), 5, 'the core is on SETTINGS');
  appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });

  const value = () => x.lk_wasm_setting_get(0);
  const getCalls = () => sketch.crossings.byName.lk_wasm_setting_get ?? 0;
  const setCalls = () => sketch.crossings.byName.lk_wasm_setting_set ?? 0;
  let tick = 0;
  const tap = (sector) => {
    const bam = declared.angles[sector];
    const angle = bam > 32767 ? bam - 65536 : bam; // signed i16 on the event wire
    const before = value();
    const gets = getCalls();
    const sets = setCalls();
    const seq = x.lk_wasm_nav_event(0);
    x.lk_wasm_event(EV_TAP, angle, RING_RADIUS, 0);
    x.lk_wasm_tick();
    assert.equal(x.lk_wasm_nav_event(0), seq + 1, 'the tap got a new nav seq');
    assert.equal(x.lk_wasm_nav_event(1), LK_NAV_HIT_SECTOR, 'the hit is a ring sector');
    assert.equal(x.lk_wasm_nav_event(2), sector, 'the hit names the intended seek sector');
    appendStateHost(core, { bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN' });
    assert.ok(sketch.exports.present(tick += 2) > 0, `tap frame ${tick} emitted no ops`);
    /* The gesture reads the registry for its delta; the TEXT layer of the
     * same frame reads it again to draw the value. Both are guest crossings. */
    assert.equal(getCalls() - gets, 2, 'one tap reads the registry in the action and in the draw');
    assert.equal(setCalls() - sets, 1, 'one tap writes the registry through the set door');
    return { before, after: value() };
  };
  const step = (sector, expectedDelta) => {
    const r = tap(sector);
    assert.equal(r.after - r.before, expectedDelta,
      `sector ${declared.ids[sector]} stepped by ${r.after - r.before}, expected ${expectedDelta}`);
    const raw = r.before + (sector === up ? 5 : -5);
    const clamped = Math.min(100, Math.max(0, raw));
    assert.equal(r.after, clamped,
      'the endpoint clamp, not a wrap, owns the result');
    return r.after;
  };

  assert.equal(value(), 0, 'crossfade starts at the registry default');
  assert.equal(step(up, 5), 5, 'seekUp adds one +5 step');
  assert.equal(step(down, -5), 0, 'seekDown undoes it');

  assert.equal(x.lk_wasm_setting_set(0, 42), 0, 'prime a mid-range value');
  assert.equal(step(up, 5), 47, 'both directions work away from the endpoints');
  assert.equal(step(down, -5), 42, 'the down sector reverses the same pair');

  assert.equal(x.lk_wasm_setting_set(0, 98), 0, 'prime just below the max');
  assert.equal(step(up, 2), 100, 'a step reaching 100 is exact');
  assert.equal(step(up, 0), 100, 'a second up tap clamps at 100');
  assert.equal(step(down, -5), 95, 'the clamped endpoint can still be lowered');

  assert.equal(x.lk_wasm_setting_set(0, 2), 0, 'prime just above the min');
  assert.equal(step(down, -2), 0, 'a step reaching 0 is exact');
  assert.equal(step(down, 0), 0, 'a second down tap clamps at 0');
  assert.equal(step(up, 5), 5, 'the clamped endpoint can still be raised');

  const len = x.lk_wasm_save();
  const blob = new Uint8Array(x.memory.buffer, x.lk_wasm_blob() >>> 0, len);
  assert.equal(blob[38], value(),
    'LK01 payload byte 38 is a copy-out of the registry, not a second value');

  console.log(`SETTINGS_CROSSFADE sectors=2 step=5 clamp=0/100 ` +
              `gets=${getCalls()} sets=${setCalls()} persisted=${blob[38]}`);
});
