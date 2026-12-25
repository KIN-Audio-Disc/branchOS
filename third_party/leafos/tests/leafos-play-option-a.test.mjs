/* leafos-play-option-a.test.mjs — the Option A play-screen contract, end to end.
 *
 * ONE authority: `src/sound/transport.ts` TRANSPORT. The host owns the audible
 * element and publishes confirmed facts through state_host ids 73/74/80;
 * every ring angle comes from those facts, and every command goes through one
 * bounded `pendingSeek` with a 30-present tick budget. This suite drives the
 * SHIPPED guest against a deterministic host adapter that mirrors the guest's
 * authored publish (ids 70..72, 75..79) back into the lane exactly as
 * creativeBridge / encodeShellState does. No pinned door, pin file or generated
 * binding is changed.
 */
import assert from 'node:assert/strict';
import test from 'node:test';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';
import {
  compileSketch, createCore, instantiateSketch, assertShippedImportSet,
  appendStateHost, decodeRecord, frameBytes, UNBOUND_ALBATROSS,
  HOST_FACT_DEFAULTS
} from '../tools/sketch-host.mjs';
import { OPS, fixedPayloadSize } from
  '../third_party/kin-engines/kdp/ops/generated/ops_host.mjs';
import { parsePageRing } from '../tools/parse-page-ring.mjs';
import { root } from './harness.mjs';

const ENTRY = join(root, 'src', 'entry.ts');
const MODULE = new WebAssembly.Module(readFileSync(compileSketch(ENTRY, 'option-a')));
assertShippedImportSet(MODULE);
const OPS_DOC = JSON.parse(readFileSync(
  join(root, 'third_party', 'kin-engines', 'kdp', 'ops', 'ops.json'), 'utf8'));
const byCode = (code) => OPS.find((op) => op.opcode === code);
const fixedLen = (op) => fixedPayloadSize({
  ...op, wire: (op.wire ?? []).filter((f) => fixedPayloadSize({ wire: [f] }) >= 0),
});
const width = (type) => Math.max(0, fixedPayloadSize({ wire: [`${type} _`] }));

function decodeOps(stream) {
  const ops = [];
  let at = 0;
  while (at + 2 <= stream.length) {
    const n = stream[at] | (stream[at + 1] << 8);
    at += 2;
    assert.ok(n > 0 && at + n <= stream.length, 'a segment overruns the stream');
    let p = at + OPS_DOC.wire.header_bytes;
    while (p < at + n) {
      const op = byCode(stream[p]);
      assert.ok(op, `unknown opcode 0x${stream[p].toString(16)}`);
      p += 1;
      const start = p;
      p += fixedLen(op);
      const blob = OPS_DOC.ops.find((row) => row.name === op.name)?.blob;
      if (blob?.fixed !== undefined) p += blob.fixed;
      else if (blob) {
        let off = 0;
        for (const field of op.wire ?? []) {
          const [type, word] = field.split(' ');
          if (word === blob.len_field) break;
          off += width(type);
        }
        p += stream[start + off] * (blob.unit ?? 1);
      }
      assert.ok(p <= at + n, `${op.name}: payload overruns the frame`);
      ops.push({ name: op.name, payload: stream.subarray(start, p) });
      if (op.name === 'end_frame') break;
    }
    assert.equal(p, at + n, 'a segment ends exactly at its END_FRAME CRC');
    at += n;
  }
  assert.equal(at, stream.length, 'a partial [u16 length] record was published');
  return ops;
}

/* The coloured progress sweep is the ONLY arc with a0 == 0. */
const playArcs = (stream) => decodeOps(stream)
  .filter((op) => op.name === 'arc')
  .map((op) => op.payload)
  .filter((p) => (p[6] | (p[7] << 8)) === 0)
  .map((p) => p[8] | (p[9] << 8));
const textLabels = (stream) => decodeOps(stream)
  .filter((op) => op.name === 'text')
  .map((op) => new TextDecoder().decode(op.payload.subarray(16, 16 + op.payload[10])));

/* The host adapter: one audible element clock (confirmed facts) plus the
 * guest's authored status/refusal mirrored back into the lane each present. */
async function openHost({ durMs = 65000, posMs = 0, asset = 1234,
                          releaseId = 0x4b494e55, trackNo = 7,
                          playing = 1, unbound = false } = {}) {
  const core = await createCore();
  assert.equal(core.exports.lk_wasm_screen_req(2), 0, 'PLAYING requested');
  for (let i = 0; i < 31; i++) core.exports.lk_wasm_tick();
  const albatross = unbound
    ? {
      alb_as_media_duration: () => UNBOUND_ALBATROSS.alb_as_media_duration(),
      alb_as_media_position: () => UNBOUND_ALBATROSS.alb_as_media_position(),
      alb_as_toggle: () => UNBOUND_ALBATROSS.alb_as_toggle(),
      alb_as_pingpong_status: () => UNBOUND_ALBATROSS.alb_as_pingpong_status(),
      alb_as_pingpong_start: () => UNBOUND_ALBATROSS.alb_as_pingpong_start(),
      alb_as_pingpong_stop: () => UNBOUND_ALBATROSS.alb_as_pingpong_stop()
    }
    : {
      alb_as_media_duration: () => assert.fail('the ring must not read alb_as_media_duration'),
      alb_as_media_position: () => assert.fail('the ring must not read alb_as_media_position'),
      alb_as_toggle: () => { host.playing = host.playing ? 0 : 1; return host.playing; },
      alb_as_pingpong_status: () => UNBOUND_ALBATROSS.alb_as_pingpong_status(),
      alb_as_pingpong_start: () => UNBOUND_ALBATROSS.alb_as_pingpong_start(),
      alb_as_pingpong_stop: () => UNBOUND_ALBATROSS.alb_as_pingpong_stop()
    };
  const sketch = await instantiateSketch(MODULE, core, undefined, {
    albatross,
    claim: unbound ? [] : ['alb_as_media_duration', 'alb_as_media_position', 'alb_as_toggle']
  }, {
    lk_wasm_seek_set: (real) => (axis) => {
      host.lastSeekAxis = axis;
      return real(axis);
    }
  });
  const host = {
    core, sketch, x: sketch.exports,
    posMs, durMs, asset, releaseId, trackNo, playing,
    lastSeekAxis: -1,
    authored: null,
    /* One present: feed the host load/status answer into TRANSPORT, write
     * confirmed facts + the shell mirror of the last authored publish, then
     * draw and read the new authored publish. */
    present(tick) {
      sketch.exports.hostPlaying(host.playing ? 1 : 0);
      const lane = {
        mediaStatus: host.playing ? 2 : 3,
        mediaReleaseId: host.releaseId,
        mediaTrackNo: host.trackNo,
        mediaPosMs: host.posMs,
        mediaDurMs: host.durMs,
        mediaAudioAsset: host.asset,
        mediaRefusal: host.authored?.media_refusal ?? 0,
        label: 'KIN'
      };
      appendStateHost(core, lane);
      const len = sketch.exports.present(tick);
      assert.ok(len > 0, `present(${tick}) emitted no ops`);
      assert.equal(sketch.exports.overflow(), 0, `present(${tick}) overflowed`);
      const pub = sketch.host.lk_wasm_world_authored.published;
      assert.ok(pub, `present(${tick}) published no authored record`);
      /* The authored record ends with its 4-byte CRC; decode the TLVs only. */
      host.authored = decodeRecord(
        'state_host', pub.bytes.subarray(0, pub.bytes.length - 4)).fields;
      return { bytes: frameBytes(sketch, len), ops: decodeOps(frameBytes(sketch, len)) };
    }
  };
  if (releaseId !== 0 && trackNo !== 0)
    assert.equal(sketch.exports.hostTrackLoad(releaseId, trackNo, durMs), 1,
      'the host installed the canonical pair');
  return host;
}

const authoredField = (host, name) => {
  const b = host.authored[name];
  assert.ok(b && b.length > 0, `authored publish has no ${name}`);
  return b.reduce((v, byte, i) => v | (byte << (8 * i)), 0);
};
const seekCalls = (host) => host.sketch.crossings.byName.lk_wasm_seek_set ?? 0;
const motionCalls = (host) =>
  (host.sketch.crossings.byName.lk_wasm_motion_to ?? 0) +
  (host.sketch.crossings.byName.lk_wasm_motion_cancel ?? 0);
const expectedBam = (posMs, durMs) =>
  Math.floor(((Math.min(359, Math.floor((360 * posMs) / durMs))) * 65536) / 360);
const declared = parsePageRing(
  readFileSync(join(root, 'src', 'pages', 'playing.ts'), 'utf8'),
  join(root, 'src', 'pages', 'playing.ts'));
function tap(host, target, tick) {
  const sector = declared.targets.indexOf(target);
  assert.ok(sector >= 0, `PLAYING has no ${target} sector`);
  const bam = declared.angles[sector];
  host.core.exports.lk_wasm_event(2, bam > 32767 ? bam - 65536 : bam, 130, 0);
  host.core.exports.lk_wasm_tick();
  return host.present(tick);
}

test('FF tap -> one command -> hold 5 ticks -> host convergence -> ring equals element', async () => {
  const host = await openHost({ posMs: 26000, durMs: 65000 });
  assert.equal(HOST_FACT_DEFAULTS.media_pos_ms, 0);
  assert.equal(HOST_FACT_DEFAULTS.media_dur_ms, -1);
  assert.equal(HOST_FACT_DEFAULTS.media_audio_asset, -1);
  const before = host.present(0);
  assert.deepEqual(playArcs(before.bytes), [expectedBam(26000, 65000)],
    'the first ring equals confirmed host 26s/65s');
  assert.equal(authoredField(host, 'media_status'), 2, 'status from host playing answer');
  assert.equal(authoredField(host, 'media_refusal'), 0);

  /* FF tap: ONE seekSet command, ring holds the last confirmed angle. */
  const tapped = tap(host, '@ff', 2);
  assert.equal(seekCalls(host), 1, 'one command crossed the seam');
  assert.deepEqual(playArcs(tapped.bytes), [expectedBam(26000, 65000)],
    'the command frame holds the last confirmed angle');
  assert.equal(textLabels(tapped.bytes).filter((t) => t === 'SEEK_TIMEOUT').length, 0);
  const commandAxis = host.lastSeekAxis;

  /* Host delays convergence for 5 presents: ring holds 144 degrees. */
  for (let i = 0; i < 5; i++) {
    const frame = host.present(4 + 2 * i);
    assert.deepEqual(playArcs(frame.bytes), [expectedBam(26000, 65000)],
      `delayed frame ${i} held the last confirmed angle`);
    assert.equal(authoredField(host, 'media_refusal'), 0,
      'no refusal while the seek is still inside its budget');
  }
  assert.equal(seekCalls(host), 1, 'no duplicate command during the hold');

  /* Element currentTime converges to (commandAxis/255)*duration; hostFacts()
   * publish the new ms and the ring jumps to exactly that fraction. */
  host.posMs = Math.floor((65000 * commandAxis) / 255);
  const converged = host.present(14);
  assert.deepEqual(playArcs(converged.bytes), [expectedBam(host.posMs, 65000)],
    'the ring equals element seconds / duration on convergence');
  assert.equal(authoredField(host, 'media_refusal'), 0);
  assert.equal(motionCalls(host), 0, 'no core motion command from the ring');
  console.log(`OPTION_A_FF axis=${commandAxis} posMs=${host.posMs} ` +
              `bam=${expectedBam(host.posMs, 65000)} hold=5`);
});

test('seek timeout / unknown duration / no track name a refusal on wire and page', async () => {
  /* 1. Detached element / stuck seek: 30 presents without convergence time
   * out with SEEK_TIMEOUT (9), visible on media_refusal and as page text. */
  const host = await openHost({ posMs: 26000, durMs: 65000 });
  host.present(0);
  tap(host, '@ff', 2);
  for (let i = 0; i < 29; i++) {
    const f = host.present(4 + 2 * i);
    assert.equal(authoredField(host, 'media_refusal'), 0, `frame ${i} still inside budget`);
    assert.deepEqual(playArcs(f.bytes), [expectedBam(26000, 65000)]);
  }
  const timedOut = host.present(62);
  assert.equal(authoredField(host, 'media_refusal'), 9, 'SEEK_TIMEOUT on state_host 79');
  assert.ok(textLabels(timedOut.bytes).includes('SEEK_TIMEOUT'),
    'the named refusal is rendered on the playing page');
  assert.equal(seekCalls(host), 1, 'bounded timeout never reissued the command');
  /* Ring never silently freezes: next confirmed host facts move it again. */
  host.posMs = 40000;
  const resumed = host.present(64);
  assert.deepEqual(playArcs(resumed.bytes), [expectedBam(40000, 65000)],
    'the ring resumed following confirmed facts');

  /* 2. Unknown duration: commandSeek refuses UNKNOWN_TIME (2) with NO command. */
  const unknown = await openHost({ posMs: 0, durMs: -1, asset: 1234 });
  unknown.present(0);
  const beforeUnknown = seekCalls(unknown);
  const uFrame = tap(unknown, '@ff', 2);
  assert.equal(seekCalls(unknown), beforeUnknown, 'no seek command without duration');
  assert.equal(authoredField(unknown, 'media_refusal'), 2, 'UNKNOWN_TIME on wire');
  assert.ok(textLabels(uFrame.bytes).includes('UNKNOWN_TIME'));
  assert.deepEqual(playArcs(uFrame.bytes), [], 'no measured ring');

  /* 3. No track (default host-fact sentinels, no canonical pair): NO_AUTHORITY. */
  const empty = await openHost({
    posMs: HOST_FACT_DEFAULTS.media_pos_ms,
    durMs: HOST_FACT_DEFAULTS.media_dur_ms,
    asset: HOST_FACT_DEFAULTS.media_audio_asset,
    releaseId: 0, trackNo: 0, playing: 0
  });
  empty.present(0);
  const beforeEmpty = seekCalls(empty);
  const eFrame = tap(empty, '@ff', 2);
  assert.equal(seekCalls(empty), beforeEmpty, 'no command with no track');
  assert.equal(authoredField(empty, 'media_refusal'), 1, 'NO_AUTHORITY on wire');
  assert.ok(textLabels(eFrame.bytes).includes('NO_AUTHORITY'));
  assert.deepEqual(playArcs(eFrame.bytes), [], 'no ring from absent facts');
  console.log('OPTION_A_REFUSALS timeout=9 unknown_time=2 no_authority=1');
});

test('long playback, rapid double FF, pause/resume/end and saturation stay valid', async () => {
  const host = await openHost({ posMs: 0, durMs: 100000, asset: 1234 });
  const arcs = [];
  let tick = 0;
  /* 20 monotonic timeupdate steps with no core motion cancel. */
  for (let i = 1; i <= 20; i++) {
    host.posMs = i * 4000;
    const before = arcs.at(-1) ?? -1;
    const a = playArcs(host.present(tick += 2).bytes);
    assert.equal(a.length, 1, `playback frame ${i} drew one arc`);
    assert.ok(a[0] >= before, `ring did not advance at timeupdate ${i}`);
    assert.equal(a[0], expectedBam(host.posMs, 100000));
    arcs.push(a[0]);
  }
  assert.equal(new Set(arcs).size, 20, 'every monotonic update moved the ring');
  assert.equal(motionCalls(host), 0);

  /* Rapid double FF: ONE command, last confirmed angle held until ack. */
  const held = expectedBam(host.posMs, 100000);
  host.core.exports.lk_wasm_event(2, declared.angles[declared.targets.indexOf('@ff')],
                                   130, 0);
  host.core.exports.lk_wasm_event(2, declared.angles[declared.targets.indexOf('@ff')],
                                   130, 0);
  host.core.exports.lk_wasm_tick();
  const doubleTap = host.present(tick += 2);
  assert.equal(seekCalls(host), 1, 'rapid double FF issued ONE command');
  assert.deepEqual(playArcs(doubleTap.bytes), [held], 'ring held last confirmed angle');
  host.posMs = Math.floor((100000 * host.lastSeekAxis) / 255);
  assert.deepEqual(playArcs(host.present(tick += 2).bytes), [expectedBam(host.posMs, 100000)],
    'ring updated on convergence');

  /* Pause / resume / end / saturation: status follows host answer + facts. */
  host.playing = 0;
  const paused = host.present(tick += 2);
  assert.equal(authoredField(host, 'media_status'), 3, 'paused status published');
  assert.deepEqual(playArcs(paused.bytes), [expectedBam(host.posMs, 100000)]);
  host.playing = 1;
  host.present(tick += 2);
  assert.equal(authoredField(host, 'media_status'), 2,
    'resumed status published after present');
  host.posMs = 100000;
  const ended = host.present(tick += 2);
  assert.equal(authoredField(host, 'media_status'), 4, 'track end is ENDED');
  assert.deepEqual(playArcs(ended.bytes), [expectedBam(100000, 100000)],
    'saturated ring holds the 359-degree endpoint');
  const atEnd = seekCalls(host);
  tap(host, '@ff', tick += 2);
  assert.equal(seekCalls(host), atEnd + 1, 'saturated FF still emits one command');
  assert.equal(host.lastSeekAxis, 255, 'seek saturates at axis 255');
  assert.equal(textLabels(host.present(tick += 2).bytes).includes('SEEK_TIMEOUT'), false,
    'saturation convergence clears no false refusal');
  assert.equal(motionCalls(host), 0);
  console.log(`OPTION_A_LONG steps=${arcs.length} double_ff=1 status=2/3/4`);
});
