/* tests/leafos-state-model.test.mjs — the Shape A leafOS state model proof.
 *
 * The machines under src/sound/ (transport, queue, playing-view) are compiled
 * AS-IS through tests/fixtures/leafos-state-probe.ts with tools/sketch-host.mjs
 * `compileSketch` — a real AS module with zero imports, not a JS reimplementation.
 * Every legal edge, every illegal edge as a no-op, every named refusal, the
 * queue controls and capacity, the PLAYING view modes and the cursor-reset
 * generation protocol are driven through the compiled machine.
 */
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import test from 'node:test';
import {
  compileSketch, encodeRecord, stateLane, STATE_HOST_OP
} from '../tools/sketch-host.mjs';
import { root } from './harness.mjs';

const ST = { IDLE: 0, LOADING: 1, PLAYING: 2, PAUSED: 3, ENDED: 4, UNAVAILABLE: 5 };
const RF = {
  NONE: 0, NO_AUTHORITY: 1, UNKNOWN_TIME: 2, NO_DESCRIPTOR: 3,
  UNPROVISIONED_AUDIO: 4, QUEUE_END: 5, NO_QUEUE: 6, UNSUPPORTED_FORMAT: 7,
  BAD_ARGUMENT: 8, SEEK_TIMEOUT: 9
};
const VIEW = { REST: 0, SCRUBBING: 1, PAUSED: 2, ENDED: 3, UNKNOWN: 4, SEEKING: 5 };
const REPEAT = { OFF: 0, ALL: 1, ONE: 2 };
const CONTEXT = { NONE: 0, RELEASE: 1, PLAYLIST: 2, QUEUE: 3, HISTORY: 4, SINGLE: 5 };
const REL = 0x4b494e55;
const TRACK = 7;
const ASSET = 1234;
const CODEC_MP3 = 1;
const SOURCE_LOCAL = 0;
const SOURCE_NON_LOCAL = 1;
const FULL_TURN = 360;
const MAX_DEG = 359;
const SEEK_STEP = 32;

const wasmPath = compileSketch(
  path.join(root, 'tests', 'fixtures', 'leafos-state-probe.ts'), 'state-model');
const module = new WebAssembly.Module(fs.readFileSync(wasmPath));
assert.deepEqual(WebAssembly.Module.imports(module), [],
  'the sound machines must be pure AS: no clock, no door, no host import');
const x = new WebAssembly.Instance(module, {}).exports;

function concat(...parts) {
  const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
  let at = 0;
  for (const p of parts) { out.set(p, at); at += p.length; }
  return out;
}

function writeBuffer(ptr, cap, bytes) {
  assert.ok(bytes.length <= cap, `${bytes.length} B overruns the ${cap} B probe buffer`);
  new Uint8Array(x.memory.buffer, ptr >>> 0, bytes.length).set(bytes);
}

function motionLane(fields) {
  return concat(stateLane('state_core', {}), stateLane('state_host', {}),
    stateLane('motion_state', fields));
}

function hostLane(fields) {
  return concat(stateLane('state_core', {}), stateLane('state_host', fields));
}

function tSnap() {
  return {
    status: x.tStatus(), pos: x.tPos(), dur: x.tDur(),
    release: x.tRelease(), track: x.tTrack(), refusal: x.tRefusal()
  };
}

function tInvariants() {
  assert.equal(x.tValid(), 1, `transport invariant broken: ${JSON.stringify(tSnap())}`);
  const s = tSnap();
  assert.ok(s.status >= ST.IDLE && s.status <= ST.UNAVAILABLE, 'status is one of the six');
  if (s.status === ST.ENDED) {
    assert.ok(s.dur >= 0 && s.pos === s.dur, 'ended implies position == duration');
  }
  if (s.dur >= 0) assert.ok(s.pos >= 0 && s.pos <= s.dur, '0 <= position <= duration');
  assert.equal(x.tIsPlaying(), s.status === ST.PLAYING ? 1 : 0,
    'the playing claim comes only from the playing status');
}

function loadLocal(dur = 65000, asset = ASSET, codec = CODEC_MP3) {
  x.tReset();
  assert.equal(x.tLoad(REL, TRACK, dur, SOURCE_LOCAL, asset, codec), RF.NONE,
    'a local provisioned track enters loading');
  tInvariants();
}

function expectNoOp(before, mutate) {
  mutate();
  assert.deepEqual(tSnap(), before, 'an illegal edge must return its input unchanged');
}

function qSnap() {
  return {
    count: x.qCount(), cursor: x.qCursor(), wire: x.qWireIndex(),
    repeat: x.qRepeat(), context: x.qContext(), refusal: x.qRefusal()
  };
}

function qInvariants() {
  assert.equal(x.qValid(), 1, `queue invariant broken: ${JSON.stringify(qSnap())}`);
  const s = qSnap();
  if (s.count === 0) {
    assert.equal(s.cursor, -1, 'an empty queue has no cursor');
    assert.equal(s.wire, 0xffff, 'an empty queue publishes no wire index');
  } else {
    assert.ok(s.cursor >= 0 && s.cursor < s.count, 'cursor is inside the queue');
    assert.ok(s.wire < s.count, 'queue_index < queue_count when count > 0');
    assert.ok(x.qReleaseAt(s.cursor) !== 0 && x.qTrackAt(s.cursor) !== 0,
      'the cursor pair is canonical');
  }
}

function qLoad(entries, context = CONTEXT.RELEASE, start = null) {
  x.qLoadBegin();
  for (const [r, t] of entries) assert.equal(x.qLoadAppend(r, t), RF.NONE);
  return x.qLoadContext(context, start ? start[0] : 0, start ? start[1] : 0);
}

/* ── transport: legal edges and invariants ─────────────────────────────── */
test('transport: six states, every legal edge, and the invariants hold after each', () => {
  x.tReset();
  assert.deepEqual(tSnap(), {
    status: ST.IDLE, pos: 0, dur: -1, release: 0, track: 0, refusal: RF.NONE
  });
  tInvariants(); // idle implies no pair/position and unknown duration

  // load -> loading; play -> playing; tick -> advance -> ended.
  loadLocal(65000);
  assert.deepEqual(tSnap(), {
    status: ST.LOADING, pos: 0, dur: 65000, release: REL, track: TRACK, refusal: RF.NONE
  });
  assert.equal(x.tPlay(), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.PLAYING);
  assert.equal(x.tTick(1000), RF.NONE); tInvariants();
  assert.equal(x.tPos(), 1000);
  assert.equal(x.tTick(64000), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.ENDED);
  assert.equal(x.tPos(), 65000);
  assert.equal(x.tPos(), x.tDur(), 'ended implies position == duration');
  // ended -> play restarts at 0.
  assert.equal(x.tPlay(), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.PLAYING);
  assert.equal(x.tPos(), 0);
  // playing -> pause -> paused -> play.
  assert.equal(x.tPause(), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.PAUSED);
  assert.equal(x.tPlay(), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.PLAYING);
  // stop from every non-idle state returns to idle.
  assert.equal(x.tStop(), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.IDLE);
  loadLocal(1000);
  assert.equal(x.tStop(), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.IDLE);
  loadLocal(1000);
  x.tPlay();
  assert.equal(x.tStop(), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.IDLE);
  loadLocal(1000);
  x.tPlay();
  x.tTick(1000);
  assert.equal(x.tStatus(), ST.ENDED);
  assert.equal(x.tStop(), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.IDLE);
  // unavailable -> stop is legal (idle).
  x.tReset();
  assert.equal(x.tLoad(REL, TRACK, 1000, SOURCE_NON_LOCAL, ASSET, CODEC_MP3),
    RF.NO_AUTHORITY);
  assert.equal(x.tStatus(), ST.UNAVAILABLE);
  assert.equal(x.tStop(), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.IDLE);

  // seek from loading lands paused at that position.
  loadLocal(65000);
  assert.equal(x.tSeek(12000), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.PAUSED);
  assert.equal(x.tPos(), 12000);
  // seek at the duration lands ended.
  assert.equal(x.tSeek(65000), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.ENDED);
  assert.equal(x.tPos(), 65000);
  // leaving ended for an earlier position is paused, never playing.
  assert.equal(x.tSeek(5000), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.PAUSED);
  assert.equal(x.tPos(), 5000);
  // seek while playing below the duration keeps playing.
  assert.equal(x.tPlay(), RF.NONE);
  assert.equal(x.tSeek(9000), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.PLAYING);
  assert.equal(x.tPos(), 9000);

  // unknown duration: tick accumulates and bounds nothing; seek accepts any
  // non-negative position; duration is never coerced to 0.
  loadLocal(-1);
  assert.equal(x.tDur(), -1);
  assert.equal(x.tPlay(), RF.NONE);
  assert.equal(x.tTick(7000), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.PLAYING);
  assert.equal(x.tPos(), 7000);
  assert.equal(x.tSeek(999999), RF.NONE); tInvariants();
  assert.equal(x.tPos(), 999999);
  // reportDuration measures it: 0 and negatives are refused, 65000 lands.
  assert.equal(x.tReportDuration(65000), RF.NONE); tInvariants();
  assert.equal(x.tDur(), 65000);
  assert.equal(x.tPos(), 65000, 'position clamps to a reported shorter duration');
  assert.equal(x.tStatus(), ST.ENDED, 'at a measured duration the track is ended');

  // reportDuration still honours "unknown is not 0": from paused it records
  // -1 and the status stays paused/playing.
  loadLocal(20000);
  assert.equal(x.tSeek(5000), RF.NONE);
  assert.equal(x.tReportDuration(-1), RF.NONE); tInvariants();
  assert.equal(x.tDur(), -1);
  assert.equal(x.tStatus(), ST.PAUSED);
  assert.equal(x.tPos(), 5000);

  // reportPosition / reportEnded are host facts: position reaches the end.
  loadLocal(10000);
  assert.equal(x.tPlay(), RF.NONE);
  assert.equal(x.tReportPosition(4000), RF.NONE); tInvariants();
  assert.equal(x.tPos(), 4000);
  assert.equal(x.tReportPosition(10000), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.ENDED);
  assert.equal(x.tPos(), 10000);
  // reportPosition below the end leaves ended as paused.
  assert.equal(x.tReportPosition(3000), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.PAUSED);
  // reportEnded with a known duration lands ended at the end.
  assert.equal(x.tReportEnded(), RF.NONE); tInvariants();
  assert.equal(x.tStatus(), ST.ENDED);
  assert.equal(x.tPos(), 10000);

  // a non-local source enters unavailable with position 0 and unknown duration.
  x.tReset();
  assert.equal(x.tLoad(REL, TRACK, 65000, SOURCE_NON_LOCAL, ASSET, CODEC_MP3),
    RF.NO_AUTHORITY);
  assert.deepEqual(tSnap(), {
    status: ST.UNAVAILABLE, pos: 0, dur: -1, release: REL, track: TRACK,
    refusal: RF.NO_AUTHORITY
  });
  tInvariants();
  console.log(`STATE_TRANSPORT legal edges ok, states=${Object.keys(ST).length}`);
});

test('transport: every illegal edge is a no-op returning the input unchanged', () => {
  // idle: play, pause, stop, tick, seek, reportDuration(known) are no-ops.
  x.tReset();
  let before = tSnap();
  expectNoOp(before, () => assert.equal(x.tPlay(), RF.NONE));
  expectNoOp(before, () => assert.equal(x.tPause(), RF.NONE));
  expectNoOp(before, () => assert.equal(x.tStop(), RF.NONE));
  expectNoOp(before, () => assert.equal(x.tTick(10), RF.NONE));
  expectNoOp(before, () => assert.equal(x.tSeek(10), RF.NONE));
  expectNoOp(before, () => assert.equal(x.tReportDuration(500), RF.NONE));
  expectNoOp(before, () => assert.equal(x.tReportPosition(5), RF.NONE));
  expectNoOp(before, () => assert.equal(x.tReportEnded(), RF.NONE));

  // loading: pause, tick, stop? stop is legal; pause/tick are no-ops.
  loadLocal(10000);
  before = tSnap();
  expectNoOp(before, () => assert.equal(x.tPause(), RF.NONE));
  expectNoOp(before, () => assert.equal(x.tTick(10), RF.NONE));
  // negative control: the same helper MUST fail when the state actually moves.
  assert.throws(() => expectNoOp(before, () => assert.equal(x.tPlay(), RF.NONE)),
    'the no-op assertion caught a legal transition as a change');

  // playing: play is a no-op.
  loadLocal(10000);
  x.tPlay();
  before = tSnap();
  expectNoOp(before, () => assert.equal(x.tPlay(), RF.NONE));

  // paused: pause and tick are no-ops.
  loadLocal(10000);
  x.tSeek(1000);
  before = tSnap();
  expectNoOp(before, () => assert.equal(x.tPause(), RF.NONE));
  expectNoOp(before, () => assert.equal(x.tTick(100), RF.NONE));

  // ended: pause and tick are no-ops.
  loadLocal(10000);
  x.tPlay(); x.tTick(10000);
  assert.equal(x.tStatus(), ST.ENDED);
  before = tSnap();
  expectNoOp(before, () => assert.equal(x.tPause(), RF.NONE));
  expectNoOp(before, () => assert.equal(x.tTick(100), RF.NONE));

  // unavailable: play, pause, tick, seek are no-ops.
  x.tReset();
  x.tLoad(REL, TRACK, 1000, SOURCE_NON_LOCAL, ASSET, CODEC_MP3);
  before = tSnap();
  expectNoOp(before, () => assert.equal(x.tPlay(), RF.NONE));
  expectNoOp(before, () => assert.equal(x.tPause(), RF.NONE));
  expectNoOp(before, () => assert.equal(x.tTick(100), RF.NONE));
  expectNoOp(before, () => assert.equal(x.tSeek(100), RF.NONE));
  expectNoOp(before, () => assert.equal(x.tReportDuration(500), RF.NONE));
  console.log('STATE_TRANSPORT illegal edges no-op + negative control ok');
});

test('transport: every named refusal code is reachable and changes no coerced fact', () => {
  // 1 NO_AUTHORITY / PLAYBACK_NO_LOCAL_FILE
  x.tReset();
  assert.equal(x.tLoad(REL, TRACK, 1000, SOURCE_NON_LOCAL, ASSET, CODEC_MP3),
    RF.NO_AUTHORITY);
  assert.equal(x.tRefusal(), RF.NO_AUTHORITY);
  // 3 NO_DESCRIPTOR (-1 asset)
  x.tReset();
  assert.equal(x.tLoad(REL, TRACK, 1000, SOURCE_LOCAL, -1, CODEC_MP3),
    RF.NO_DESCRIPTOR);
  assert.equal(x.tStatus(), ST.UNAVAILABLE);
  assert.equal(x.tRefusal(), RF.NO_DESCRIPTOR);
  // 4 UNPROVISIONED_AUDIO (0 asset)
  x.tReset();
  assert.equal(x.tLoad(REL, TRACK, 1000, SOURCE_LOCAL, 0, CODEC_MP3),
    RF.UNPROVISIONED_AUDIO);
  assert.equal(x.tRefusal(), RF.UNPROVISIONED_AUDIO);
  // 7 UNSUPPORTED_FORMAT (codec outside the wire enum)
  x.tReset();
  assert.equal(x.tLoad(REL, TRACK, 1000, SOURCE_LOCAL, ASSET, 8),
    RF.UNSUPPORTED_FORMAT);
  assert.equal(x.tRefusal(), RF.UNSUPPORTED_FORMAT);

  // 8 BAD_ARGUMENT: bad pair / bad duration on load leave the previous state
  // untouched; bad duration/delta/position are refused, never coerced.
  loadLocal(10000);
  x.tPlay();
  x.tTick(2000);
  const before = tSnap();
  assert.equal(x.tLoad(0, TRACK, 1000, SOURCE_LOCAL, ASSET, CODEC_MP3),
    RF.BAD_ARGUMENT);
  assert.deepEqual({ ...tSnap(), refusal: before.refusal }, before);
  assert.equal(x.tRefusal(), RF.BAD_ARGUMENT);
  loadLocal(10000);
  x.tPlay(); x.tTick(2000);
  const before2 = tSnap();
  assert.equal(x.tLoad(REL, 0, 1000, SOURCE_LOCAL, ASSET, CODEC_MP3),
    RF.BAD_ARGUMENT);
  assert.deepEqual({ ...tSnap(), refusal: before2.refusal }, before2);
  assert.equal(x.tLoad(REL, TRACK, 0, SOURCE_LOCAL, ASSET, CODEC_MP3),
    RF.BAD_ARGUMENT);
  assert.equal(x.tLoad(REL, TRACK, -2, SOURCE_LOCAL, ASSET, CODEC_MP3),
    RF.BAD_ARGUMENT);
  loadLocal(10000);
  x.tPlay(); x.tTick(2000);
  assert.equal(x.tReportDuration(0), RF.BAD_ARGUMENT);
  assert.equal(x.tDur(), 10000, 'reportDuration(0) never coerces the measured duration');
  assert.equal(x.tPos(), 2000);
  assert.equal(x.tReportDuration(-2), RF.BAD_ARGUMENT);
  assert.equal(x.tDur(), 10000);
  assert.equal(x.tTick(-1), RF.BAD_ARGUMENT);
  assert.equal(x.tPos(), 2000);
  assert.equal(x.tSeek(-5), RF.BAD_ARGUMENT);
  assert.equal(x.tPos(), 2000);
  assert.equal(x.tReportPosition(-5), RF.BAD_ARGUMENT);
  assert.equal(x.tReportPosition(-1), RF.UNKNOWN_TIME);
  assert.equal(x.tPos(), 2000, 'an UNKNOWN position is refused, never a zero');
  assert.equal(x.tReportError(0), RF.BAD_ARGUMENT);
  /* 9 is now the named AS-side SEEK_TIMEOUT (state_host media_refusal 79);
   * 10 is the out-of-range code refused as BAD_ARGUMENT. */
  assert.equal(x.tReportError(RF.SEEK_TIMEOUT), RF.SEEK_TIMEOUT);
  assert.equal(x.tReportError(10), RF.BAD_ARGUMENT);
  assert.equal(x.tReportHostPlaying(-1), RF.NO_AUTHORITY);
  assert.equal(x.tRefusal(), RF.NO_AUTHORITY);

  // 2 UNKNOWN_TIME: reportEnded without a measured duration is refused and
  // does not invent a duration to reach ended.
  loadLocal(-1);
  x.tPlay();
  x.tTick(500);
  const beforeUnknown = tSnap();
  assert.equal(x.tReportEnded(), RF.UNKNOWN_TIME);
  assert.equal(x.tStatus(), ST.PLAYING);
  assert.equal(x.tPos(), 500);
  assert.equal(x.tDur(), -1);
  assert.equal(x.tRefusal(), RF.UNKNOWN_TIME);
  // and a known duration that is then retracted cannot leave an ended track.
  loadLocal(1000);
  x.tPlay(); x.tTick(1000);
  assert.equal(x.tStatus(), ST.ENDED);
  assert.equal(x.tReportDuration(-1), RF.UNKNOWN_TIME);
  assert.equal(x.tStatus(), ST.ENDED);
  assert.equal(x.tDur(), 1000);

  // reportError carries a host refusal into unavailable with no clock.
  x.tReset();
  x.tLoad(REL, TRACK, 5000, SOURCE_LOCAL, ASSET, CODEC_MP3);
  assert.equal(x.tReportError(RF.UNSUPPORTED_FORMAT), RF.UNSUPPORTED_FORMAT);
  assert.deepEqual(tSnap(), {
    status: ST.UNAVAILABLE, pos: 0, dur: -1, release: REL, track: TRACK,
    refusal: RF.UNSUPPORTED_FORMAT
  });
  tInvariants();
  // host playing fact: only a loaded transport may be claimed playing.
  x.tReset();
  assert.equal(x.tReportHostPlaying(1), RF.NONE);
  assert.equal(x.tStatus(), ST.IDLE);
  loadLocal(3000);
  assert.equal(x.tReportHostPlaying(1), RF.NONE);
  assert.equal(x.tStatus(), ST.PLAYING);
  tInvariants();
  assert.equal(x.tReportHostPlaying(0), RF.NONE);
  assert.equal(x.tStatus(), ST.PAUSED);
  tInvariants();
  console.log('STATE_TRANSPORT refusals none..bad_argument all named and checked');
});

/* ── queue: controls, edges, repeat modes, capacity ────────────────────── */
test('queue: loadContext, next/prev inside context, repeat modes, empty and edges', () => {
  x.qReset();
  assert.deepEqual(qSnap(), {
    count: 0, cursor: -1, wire: 0xffff, repeat: REPEAT.OFF, context: CONTEXT.NONE,
    refusal: RF.NONE
  });
  qInvariants();

  // loadContext with a start pair puts the cursor on that pair.
  const entries = [[10, 1], [10, 2], [10, 3]];
  assert.equal(qLoad(entries, CONTEXT.RELEASE, [10, 2]), RF.NONE);
  assert.equal(x.qCount(), 3);
  assert.equal(x.qCursor(), 1);
  assert.equal(x.qContext(), CONTEXT.RELEASE);
  assert.equal(x.qCurrentRelease(), 10);
  assert.equal(x.qCurrentTrack(), 2);
  qInvariants();

  // repeat off: next moves inside, edge does not move and answers QUEUE_END.
  assert.equal(x.qNext(), RF.NONE); assert.equal(x.qCursor(), 2);
  assert.equal(x.qNext(), RF.QUEUE_END); assert.equal(x.qCursor(), 2);
  assert.equal(x.qRefusal(), RF.QUEUE_END);
  assert.equal(x.qPrev(), RF.NONE); assert.equal(x.qCursor(), 1);
  assert.equal(x.qPrev(), RF.NONE); assert.equal(x.qCursor(), 0);
  assert.equal(x.qPrev(), RF.QUEUE_END); assert.equal(x.qCursor(), 0);
  // repeat one never moves.
  assert.equal(x.qSetRepeat(REPEAT.ONE), RF.NONE);
  assert.equal(x.qNext(), RF.NONE); assert.equal(x.qCursor(), 0);
  assert.equal(x.qPrev(), RF.NONE); assert.equal(x.qCursor(), 0);
  // repeat all wraps at both edges and only when >1 entry.
  assert.equal(x.qSetRepeat(REPEAT.ALL), RF.NONE);
  assert.equal(x.qNext(), RF.NONE); assert.equal(x.qCursor(), 1);
  assert.equal(x.qMoveCursor(2), RF.NONE);
  assert.equal(x.qNext(), RF.NONE); assert.equal(x.qCursor(), 0);
  assert.equal(x.qPrev(), RF.NONE); assert.equal(x.qCursor(), 2);
  // a single-entry repeat-all context has nowhere to wrap: a stop.
  assert.equal(qLoad([[20, 1]], CONTEXT.SINGLE, [20, 1]), RF.NONE);
  assert.equal(x.qCount(), 1); assert.equal(x.qCursor(), 0);
  assert.equal(x.qNext(), RF.QUEUE_END); assert.equal(x.qCursor(), 0);
  assert.equal(x.qPrev(), RF.QUEUE_END); assert.equal(x.qCursor(), 0);
  // empty queue: next/prev answer NO_QUEUE and do not move.
  x.qReset();
  assert.equal(x.qNext(), RF.NO_QUEUE);
  assert.equal(x.qCursor(), -1);
  assert.equal(x.qRefusal(), RF.NO_QUEUE);
  assert.equal(x.qPrev(), RF.NO_QUEUE);
  assert.equal(x.qCursor(), -1);
  qInvariants();
  console.log('QUEUE edges/repeat/empty ok');
});

test('queue: capacity 64, atomic load refusal, mutators and named refusals', () => {
  x.qReset();
  assert.equal(x.qCapacity(), 64);
  // 64 entries fit; the 65th staging call refuses and the commit is a no-op.
  const sixtyFour = Array.from({ length: 64 }, (_, i) => [100 + i, i + 1]);
  assert.equal(qLoad(sixtyFour, CONTEXT.QUEUE, [100, 1]), RF.NONE);
  assert.equal(x.qCount(), 64);
  qInvariants();
  const before = qSnap();
  x.qLoadBegin();
  for (const [r, t] of sixtyFour) assert.equal(x.qLoadAppend(r, t), RF.NONE);
  assert.equal(x.qLoadAppend(999, 1), RF.BAD_ARGUMENT, 'the 65th entry is refused');
  assert.equal(x.qLoadContext(CONTEXT.QUEUE, 0, 0), RF.BAD_ARGUMENT,
    'a refused staging commit is a no-op');
  assert.deepEqual(qSnap(), { ...before, refusal: RF.BAD_ARGUMENT });
  // a fresh load of 65 entries leaves the previous queue untouched too.
  x.qLoadBegin();
  for (const [r, t] of sixtyFour) assert.equal(x.qLoadAppend(r, t), RF.NONE);
  assert.equal(x.qLoadAppend(1000, 1), RF.BAD_ARGUMENT);
  assert.equal(x.qLoadContext(CONTEXT.QUEUE, 0, 0), RF.BAD_ARGUMENT);
  assert.equal(x.qCount(), 64);
  // duplicate staging also refuses atomically.
  x.qLoadBegin();
  assert.equal(x.qLoadAppend(1, 1), RF.NONE);
  assert.equal(x.qLoadAppend(1, 1), RF.BAD_ARGUMENT);
  assert.equal(x.qLoadContext(CONTEXT.QUEUE, 0, 0), RF.BAD_ARGUMENT);
  assert.equal(x.qCount(), 64);

  // append refuses at capacity, sets the queue context and keeps the cursor.
  qLoad([[10, 1], [10, 2]], CONTEXT.RELEASE, [10, 2]);
  assert.equal(x.qCursor(), 1);
  assert.equal(x.qAppend(10, 3), RF.NONE);
  assert.equal(x.qCount(), 3);
  assert.equal(x.qCursor(), 1, 'append keeps the current entry under the cursor');
  assert.equal(x.qContext(), CONTEXT.QUEUE, 'a hand-queued entry makes the context the queue');
  // duplicate append and bad pair refuse.
  assert.equal(x.qAppend(10, 3), RF.BAD_ARGUMENT);
  assert.equal(x.qAppend(0, 3), RF.BAD_ARGUMENT);
  assert.equal(x.qAppend(10, 0), RF.BAD_ARGUMENT);
  assert.equal(x.qCount(), 3);

  // moveCursor range.
  assert.equal(x.qMoveCursor(-1), RF.BAD_ARGUMENT);
  assert.equal(x.qMoveCursor(3), RF.BAD_ARGUMENT);
  assert.equal(x.qCursor(), 1);
  assert.equal(x.qMoveCursor(2), RF.NONE);
  assert.equal(x.qCursor(), 2);

  // remove keeps the current pair where possible and parks at the end.
  assert.equal(x.qMoveCursor(1), RF.NONE); // pair (10,2)
  assert.equal(x.qRemove(0), RF.NONE); // removes (10,1); cursor shifts left
  assert.deepEqual([x.qCurrentRelease(), x.qCurrentTrack()], [10, 2]);
  assert.equal(x.qCount(), 2);
  // removing the current entry lands on the nearest remaining.
  assert.equal(x.qRemove(0), RF.NONE);
  assert.equal(x.qCount(), 1);
  assert.deepEqual([x.qCurrentRelease(), x.qCurrentTrack()], [10, 3]);
  qInvariants();

  // move keeps the current pair under the cursor.
  qLoad([[30, 1], [30, 2], [30, 3]], CONTEXT.RELEASE, [30, 1]);
  assert.equal(x.qCursor(), 0);
  assert.equal(x.qMove(0, 2), RF.NONE);
  assert.equal(x.qCursor(), 2, 'the current pair followed the move');
  assert.deepEqual([x.qCurrentRelease(), x.qCurrentTrack()], [30, 1]);
  assert.equal(x.qReleaseAt(0), 30);
  assert.equal(x.qTrackAt(0), 2, 'the old first entry shifted into slot 0');
  assert.equal(x.qMove(9, 0), RF.BAD_ARGUMENT);
  assert.equal(x.qMove(0, 9), RF.BAD_ARGUMENT);

  // clear drops entries/context, keeps repeat and returns no cursor.
  assert.equal(x.qSetRepeat(REPEAT.ALL), RF.NONE);
  assert.equal(x.qClear(), RF.NONE);
  assert.equal(x.qCount(), 0);
  assert.equal(x.qCursor(), -1);
  assert.equal(x.qWireIndex(), 0xffff);
  assert.equal(x.qRepeat(), REPEAT.ALL, 'clear keeps the repeat setting');
  assert.equal(x.qContext(), CONTEXT.NONE);
  qInvariants();

  // invalid repeat/context/start pair refuse by name and change nothing.
  qLoad([[40, 1], [40, 2]], CONTEXT.RELEASE, [40, 1]);
  const stable = qSnap();
  assert.equal(x.qSetRepeat(3), RF.BAD_ARGUMENT);
  assert.equal(x.qSetRepeat(255), RF.BAD_ARGUMENT);
  assert.deepEqual({ ...qSnap(), refusal: stable.refusal }, stable);
  assert.equal(x.qLoadContext(6, 0, 0), RF.BAD_ARGUMENT);
  assert.equal(x.qLoadContext(CONTEXT.RELEASE, 40, 0), RF.BAD_ARGUMENT,
    'a half pair start is refused');
  assert.equal(x.qCount(), 2);
  // repeat one/all codes are the wire queue_repeat enum 0/1/2.
  assert.deepEqual([x.qRepeatOff(), x.qRepeatAll(), x.qRepeatOne()], [0, 1, 2]);
  console.log('QUEUE capacity/context/mutators/refusals ok');
});

/* ── playing view: pure confirmed-fact angle and SEEKING hold ─────────── */
test('playing-view: modes, 60-tick scrub arm/expire and the confirmed-fact angle', () => {
  x.vReset();
  assert.equal(x.vMode(), VIEW.REST);
  assert.equal(x.vModeFor(ST.PLAYING, 1, 0), VIEW.REST);
  assert.equal(x.vModeFor(ST.PAUSED, 1, 0), VIEW.PAUSED);
  assert.equal(x.vModeFor(ST.ENDED, 1, 0), VIEW.ENDED);
  assert.equal(x.vModeFor(ST.PLAYING, 0, 0), VIEW.UNKNOWN);
  assert.equal(x.vModeFor(ST.UNAVAILABLE, 1, 0), VIEW.UNKNOWN);
  assert.equal(x.vModeFor(ST.PLAYING, 1, 1), VIEW.SEEKING,
    'a pending seek is its own named mode');

  // scrub arm -> 60-tick window -> expires to the transport mode.
  assert.equal(x.vScrubWindow(), 60);
  assert.equal(x.vArmScrub(ST.PLAYING, 1, 0), VIEW.SCRUBBING);
  assert.equal(x.vScrubTicks(), 60);
  for (let i = 0; i < 59; i++) x.vTickScrub(ST.PAUSED, 1, 0);
  assert.equal(x.vMode(), VIEW.SCRUBBING, 'the window has not expired at 59 ticks');
  assert.equal(x.vTickScrub(ST.PAUSED, 1, 0), VIEW.PAUSED,
    'at zero ticks the scrub expires to the paused mode');
  x.vArmScrub(ST.PLAYING, 1, 0);
  for (let i = 0; i < 10; i++) x.vTickScrub(ST.PLAYING, 1, 0);
  assert.equal(x.vScrubTicks(), 50);
  x.vArmScrub(ST.PLAYING, 1, 0);
  assert.equal(x.vScrubTicks(), 60);
  assert.equal(x.vMode(), VIEW.SCRUBBING);
  for (let i = 0; i < 60; i++) x.vTickScrub(ST.PLAYING, 1, 0);
  assert.equal(x.vMode(), VIEW.REST);

  // Option A: angle = (360 * confirmedPosMs) / confirmedDurMs clamped 0..359.
  x.vReset();
  assert.equal(x.vFrame(26000, 65000, ST.PLAYING, 0), 144);
  assert.equal(x.vMode(), VIEW.REST);
  assert.equal(x.vLastDegrees(), 144);
  assert.equal(x.vHasConfirmedAngle(), 1);
  assert.equal(x.vFrame(0, 65000, ST.PAUSED, 0), 0);
  assert.equal(x.vMode(), VIEW.PAUSED);
  assert.equal(x.vFrame(65000, 65000, ST.ENDED, 0), 359,
    'a full track saturates at 359 degrees, never wraps to 0');
  assert.equal(x.vMode(), VIEW.ENDED);
  assert.equal(x.vFrame(999999, 1000, ST.PLAYING, 0), 359,
    'an over-running confirmed position is clamped');
  assert.equal(x.vFrame(26000, -1, ST.PLAYING, 0), 359,
    'an unknown duration holds the last confirmed angle');
  assert.equal(x.vMode(), VIEW.UNKNOWN);

  // SEEKING holds the last confirmed angle until host convergence or timeout.
  x.vReset();
  assert.equal(x.vFrame(26000, 65000, ST.PLAYING, 0), 144);
  for (let i = 0; i < 5; i++) {
    assert.equal(x.vFrame(26000, 65000, ST.PLAYING, 1), 144,
      `held frame ${i} did not move while pendingSeek`);
    assert.equal(x.vMode(), VIEW.SEEKING);
  }
  assert.equal(x.vFrame(45500, 65000, ST.PLAYING, 0), 252,
    'on convergence the ring follows the newly confirmed host facts');
  assert.equal(x.vMode(), VIEW.REST);

  // UNAVAILABLE holds the last confirmed angle and names UNKNOWN mode.
  assert.equal(x.vFrame(45500, 65000, ST.UNAVAILABLE, 0), 252);
  assert.equal(x.vMode(), VIEW.UNKNOWN);

  // model constants exported by the playing view
  assert.equal(x.vFullTurn(), 360);
  assert.equal(x.vMaxDegrees(), 359);
  assert.equal(x.vViewSeeking(), VIEW.SEEKING);
  console.log('PLAYING_VIEW modes/scrub/confirmed-angle/seeking-hold ok');
});

/* ── transport commandSeek / adoptHostFacts: the one bounded machine ───── */
test('transport: commandSeek -> bounded pendingSeek -> convergence, timeout and refusals', () => {
  x.tReset();
  assert.equal(x.tSeekBudget(), 30);
  assert.equal(x.tSeekAxisMax(), 255);
  assert.equal(x.tRefusalSeekTimeout(), 9);

  /* FF tap: ONE command axis, bounded budget, no movement of the transport
   * clock until the host confirms the new facts. */
  assert.equal(x.tLoad(REL, TRACK, 65000, SOURCE_LOCAL, ASSET, CODEC_MP3), RF.NONE);
  assert.equal(x.tAdoptHostFacts(26000, 65000, ASSET), RF.NONE);
  assert.equal(x.tReportHostPlaying(1), RF.NONE);
  assert.equal(x.tCommandSeek(SEEK_STEP), RF.NONE);
  const axis = x.tTakeSeekCommand();
  assert.equal(axis, Math.floor((255 * 26) / 65) + 32, 'one normalized seek axis');
  assert.equal(x.tTakeSeekCommand(), -1, 'the command is consumed exactly once');
  assert.equal(x.tPendingSeek(), 1);
  assert.equal(x.tSeekTicksLeft(), 30);
  tInvariants();

  /* Rapid double FF while pending emits NO second command. */
  assert.equal(x.tCommandSeek(SEEK_STEP), RF.NONE);
  assert.equal(x.tTakeSeekCommand(), -1, 'a second tap coalesces into the one command');
  assert.equal(x.tSeekTicksLeft(), 30, 'a second tap does not refresh the budget');

  /* Five presents with delayed convergence hold the pending state. */
  for (let i = 0; i < 5; i++) {
    assert.equal(x.tAdoptHostFacts(26000, 65000, ASSET), RF.NONE);
    assert.equal(x.tPendingSeek(), 1);
    assert.equal(x.tSeekTicksLeft(), 30 - (i + 1));
    tInvariants();
  }
  const targetMs = Math.floor((65000 * axis) / 255);
  assert.equal(x.tAdoptHostFacts(targetMs, 65000, ASSET), RF.NONE,
    'convergence clears the pending seek');
  assert.equal(x.tPendingSeek(), 0);
  assert.equal(x.tRefusal(), RF.NONE);
  assert.equal(x.tPos(), targetMs);
  tInvariants();

  /* A seek that never converges times out with the named SEEK_TIMEOUT and
   * clears pendingSeek so the ring resumes following confirmed facts. */
  assert.equal(x.tCommandSeek(-SEEK_STEP), RF.NONE);
  assert.ok(x.tTakeSeekCommand() >= 0);
  for (let i = 0; i < 29; i++) {
    assert.equal(x.tAdoptHostFacts(targetMs, 65000, ASSET), RF.NONE);
    assert.equal(x.tPendingSeek(), 1);
    tInvariants();
  }
  assert.equal(x.tAdoptHostFacts(targetMs, 65000, ASSET), RF.SEEK_TIMEOUT,
    'the 30th present names SEEK_TIMEOUT');
  assert.equal(x.tPendingSeek(), 0);
  assert.equal(x.tRefusal(), RF.SEEK_TIMEOUT);
  tInvariants();

  /* No duration, no track and unprovisioned asset refuse without a command. */
  x.tReset();
  assert.equal(x.tCommandSeek(SEEK_STEP), RF.NO_AUTHORITY);
  assert.equal(x.tTakeSeekCommand(), -1);
  tInvariants();
  x.tReset();
  x.tLoad(REL, TRACK, -1, SOURCE_LOCAL, ASSET, CODEC_MP3);
  assert.equal(x.tAdoptHostFacts(0, -1, ASSET), RF.NONE);
  assert.equal(x.tCommandSeek(SEEK_STEP), RF.UNKNOWN_TIME);
  assert.equal(x.tTakeSeekCommand(), -1);
  tInvariants();
  x.tReset();
  x.tLoad(REL, TRACK, 65000, SOURCE_LOCAL, 0, CODEC_MP3);
  assert.equal(x.tCommandSeek(SEEK_STEP), RF.UNPROVISIONED_AUDIO);
  assert.equal(x.tTakeSeekCommand(), -1);
  tInvariants();
  x.tReset();
  x.tAdoptHostFacts(0, -1, -1);
  assert.equal(x.tStatus(), ST.IDLE, 'no confirmed facts and no pair is idle');
  assert.equal(x.tCommandSeek(SEEK_STEP), RF.NO_AUTHORITY);
  assert.equal(x.tTakeSeekCommand(), -1);
  tInvariants();
  assert.equal(x.tRecordRefusal(RF.SEEK_TIMEOUT), RF.SEEK_TIMEOUT);
  assert.equal(x.tRecordRefusal(10), RF.BAD_ARGUMENT);
  tInvariants();

  /* Saturation, pause/resume/end: status comes from host facts + host answer. */
  x.tReset();
  x.tLoad(REL, TRACK, 65000, SOURCE_LOCAL, ASSET, CODEC_MP3);
  assert.equal(x.tReportHostPlaying(1), RF.NONE);
  assert.equal(x.tAdoptHostFacts(0, 65000, ASSET), RF.NONE);
  assert.equal(x.tStatus(), ST.PLAYING);
  assert.equal(x.tCommandSeek(SEEK_STEP * 100), RF.NONE);
  assert.equal(x.tTakeSeekCommand(), 255, 'a large FF saturates at axis 255');
  assert.equal(x.tAdoptHostFacts(65000, 65000, ASSET), RF.NONE);
  assert.equal(x.tStatus(), ST.ENDED);
  assert.equal(x.tPendingSeek(), 0);
  tInvariants();
  assert.equal(x.tReportHostPlaying(0), RF.NONE);
  assert.equal(x.tAdoptHostFacts(0, 65000, ASSET), RF.NONE);
  assert.equal(x.tStatus(), ST.PAUSED, 'pause after restart derives from host answer');
  tInvariants();
  assert.equal(x.tReportHostPlaying(1), RF.NONE);
  assert.equal(x.tAdoptHostFacts(1000, 65000, ASSET), RF.NONE);
  assert.equal(x.tStatus(), ST.PLAYING, 'resume derives from the host answer');
  tInvariants();
  console.log('TRANSPORT commandSeek/budget/convergence/timeout/saturation/pause-resume ok');
});

/* ── World host-fact getters over the state_host lane ──────────────────── */
test('World: host-fact getters read the state_host lane, absent -> documented defaults', () => {
  const lane = hostLane({
    media_status: 3, media_release_id: 42, media_track_no: 7,
    media_pos_ms: 1234, media_dur_ms: -1, queue_index: 1, queue_count: 3,
    queue_repeat: 2, queue_context: 4, media_refusal: 5,
    media_audio_asset: -1, media_codec: 3, media_bits: 24,
    media_channels: 2, media_rate: 48000
  });
  writeBuffer(x.wBufPtr(), x.wBufCap(), lane);
  assert.equal(x.wBind(lane.length), 1);
  assert.equal(x.wMediaStatus(), 3);
  assert.equal(x.wMediaReleaseId(), 42);
  assert.equal(x.wMediaTrackNo(), 7);
  assert.equal(x.wQueueIndex(), 1);
  assert.equal(x.wQueueCount(), 3);
  assert.equal(x.wQueueRepeat(), 2);
  assert.equal(x.wQueueContext(), 4);
  assert.equal(x.wMediaRefusal(), 5);
  assert.ok(x.wQueueIndex() < x.wQueueCount(), 'queue_index < queue_count invariant');
  assert.equal(x.wHostMediaPosMs(), 1234, 'hostMediaPosMs (id 73)');
  assert.equal(x.wHostMediaDurMs(), -1, 'hostMediaDurMs (id 74)');
  assert.equal(x.wHostAudioAsset(), -1, 'hostAudioAsset (id 80)');
  assert.equal(x.wMediaPosMs(), 1234);
  assert.equal(x.wMediaDurMs(), -1);
  assert.equal(x.wMediaAudioAsset(), -1);
  assert.equal(x.wMediaCodec(), 3);
  assert.equal(x.wMediaBits(), 24);
  assert.equal(x.wMediaChannels(), 2);
  assert.equal(x.wMediaRate(), 48000);

  // Absent lane: every getter returns its documented default, never stale.
  assert.equal(x.wBind(0), 0);
  assert.equal(x.wPresent(), 0);
  assert.equal(x.wMediaStatus(), 0);
  assert.equal(x.wMediaReleaseId(), 0);
  assert.equal(x.wMediaTrackNo(), 0);
  assert.equal(x.wQueueIndex(), 0xffff);
  assert.equal(x.wQueueCount(), 0);
  assert.equal(x.wQueueRepeat(), 0);
  assert.equal(x.wQueueContext(), 0);
  assert.equal(x.wMediaRefusal(), 0);
  assert.equal(x.wHostMediaPosMs(), 0);
  assert.equal(x.wHostMediaDurMs(), -1);
  assert.equal(x.wHostAudioAsset(), -1);
  assert.equal(x.wMediaPosMs(), 0);
  assert.equal(x.wMediaDurMs(), -1);
  assert.equal(x.wMediaAudioAsset(), -1);
  assert.equal(x.wMediaCodec(), 0);
  assert.equal(x.wMediaBits(), 0);
  assert.equal(x.wMediaChannels(), 0);
  assert.equal(x.wMediaRate(), 0);
  console.log('WORLD_HOST_FACTS defaults and lane decode ok');
});

/* ── model source guards: pure AS, no clock, no allocation in methods ──── */
test('sound machines are integer-only and clock-free, and pages read the new fields', () => {
  const files = ['src/sound/transport.ts', 'src/sound/queue.ts',
    'src/sound/playing-view.ts'];
  for (const rel of files) {
    const text = fs.readFileSync(path.join(root, rel), 'utf8');
    const code = text.split('\n')
      .filter((line) => {
        const t = line.trim();
        return !(t.startsWith('/*') || t.startsWith('*') || t.startsWith('//'));
      }).join('\n');
    assert.doesNotMatch(code, /\b(?:Date|performance|setTimeout|requestAnimationFrame|Math\.random)\b/,
      `${rel}: no clock, timer or RNG`);
    assert.doesNotMatch(code, /\b(?:f32|f64|float|double)\b/, `${rel}: integer only`);
    assert.doesNotMatch(code, /authoredWorld\(\)/, `${rel}: the pure machine never writes the store`);
  }
  const playing = fs.readFileSync(path.join(root, 'src', 'pages', 'playing.ts'), 'utf8');
  const settings = fs.readFileSync(path.join(root, 'src', 'pages', 'settings.ts'), 'utf8');
  for (const legacy of ['world.playing', 'world.mediaPos', 'world.mediaDur',
    'world.seek', 'world.scrub', 'world.volume', 'world.repeat']) {
    assert.ok(!new RegExp(`${legacy.replace('.', '\\.')}\\b`).test(playing),
      `PLAYING must not read legacy state_core field ${legacy}`);
    assert.ok(!new RegExp(`${legacy.replace('.', '\\.')}\\b`).test(settings),
      `SETTINGS must not read legacy state_core field ${legacy}`);
  }
  assert.match(settings, /world\.mediaStatus/, 'SETTINGS reads the new status field');
  assert.match(settings, /world\.mediaPosMs/, 'SETTINGS reads the new position field');
  // the model, not the page, owns the step constants.
  assert.doesNotMatch(playing, /const SEEK_STEP/);
  assert.doesNotMatch(settings, /const CROSSFADE_STEP/);
  assert.equal(x.vSeekStep(), 32);
  assert.equal(x.vCrossfadeStep(), 5);
  assert.equal(x.vFadeMsPerUnit(), 100);
  console.log('STATE_MODEL guards: pure AS, no clock, pages on state_host fields');
});
