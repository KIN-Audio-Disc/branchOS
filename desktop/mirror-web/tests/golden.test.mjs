#!/usr/bin/env node
/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN Connect Mirror — Node golden + protocol tests (software only, no board).
 *
 * Proves that committed KDP v8 fixtures decode byte-exact to the committed
 * 240x240 golden PPMs in tests/fixtures/kdp_v4/golden/, that the committed v8
 * conformance vectors pass the op walk + CRC-16, and that uplink writes
 * round-trip with the src/kdp_uplink.h wire semantics.
 */

import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

import {
  BTN_STATE, CANVAS_HEIGHT, CANVAS_PIXELS, CANVAS_WIDTH, crc16, decodeFrame,
  FONT_FLAG_CHECKPOINT, FONT_FLAG_RESYNC, frameToChunks, HEADER_BYTES, OP,
  parseChunkHeader, SYNC_FONT_ID, UPLINK_LEN, UPLINK_OP, VERSION,
} from '../src/wire.js';
import { KdpMirrorClient, EVENT } from '../src/client.js';
import { applyRoundMaskRgb888, canvasToRgb888, insideRoundMask } from '../src/renderer.js';

const here = dirname(fileURLToPath(import.meta.url));
const mirrorDir = resolve(here, '..');
const branchOs = resolve(mirrorDir, '..', '..');
const fixtureDir = join(mirrorDir, 'tests', 'fixtures');
const goldenDir = join(branchOs, 'tests', 'fixtures', 'kdp_v4', 'golden');
const vectorDir = join(branchOs, 'tests', 'vectors');
const PPM_HEADER = 'P6\n240 240\n255\n';
const PPM_BYTES = CANVAS_PIXELS * 3;

function readHex(path) {
  const bytes = [];
  for (const line of readFileSync(path, 'utf8').split('\n')) {
    const text = line.split('#')[0].trim();
    if (!text) continue;
    for (const token of text.split(/\s+/)) {
      if (!/^[0-9a-fA-F]{2}$/.test(token)) throw new Error(`bad hex token ${token} in ${path}`);
      bytes.push(parseInt(token, 16));
    }
  }
  return Uint8Array.from(bytes);
}

function readGolden(name) {
  const data = readFileSync(join(goldenDir, name));
  assert.equal(data.subarray(0, PPM_HEADER.length).toString('ascii'), PPM_HEADER);
  const pixels = data.subarray(PPM_HEADER.length);
  assert.equal(pixels.length, PPM_BYTES);
  return Uint8Array.from(pixels);
}

/* Committed fixture carries the codec's 6-byte header + op stream + END_FRAME. */
function loadFixture(name) {
  const bytes = readHex(join(fixtureDir, name));
  const h = parseChunkHeader(bytes);
  assert.ok(h, `${name}: valid 6-byte header`);
  assert.equal(h.version, VERSION);
  assert.equal(h.chunkIndex, 0);
  assert.equal(h.chunkCount, 1);
  assert.equal(h.flags, 0);
  return { seq: h.frameSeq, payload: bytes.subarray(HEADER_BYTES) };
}

function feedAllChunks(client, payload, seq, mtu) {
  const chunks = frameToChunks(payload, seq, mtu);
  assert.ok(chunks.length > 0);
  let last = EVENT.NONE;
  for (const chunk of chunks) last = client.feedChunk(chunk);
  return { chunks, last };
}

/* Build a CHECKPOINT|RESYNC frame: signal FONT_FACE op first, then the frame's
 * ops without its END_FRAME, then one final END_FRAME covering the whole prefix
 * (src/kdp_stream.c checkpoint_assemble). */
function makeCheckpoint(payload, flags = FONT_FLAG_CHECKPOINT | FONT_FLAG_RESYNC) {
  const signal = Uint8Array.from([
    OP.FONT_FACE, SYNC_FONT_ID, flags, 0, 0, 0xff, 0,
  ]);
  const body = payload.subarray(0, payload.length - 3); /* strip END_FRAME + crc16 */
  const prefix = new Uint8Array(signal.length + body.length);
  prefix.set(signal);
  prefix.set(body, signal.length);
  const crc = crc16(prefix);
  const out = new Uint8Array(prefix.length + 3);
  out.set(prefix);
  out[prefix.length] = OP.END_FRAME;
  out[prefix.length + 1] = crc & 0xff;
  out[prefix.length + 2] = crc >> 8;
  return out;
}

/* kdp_uplink_decode() mirror of src/kdp_uplink.c: exact message length by
 * opcode, decoded into events in order. */
function decodeUplink(bytes) {
  const events = [];
  let at = 0;
  while (at < bytes.length) {
    const op = bytes[at];
    const len = UPLINK_LEN[op];
    if (!len || at + len > bytes.length) break;
    if (op === UPLINK_OP.RESYNC_REQUEST) events.push({ type: 'RESYNC_REQUEST' });
    else if (op === UPLINK_OP.ENC_STATE) {
      let pos = bytes[at + 2] | (bytes[at + 3] << 8);
      if (pos >= 0x8000) pos -= 0x10000;
      events.push({ type: 'ENC_STATE', enc: bytes[at + 1], position: pos });
    } else if (op === UPLINK_OP.BTN_EVENT) {
      events.push({ type: 'BTN_EVENT', btn: bytes[at + 1], state: bytes[at + 2], seq: bytes[at + 3] });
    }
    at += len;
  }
  return events;
}

const GOLDENS = [
  ['frames_state_f0.kdp.txt', 'frames_state_f0.ppm'],
  ['frames_gradient_f1.kdp.txt', 'frames_gradient_f1.ppm'],
  ['frames_triangle_f1.kdp.txt', 'frames_triangle_f1.ppm'],
];

test('CRC-16/CCITT-FALSE check value for "123456789" is 0x29B1', () => {
  assert.equal(crc16(Uint8Array.from([...'123456789'].map((c) => c.charCodeAt(0)))), 0x29b1);
});

for (const [fixture, golden] of GOLDENS) {
  for (const mtu of [23, 65, 247]) {
    test(`${fixture} -> ${golden} byte-exact at MTU ${mtu}`, () => {
      const { seq, payload } = loadFixture(fixture);
      const client = new KdpMirrorClient();
      /* A connect checkpoint is first: client renders from blank once synced. */
      const checkpoint = makeCheckpoint(payload);
      const first = feedAllChunks(client, checkpoint, seq, mtu);
      assert.equal(first.last, EVENT.CHECKPOINT_RENDERED);
      assert.equal(client.synced, true);
      assert.deepEqual(canvasToRgb888(client.canvas), readGolden(golden));

      /* A live frame uses the presented canvas as its base (identical ops here). */
      const second = feedAllChunks(client, payload, seq + 1, mtu);
      assert.equal(second.last, EVENT.FRAME_RENDERED);
      assert.deepEqual(canvasToRgb888(client.canvas), readGolden(golden));
      assert.equal(client.stats.frames_crc_mismatch, 0);
      assert.equal(client.stats.frames_incomplete, 0);
    });
  }

  test(`${fixture} -> round-masked ${golden}`, () => {
    const { seq, payload } = loadFixture(fixture);
    const client = new KdpMirrorClient();
    client.feedFrame(makeCheckpoint(payload), seq);
    const expected = applyRoundMaskRgb888(readGolden(golden));
    assert.deepEqual(applyRoundMaskRgb888(canvasToRgb888(client.canvas)), expected);
  });
}

test('committed KDP v8 conformance vectors walk and CRC-validate', () => {
  for (const name of ['kdp_v8_core.hex', 'kdp_v8_scene.hex']) {
    const bytes = readHex(join(vectorDir, name));
    const h = parseChunkHeader(bytes);
    assert.ok(h, `${name}: header`);
    assert.equal(h.version, 8);
    const payload = bytes.subarray(HEADER_BYTES);
    const decoded = decodeFrame(payload, h.flags & 1, 0);
    assert.equal(decoded.status, 'OK', `${name}: decode status`);
    assert.ok(decoded.opCount > 10);
    assert.equal(decoded.crcWire, decoded.crcComputed);
    /* The op walk must land exactly on END_FRAME at the final 3 bytes. */
    assert.equal(decoded.endFrameOffset + 3, payload.length);
  }
});

test('conformance vector renders into a 240x240 RGB565 canvas', () => {
  const bytes = readHex(join(vectorDir, 'kdp_v8_scene.hex'));
  const client = new KdpMirrorClient();
  const payload = bytes.subarray(HEADER_BYTES);
  const status = client.feedFrame(makeCheckpoint(payload), 7);
  assert.equal(status, EVENT.CHECKPOINT_RENDERED);
  const rgb = canvasToRgb888(client.canvas);
  assert.equal(rgb.length, PPM_BYTES);
  /* The vector scene is not blank: at least one pixel differs from black. */
  assert.ok(rgb.some((b) => b !== 0));
});

test('uplink ENC_STATE round-trips with signed position and dirty tracking', () => {
  const client = new KdpMirrorClient();
  assert.equal(client.encodeEncState(), null);
  client.setEncoder(0, -37);
  const bytes = client.encodeEncState();
  assert.equal(bytes.length, 4);
  assert.deepEqual(decodeUplink(bytes), [{ type: 'ENC_STATE', enc: 0, position: -37 }]);
  assert.equal(client.encodeEncState(), null); /* cleared on send */
  client.setEncoder(1, 300);
  assert.deepEqual(decodeUplink(client.encodeEncState()), [{ type: 'ENC_STATE', enc: 1, position: 300 }]);
  assert.equal(client.stats.uplink_enc_sent, 2);
});

test('uplink BTN_EVENT round-trips with INPUT_STATE echo ACK and seq wrap', () => {
  const client = new KdpMirrorClient();
  for (let i = 0; i < 3; i++) client.pushButton(0, i === 2 ? BTN_STATE.UP : BTN_STATE.CLICK);
  /* Unacked head is retried until the device echoes its seq (INPUT_STATE). */
  const first = client.encodeBtnEvent();
  assert.deepEqual(decodeUplink(first), [
    { type: 'BTN_EVENT', btn: 0, state: BTN_STATE.CLICK, seq: 0 },
  ]);
  assert.equal(client.encodeBtnEvent()[3], 0);
  assert.equal(client.stats.uplink_btn_retried, 1);

  client.noteInputEcho(0);
  assert.deepEqual(decodeUplink(client.encodeBtnEvent()), [
    { type: 'BTN_EVENT', btn: 0, state: BTN_STATE.CLICK, seq: 1 },
  ]);
  client.noteInputEcho(1);
  assert.deepEqual(decodeUplink(client.encodeBtnEvent()), [
    { type: 'BTN_EVENT', btn: 0, state: BTN_STATE.UP, seq: 2 },
  ]);
  assert.equal(client.stats.uplink_btn_acked, 2);
  client.noteInputEcho(2);
  assert.equal(client.stats.uplink_btn_acked, 3);
  assert.equal(client.encodeBtnEvent(), null);
  /* Echo and button seq wrap through 255 -> 0. */
  client.btnNextSeq = 255;
  client.pushButton(0, BTN_STATE.DOWN);
  assert.equal(client.btnRing[0].seq, 255);
  client.noteInputEcho(255);
  assert.equal(client.encodeBtnEvent(), null);
});

test('uplink RESYNC_REQUEST round-trips and uses the 1-byte opcode', () => {
  const client = new KdpMirrorClient();
  const bytes = client.encodeResyncRequest();
  assert.deepEqual(Array.from(bytes), [UPLINK_OP.RESYNC_REQUEST]);
  assert.deepEqual(decodeUplink(bytes), [{ type: 'RESYNC_REQUEST' }]);
});

test('lost chunk requests resync and CRC corruption is rejected without presenting', () => {
  const { seq, payload } = loadFixture('frames_gradient_f1.kdp.txt');
  const client = new KdpMirrorClient();
  feedAllChunks(client, makeCheckpoint(payload), seq, 23);
  const good = canvasToRgb888(client.canvas);

  const chunks = frameToChunks(payload, seq + 1, 23);
  assert.ok(chunks.length >= 3);
  client.feedChunk(chunks[0]);
  /* Drop chunk 1 and deliver the rest: the partial frame becomes gapped. */
  for (let i = 2; i < chunks.length; i++) client.feedChunk(chunks[i]);
  assert.equal(client.frameGapped, true);
  assert.deepEqual(canvasToRgb888(client.canvas), good); /* unchanged */
  /* A new frame supersedes the gapped one and requests a checkpoint. */
  assert.equal(client.feedChunk(frameToChunks(payload, seq + 2, 23)[0]), EVENT.NONE);
  assert.equal(client.pollResync(), true);

  const corrupt = Uint8Array.from(payload);
  corrupt[corrupt.length - 1] ^= 0x01;
  assert.equal(feedAllChunks(client, corrupt, seq + 3, 247).last, EVENT.FRAME_CRC_MISMATCH);
  assert.equal(client.stats.frames_crc_mismatch, 1);
  assert.equal(client.pollResync(), true);
  assert.deepEqual(canvasToRgb888(client.canvas), good);
});

test('checkpoint is exempt from stale-seq gate and re-baselines after wrap', () => {
  const { payload } = loadFixture('frames_triangle_f1.kdp.txt');
  const client = new KdpMirrorClient();
  feedAllChunks(client, makeCheckpoint(payload), 200, 247);
  assert.equal(client.lastCompletedSeq, 200);
  assert.equal(feedAllChunks(client, payload, 199, 247).last, EVENT.STALE_DROPPED);
  /* A checkpoint with seq 0 after 200 is absolute and must recover the link. */
  assert.equal(feedAllChunks(client, makeCheckpoint(payload), 0, 247).last, EVENT.CHECKPOINT_RENDERED);
  assert.equal(client.lastCompletedSeq, 0);
  assert.deepEqual(canvasToRgb888(client.canvas), readGolden('frames_triangle_f1.ppm'));
  /* Wrap-safe live frame 1 now advances normally. */
  assert.equal(feedAllChunks(client, payload, 1, 247).last, EVENT.FRAME_RENDERED);
});

test('gap in frame_seq detects a dropped frame and requests resync', () => {
  const { payload } = loadFixture('frames_gradient_f1.kdp.txt');
  const client = new KdpMirrorClient();
  client.feedFrame(makeCheckpoint(payload), 10);
  assert.equal(client.pollResync(), false);
  client.feedFrame(payload, 12); /* jumped over 11 */
  assert.equal(client.stats.gaps_detected, 1);
  assert.equal(client.pollResync(), true);
});

test('round mask boundary matches tests/test_gyrfalcon_compositor.c', () => {
  assert.equal(insideRoundMask(119, 119), true);
  assert.equal(insideRoundMask(120, 120), true);
  assert.equal(insideRoundMask(0, 120), true);
  assert.equal(insideRoundMask(0, 0), false);
  assert.equal(insideRoundMask(239, 0), false);
  assert.equal(insideRoundMask(239, 119), true);
  assert.equal(insideRoundMask(239, 120), false);
  assert.equal(insideRoundMask(119, 238), true);
  assert.equal(insideRoundMask(0, 119), true);
});
