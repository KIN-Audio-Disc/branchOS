// leafos-albatross-player.test.mjs — the SHIPPED guest as an Albatross caller.
//
// The fixture AS sketch proves src/albatross.ts in isolation; this row proves the
// player that actually ships. It compiles src/entry.ts and binds the doors the
// PLAYING and SETTINGS pages import to a HOST fixture. The leafOS core is the
// PUBLISHED wasm, an independent instance whose media pair is deliberately
// DIFFERENT from the projected one, so a frame that moves only when the guest
// calls the doors cannot pass by drawing the core's old facts.
//
// The old host fixture compiled noctilio's transport.c and libleafos_core.a
// per test. Those product C sources are going away; the fixture's authority
// transitions are now a small TEST-ONLY projection backed by the pinned core's
// own ms→s/media/user doors. What this row proves is unchanged: the guest's own
// call log, in order, with the canonical key; UNKNOWN time as a named refusal;
// one host projection of a ring tap; no second clock in the page.
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import {
  compileSketch, buildCore, createCore, instantiateSketch, assertShippedImportSet,
  appendStateHost as hostAppendStateHost, decodeRecord, frameBytes, RECORDS,
  rgba, UNBOUND_ALBATROSS
} from '../tools/sketch-host.mjs';

/* The shell mirrors the guest's leafOS-authored media_status. The fixture
 * starts with the core claiming playing, so its shell record mirrors status 2
 * (playing) unless a test states another value explicitly. */
const appendStateHost = (core, values = {}) =>
  hostAppendStateHost(core, { mediaStatus: 2, ...values });
import { parsePageRing } from '../tools/parse-page-ring.mjs';
import { root } from './harness.mjs';

const kinEngines = process.env.LEAFOS_KIN_ENGINES_DIR ??
  join(root, 'third_party', 'kin-engines');
const ENTRY = join(root, 'src', 'entry.ts');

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

/* THE TEST-ONLY AUTHORITY FIXTURE. Each input line is one host-door call,
 * replayed in order; without `--all` the fixture answers the LAST line, which
 * is how a WebAssembly import returns one scalar. No transport rule is copied
 * from product C: the transition codes are the fixture's own named states,
 * and the media/user words come from the PUBLISHED core passed in here. The
 * guest's call log is still the input, so a wrong key or a coerce of -1 cannot
 * be replaced by a "correct" answer on this side. */
async function fixtureHost() {
  /* Its OWN published core: a projection is a real core-bit change on the
   * host side, independent of the guest's core (the C fixture had two cores). */
  const fixture = await createCore();
  const e = fixture.exports;
  const STATUS = Object.freeze({ idle: 0, loading: 1, playing: 2, paused: 3,
    ended: 4, unavailable: 5 });
  let status = STATUS.idle;
  let loaded = false;
  let projections = 0;
  const line = (input) => {
    const load = /^load (\d+) (\d+) (-?\d+) (-?\d+)$/.exec(input);
    if (load) {
      const [, release, track, durationMs, positionMs] = load.map(Number);
      if (track > 0xffff || durationMs < 0 || positionMs < 0) {
        return `load 0 ${release} ${track} -1 -1`;
      }
      loaded = true;
      status = STATUS.paused; // a seek from LOADING lands in PAUSED
      e.lk_wasm_media_set(e.lk_wasm_alb_ms_to_s(durationMs),
                          e.lk_wasm_alb_ms_to_s(positionMs));
      return `load 1 ${release} ${track} ${durationMs} ${positionMs}`;
    }
    switch (input) {
      case 'media_duration': return `media_duration ${e.lk_wasm_media_duration()}`;
      case 'media_position': return `media_position ${e.lk_wasm_media_position()}`;
      case 'toggle': {
        if (status === STATUS.playing) status = STATUS.paused;
        else if (status === STATUS.paused || status === STATUS.loading ||
                 status === STATUS.ended) status = STATUS.playing;
        else return `toggle -1 ${status}`; // IDLE / UNAVAILABLE: no authority
        const playing = status === STATUS.playing ? 1 : 0;
        if (e.lk_wasm_playing() !== playing) { e.lk_wasm_toggle_play(); projections++; }
        return `toggle ${playing} ${status}`;
      }
      case 'unavailable': status = STATUS.unavailable; return `unavailable ${status}`;
      case 'projections': return `projections ${projections}`;
      case 'corepause': e.lk_wasm_toggle_play(); return `corepause ${e.lk_wasm_playing()}`;
      case 'current_audio': return 'current_audio 0'; // no pack mounted
      case 'record_ordinal': return 'record_ordinal -1'; // a track is not a record
      case 'resume': {
        if (!loaded) return 'resume 0 0 0 -1 0';
        const n = e.lk_wasm_user_save();
        const same = e.lk_wasm_user_load(n) === 0;
        return `resume 0 ${RELEASE_ID} ${TRACK_NO} 0 ${same ? 1 : 0}`;
      }
      default: assert.fail(`the authority fixture refused an unknown line: ${input}`);
    }
  };
  return (log, all = false) => {
    assert.ok(log.length > 0, 'the AS guest called no doors');
    const results = log.map(line);
    return all ? results.join('\n') : results[results.length - 1];
  };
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

/* Option A helpers: confirmed host facts (state_host 73/74/80) plus the
 * shell's mirror of the authored publish (70..72, 75..79). The ring reads
 * ONLY those facts; the one-shot Albatross time doors are never called. */
const DEG_BAM = (degrees) => Math.floor((degrees * 65536) / 360);
const angleDeg = (posMs, durMs) =>
  Math.min(MAX_DEGREES, Math.floor((360 * posMs) / durMs));
const arcBam = (posMs, durMs) => DEG_BAM(angleDeg(posMs, durMs));
const MAX_DEGREES = 359;
const OPTION_A_MODULE = compileSketch(ENTRY, 'option-a-player');
const playBam = (bytes) => playingArcs(bytes).map((arc) => arc.a1);

/* One shell+guest pair with a canonical pair loaded into TRANSPORT. */
async function optionAHost(overrides = {}) {
  const core = await createCore(buildCore());
  assert.equal(core.exports.lk_wasm_screen_req(SCREEN_PLAYING), 0, 'PLAYING requested');
  core.exports.lk_wasm_media_set(CORE_DURATION_S, CORE_POSITION_S);
  for (let i = 0; i < 31; i++) core.exports.lk_wasm_tick();
  const state = {
    posMs: 26000, durMs: 65000, audioAsset: 1234, playing: 1,
    releaseId: RELEASE_ID, trackNo: TRACK_NO,
    mediaRefusal: 0, ...overrides
  };
  const calls = [];
  const albatross = {
    ...unboundPingpong(),
    alb_as_media_duration: () => {
      calls.push('media_duration');
      return state.durMs / 1000;
    },
    alb_as_media_position: () => {
      calls.push('media_position');
      return Math.floor(state.posMs / 1000);
    },
    alb_as_toggle: () => {
      calls.push('toggle');
      state.playing = state.playing ? 0 : 1;
      return state.playing;
    }
  };
  const module = new WebAssembly.Module(readFileSync(OPTION_A_MODULE));
  let lastAxis = -1;
  const sketch = await instantiateSketch(module, core, undefined,
    { albatross, claim: MEDIA_CLAIM }, {
      lk_wasm_seek_set: (real) => (axis) => { lastAxis = axis; return real(axis); }
    });
  if (state.releaseId && state.trackNo)
    assert.equal(sketch.exports.hostTrackLoad(state.releaseId, state.trackNo, state.durMs), 1,
      'the host installed the canonical pair');
  const host = {
    core, sketch, x: sketch.exports, state, calls,
    layers: 0x01010101,
    get lastAxis() { return lastAxis; },
    seekCalls: () => sketch.crossings.byName.lk_wasm_seek_set ?? 0,
    motionCalls: () => (sketch.crossings.byName.lk_wasm_motion_to ?? 0) +
                       (sketch.crossings.byName.lk_wasm_motion_cancel ?? 0),
    authored: () => {
      const p = sketch.host.lk_wasm_world_authored.published;
      const f = decodeRecord('state_host', p.bytes.subarray(0, p.bytes.length - 4)).fields;
      const u8 = (name) => f[name][0];
      return { status: u8('media_status'), refusal: u8('media_refusal') };
    },
    present(tick) {
      sketch.exports.hostPlaying(state.playing ? 1 : 0);
      appendStateHost(core, {
        bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN',
        layers: host.layers,
        mediaStatus: state.playing ? 2 : 3,
        mediaReleaseId: state.releaseId, mediaTrackNo: state.trackNo,
        mediaPosMs: state.posMs, mediaDurMs: state.durMs,
        mediaAudioAsset: state.audioAsset, mediaRefusal: state.mediaRefusal
      });
      const len = sketch.exports.present(tick);
      assert.ok(len > 0, `present(${tick}) emitted no ops`);
      return frameBytes(sketch, len);
    },
    tap(target, tick) {
      const sector = declared.targets.indexOf(target);
      assert.ok(sector >= 0, `PLAYING has no ${target} sector`);
      const bam = declared.angles[sector];
      core.exports.lk_wasm_event(EV_TAP, bam > 32767 ? bam - 65536 : bam, RING_RADIUS, 0);
      core.exports.lk_wasm_tick();
      return host.present(tick);
    }
  };
  return host;
}
const declared = parsePageRing(
  readFileSync(join(root, 'src', 'pages', 'playing.ts'), 'utf8'),
  join(root, 'src', 'pages', 'playing.ts'));

test('the shipped PLAYING page reads confirmed host facts and refuses UNKNOWN', async () => {
  const wasm = compileSketch(ENTRY, 'albatross-player');
  const module = new WebAssembly.Module(readFileSync(wasm));
  assertShippedImportSet(module);
  assert.deepEqual(WebAssembly.Module.imports(module)
    .filter((i) => i.module === 'albatross').map((i) => i.name).sort(),
    ['alb_as_media_duration', 'alb_as_media_position', 'alb_as_pingpong_start',
     'alb_as_pingpong_status', 'alb_as_pingpong_stop', 'alb_as_toggle'],
    'the shipped guest still binds the six pinned Albatross doors');

  const host = await optionAHost();
  const len = host.present(0);
  assert.equal(host.x.active_sketch(), 2, 'PLAYING was the active sketch');
  assert.deepEqual(host.calls, [], 'no one-shot Albatross time door was called on draw');
  assert.equal(host.core.exports.lk_wasm_media_duration(), CORE_DURATION_S,
    'the core kept its own different duration');
  assert.deepEqual(progressRings(len), [{ r: 116, a0: 0, a1: 0 }],
    'PLAYING drew one full background ring at the navigation radius');
  assert.deepEqual(playBam(len), [targetBam(144)],
    'the sweep is (360 * 26000) / 65000 = 144 degrees from confirmed host facts');
  assert.equal(host.motionCalls(), 0, 'no core motion command from the ring');
  assert.deepEqual(host.authored(), { status: 2, refusal: 0 });

  const pageSource = readFileSync(join(root, 'src', 'pages', 'playing.ts'), 'utf8');
  assert.ok(!pageSource.includes('world.mediaDur') && !pageSource.includes('world.mediaPos'),
    'the page must not mix a second media clock into the host facts');
  assert.ok(pageSource.includes('world.hostMediaPosMs') &&
            pageSource.includes('world.hostMediaDurMs'),
    'the page reads the confirmed state_host ids 73/74');
  assert.ok(pageSource.includes('TRANSPORT.pendingSeek') &&
            pageSource.includes('TRANSPORT.refusal'),
    'the page reads the ONE machine\'s pending seek and named refusal');
  assert.ok(!pageSource.includes('alb.durationSeconds') &&
            !pageSource.includes('alb.positionSeconds'),
    'the page never uses the Albatross seconds projection as ring authority');
  assert.ok(!pageSource.includes('motionTo(') && !pageSource.includes('motionCancel('),
    'no motionTo/motionCancel call from the play ring');
  const viewSource = readFileSync(join(root, 'src', 'sound', 'playing-view.ts'), 'utf8');
  assert.ok(!viewSource.includes('CURSOR_PRESENTATION') &&
            !viewSource.includes('motion_cursor_reset_generation'),
    'no core cursor-reset generation as play-ring authority');
  const ringSource = readFileSync(join(root, 'src', 'ui', 'components', 'progress-ring.ts'), 'utf8');
  assert.ok(!ringSource.includes('commands(') && !ringSource.includes('motionTo('),
    'ProgressRingPainter.commands() is retired as an authority');
  assert.match(pageSource, /name == "next"\) alb\.next\(\)/,
    'NEXT is assigned to the Albatross transport, not the raw queue door');
  assert.match(pageSource, /name == "prev"\) alb\.prev\(\)/,
    'PREV is assigned to the same transport');
  assert.ok(!pageSource.includes('resetPending'),
    'the page keeps no page-local reset latch');
  assert.match(pageSource, /view\.frame\(/,
    'the page delegates the confirmed angle to the view machine');
  assert.match(pageSource, /private drawTrack\([\s\S]*?resetTransform\(\)[\s\S]*?\.ring\(/,
    'the full track ring resets the inherited label transform before drawing');
  assert.match(pageSource, /private drawProgress\([\s\S]*?resetTransform\(\)[\s\S]*?\.arc\(/,
    'the progress sweep resets the same transform before drawing');

  /* A host with no confirmed facts and no canonical pair draws no measured
   * position at all, and no one-shot Albatross door is called either. */
  const unbound = await optionAHost({
    posMs: 0, durMs: -1, audioAsset: -1,
    releaseId: 0, trackNo: 0, playing: 0
  });
  const unboundBytes = unbound.present(0);
  assert.deepEqual(unbound.calls, [], 'the unbound path crossed no projection time door');
  assert.equal(progressRings(unboundBytes).length, 1, 'the background ring is always present');
  assert.deepEqual(playBam(unboundBytes), [],
    'UNKNOWN time is a named refusal, never a core-media fallback');
  assert.equal(unbound.core.exports.lk_wasm_media_duration(), CORE_DURATION_S,
    'the core kept its own time; the page simply did not read it');

  console.log('ALBATROSS_PLAYER confirmed host facts, 0 alb time calls, 144deg arc');
});

test('confirmed host facts advance PLAYING progress with no core motion command', async () => {
  const resetTargets = ['@ff', '@rewind'];
  const observed = [];
  for (const target of resetTargets) {
    const host = await optionAHost();
    const first = host.present(0);
    assert.deepEqual(playBam(first), [targetBam(144)],
      `${target}: first frame draws confirmed 26s/65s`);
    assert.equal(host.motionCalls(), 0, `${target}: no tween commissioned`);
    /* Monotonic confirmed host timeupdate frames. */
    let tick = 2;
    for (const posMs of [30000, 35000, 40000]) {
      host.state.posMs = posMs;
      const frame = host.present(tick += 2);
      assert.deepEqual(playBam(frame), [arcBam(posMs, 65000)],
        `${target}: confirmed ${posMs}ms drew its exact angle`);
    }
    assert.equal(host.motionCalls(), 0, `${target}: no motionCancel/tween on timeupdate`);
    const held = arcBam(host.state.posMs, 65000);
    const beforeCalls = host.calls.length;
    const seeksBefore = host.seekCalls();
    const jump = host.tap(target, 60);
    assert.equal(host.seekCalls(), seeksBefore + 1,
      `${target}: one seekSet command on the tap`);
    assert.equal(host.calls.length, beforeCalls, `${target}: tap did not read the time doors`);
    assert.deepEqual(playBam(jump), [held],
      `${target}: the command frame holds the last confirmed angle (SEEKING)`);
    /* Host element currentTime converges to (axis/255)*duration. */
    host.state.posMs = Math.floor((65000 * host.lastAxis) / 255);
    const settled = host.present(62);
    const degrees = angleDeg(host.state.posMs, 65000);
    assert.deepEqual(playBam(settled), [targetBam(degrees)],
      `${target}: the converged frame follows confirmed host facts`);
    assert.equal(host.authored().refusal, 0, `${target}: convergence cleared no refusal`);
    assert.equal(host.motionCalls(), 0, `${target}: no tween/cancel from the ring`);
    observed.push(`${target.slice(1)}=${degrees}deg:${targetBam(degrees)}`);
  }
  console.log(`ALBATROSS_FACTS ${observed.join(' ')} motion=0`);
});

test('the first presentation draws the confirmed host angle with no core jump', async () => {
  const core = await createCore(buildCore());
  assert.equal(core.exports.lk_wasm_screen_req(SCREEN_PLAYING), 0, 'PLAYING requested');
  core.exports.lk_wasm_media_set(CORE_DURATION_S, CORE_POSITION_S);
  for (let i = 0; i < 31; i++) core.exports.lk_wasm_tick();
  appendStateHost(core, {
    bg: rgba(0, 0, 0), accent: rgba(80, 140, 255), label: 'KIN',
    mediaStatus: 2, mediaPosMs: 26000, mediaDurMs: 65000, mediaAudioAsset: 1234
  });
  const genBefore = generationOf(core);
  const module = new WebAssembly.Module(readFileSync(compileSketch(ENTRY, 'first-observation')));
  assertShippedImportSet(module);
  const sketch = await instantiateSketch(module, core, undefined, {
    albatross: {
      ...unboundPingpong(),
      alb_as_media_duration: () => assert.fail('the ring must not read alb_as_media_duration'),
      alb_as_media_position: () => assert.fail('the ring must not read alb_as_media_position'),
      alb_as_toggle: () => assert.fail('a presentation must not flip transport'),
    },
    claim: MEDIA_CLAIM
  });
  assert.equal(sketch.exports.hostTrackLoad(RELEASE_ID, TRACK_NO, 65000), 1);
  const len = sketch.exports.present(0);
  assert.ok(len > 0, 'the first present emitted no ops');
  const arcs = progressArcs(frameBytes(sketch, len));
  assert.equal(arcs.length, 1, 'the first frame drew no progress arc');
  assert.equal(arcs[0].a1, targetBam(144),
    'the first frame drew confirmed core-independent host facts');
  assert.equal(sketch.crossings.byName.lk_wasm_motion_to ?? 0, 0,
    'no motionTo was commissioned');
  assert.equal(sketch.crossings.byName.lk_wasm_seek_set ?? 0, 0,
    'no seek command was issued');
  assert.equal(generationOf(core), genBefore,
    'the core cursor-reset generation is not the ring authority');
  console.log(`FIRST_OBSERVATION gen=${genBefore} arc=${arcs[0].a1} motionTo=0`);
});

test('a no-delta seek holds the confirmed angle and publishes no motion command', async () => {
  const host = await optionAHost({ posMs: 1000, durMs: 1000, playing: 0 });
  const first = host.present(0);
  assert.deepEqual(playBam(first), [targetBam(359)],
    'the full track holds the 359-degree endpoint');
  const before = host.seekCalls();
  const frame = host.tap('@ff', 2);
  assert.equal(host.seekCalls(), before + 1, 'the saturated FF emitted one command');
  assert.equal(host.lastAxis, 255, 'the command saturates at axis 255');
  assert.deepEqual(playBam(frame), [targetBam(359)],
    'the command frame holds the last confirmed angle');
  host.present(4);
  assert.equal(host.authored().refusal, 0, 'a no-delta convergence names no refusal');
  assert.equal(host.motionCalls(), 0, 'no tween/cancel was commissioned');
  /* The core's own seek door may bump its cursor-reset generation; the ring
   * ignores that generation and follows confirmed host facts only. */
  console.log('NO_DELTA_SEEK axis=255 arc=359deg motion=0');
});

test('confirmed facts hold across hidden layers, crossfades, pause, repeats and timeout', async () => {
  const host = () => optionAHost();
  const hostState = async () => {
    const h = await host();
    assert.deepEqual(playBam(h.present(2)), [targetBam(144)],
      'the confirmed 26s/65s arc is drawn');
    return h;
  };

  /* 1. A hidden IND layer cannot consume a pending seek: the last confirmed
   * angle is held until the indicator paints again. */
  {
    const h = await hostState();
    h.layers = 0x00010101;
    assert.deepEqual(playBam(h.present(4)), [], 'a hidden indicator emits no sweep');
    const held = arcBam(h.state.posMs, 65000);
    h.tap('@ff', 6);
    assert.deepEqual(playBam(h.present(8)), [], 'hidden frame still emits no sweep');
    h.layers = 0x01010101;
    assert.deepEqual(playBam(h.present(10)), [held],
      'the first visible frame holds the confirmed angle while pendingSeek');
    assert.equal(h.motionCalls(), 0, 'the hidden frame commanded no stale ramp');
  }

  /* 2. A crossfade presents another page, then returns to PLAYING with the
   * same confirmed host facts and no motion command. */
  {
    const h = await hostState();
    assert.equal(h.core.exports.lk_wasm_screen_req(0), 0, 'HOME requested');
    for (let i = 0; i < 32; i++) h.core.exports.lk_wasm_tick();
    h.present(6);
    assert.equal(h.core.exports.lk_wasm_screen(), 0, 'HOME settled');
    assert.equal(h.core.exports.lk_wasm_screen_req(SCREEN_PLAYING), 0, 'PLAYING re-entered');
    for (let i = 0; i < 8; i++) h.core.exports.lk_wasm_tick();
    assert.equal(h.core.exports.lk_wasm_screen(), SCREEN_PLAYING,
      'the crossfade route still belongs to PLAYING');
    assert.deepEqual(playBam(h.present(8)), [], 'the crossfade frame drew no sweep');
    for (let i = 0; i < 64; i++) h.core.exports.lk_wasm_tick();
    assert.deepEqual(playBam(h.present(10)), [arcBam(h.state.posMs, 65000)],
      'the first PLAYING frame draws confirmed host facts, not a resurrected ramp');
    assert.equal(h.motionCalls(), 0, 'the crossfade commissioned no ramp');
  }

  /* 3. PAUSE and an UNKNOWN duration produce no motionCancel and no invented
   * clock; commandSeek names UNKNOWN_TIME instead. */
  {
    const h = await hostState();
    h.state.playing = 0;
    h.state.durMs = -1;
    assert.deepEqual(playBam(h.present(6)), [targetBam(144)],
      'an UNKNOWN, paused frame holds the last confirmed angle');
    assert.equal(h.motionCalls(), 0, 'pause/UNKNOWN cannot cancel a core tween');
    const before = h.seekCalls();
    const frame = h.tap('@ff', 8);
    assert.equal(h.seekCalls(), before, 'no seek command without duration');
    assert.equal(h.authored().refusal, 2, 'UNKNOWN_TIME on state_host 79');
    assert.ok(new TextDecoder().decode(frame).includes('UNKNOWN_TIME'),
      'the named refusal is on the page');
  }

  /* 4. Rapid double FF emits ONE command; an unconfirmed seek times out with
   * SEEK_TIMEOUT and the ring resumes following confirmed host facts. */
  {
    const h = await hostState();
    const held = arcBam(h.state.posMs, 65000);
    const ff = declared.angles[declared.targets.indexOf('@ff')];
    h.core.exports.lk_wasm_event(EV_TAP, ff, RING_RADIUS, 0);
    h.core.exports.lk_wasm_event(EV_TAP, ff, RING_RADIUS, 0);
    h.core.exports.lk_wasm_tick();
    const frame = h.present(6);
    assert.equal(h.seekCalls(), 1, 'rapid double FF issued ONE command');
    assert.deepEqual(playBam(frame), [held], 'both frames held the confirmed angle');
    for (let i = 0; i < 29; i++) {
      assert.deepEqual(playBam(h.present(8 + 2 * i)), [held]);
      assert.equal(h.authored().refusal, 0, `present ${i} still inside the tick budget`);
    }
    const timedOut = h.present(66);
    assert.equal(h.authored().refusal, 9, 'SEEK_TIMEOUT on state_host 79');
    assert.ok(new TextDecoder().decode(timedOut).includes('SEEK_TIMEOUT'),
      'SEEK_TIMEOUT is rendered as short text on the playing page');
    h.state.posMs = 45500;
    assert.deepEqual(playBam(h.present(68)), [arcBam(45500, 65000)],
      'after timeout the ring follows confirmed host facts, never frozen');
    assert.equal(h.motionCalls(), 0);
  }

  /* 5. SELECT and a refused NEXT are not seeks: no command, no generation. */
  {
    const h = await hostState();
    const gen = generationOf(h.core);
    const before = h.seekCalls();
    h.tap('@select', 6);
    assert.equal(h.seekCalls(), before, 'SELECT issued no seek command');
    h.tap('@next', 8);
    assert.equal(h.seekCalls(), before, 'NEXT issued no seek command');
    assert.equal(generationOf(h.core), gen, 'no core jump generation was bumped');
    assert.equal(h.motionCalls(), 0, 'neither path cancelled or commissioned a tween');
  }

  /* 6. A later confirmed host sample moves the ring directly. */
  {
    const h = await hostState();
    h.state.posMs = 45500;
    assert.deepEqual(playBam(h.present(6)), [arcBam(45500, 65000)],
      'the next confirmed sample draws its angle with no ramp');
    assert.equal(h.motionCalls(), 0);
  }

  console.log('OPTION_A_HOLDS hidden=held crossfade=facts pause=no-cancel ' +
              'double_ff=1 timeout=9 select=inert later=facts');
});

/* The control path: one PLAYING ring tap is ONE authority call, the resulting
 * bit is projected through lk_wasm_toggle_play only when the core differs, and
 * a host with no authority names its refusal instead of inventing a flip. The
 * fixture log begins with the canonical load, so a page that named another key
 * cannot pass; the core's own toggle door is spied, so a second flip shows up.
 */
test('a PLAYING ring tap toggles Albatross once and an unbound host refuses', async () => {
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

  const core = await createCore(buildCore());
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
  const replay = await fixtureHost();
  function replayValue(log) {
    const line = replay(log);
    const parts = line.split(' ');
    const value = Number(parts[1]);
    assert.ok(Number.isInteger(value), `the host answered ${line}`);
    answerLines.push(line);
    return value;
  }
  function bind(name, line) {
    return () => {
      guestCalls.push(line);
      fixtureLog.push(line);
      const value = replayValue(fixtureLog);
      answers[line] = value;
      return value;
    };
  }

  /* Setup only: the core starts playing and the authority's load is PAUSED,
   * so pause the native core before the tap to require one projection. */
  fixtureLog.push('corepause');
  replayValue(fixtureLog);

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
  const projections = replayValue(fixtureLog);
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
  const replayUnbound = await fixtureHost();
  function replayUnboundValue(log) {
    const line = replayUnbound(log);
    unboundAnswers.push(line);
    return Number(line.split(' ')[1]);
  }
  function bindUnbound(line) {
    return () => {
      unboundCalls.push(line);
      unboundLog.push(line);
      return replayUnbound(unboundLog);
    };
  }
  replayUnboundValue(unboundLog);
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
  const refusedProjections = replayUnboundValue(unboundLog);
  assert.deepEqual(unboundLog, [loadLine, 'corepause', 'projections'],
    'the refused flip was never replayed into the authority');
  assert.deepEqual(unboundAnswers, ['corepause 0', 'projections 0']);
  assert.equal(refusedProjections, 0,
    'a NO_AUTHORITY answer never calls the core toggle door');
  assert.equal(guestCoreToggles, 0, 'a refusal still never toggles the guest core');
  assert.equal(core.exports.lk_wasm_playing(), 0, 'a refusal leaves the core paused');

  /* The native door itself refuses both no-authority states and flips both
   * legal directions through the same authority. */
  const direct = await fixtureHost();
  assert.equal(direct(['toggle']).split(' ')[1], '-1',
    'IDLE is a named NO_AUTHORITY refusal');
  assert.equal(direct(['toggle', 'toggle']).split(' ')[1], '-1',
    'a second IDLE read is still refused');
  /* A fresh authority fixture for each refusal vector, so its state cannot
   * leak between them (the C fixture printed an explicit --all transcript). */
  const unavailableFixture = await fixtureHost();
  assert.deepEqual(unavailableFixture(['unavailable', 'toggle'], true).split('\n'),
    ['unavailable 5', 'toggle -1 5'], 'UNAVAILABLE is refused without a flip');
  const bothWaysFixture = await fixtureHost();
  assert.deepEqual(bothWaysFixture([loadLine, 'toggle', 'toggle'], true).split('\n'), [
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
test('the SETTINGS ping-pong sector starts from status with fade = setting * 100', async () => {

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
  const core = await createCore(buildCore());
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
test('the SETTINGS seekUp/seekDown tap pair steps crossfade by 5 and clamps 0..100', async () => {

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
  const core = await createCore(buildCore());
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
