/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN Connect Mirror — transport reassembly, checkpoint/resync and uplink.
 *
 * Port of desktop/kdp_client.c's feed/finish/present/uplink paths. Chunk seq
 * is authoritative for reassembly; there is no FINAL bit (complete when
 * chunk_index + 1 == chunk_count). A CHECKPOINT's FONT_FACE signal op is
 * exempt from the stale-seq gate and renders from a blank canvas.
 */

import {
  BTN_QUEUE, BTN_STATE, CHECKPOINT_DEPTH, DECODE_STATUS, ENCODER_RESOLUTION_DEFAULT,
  FONT_FLAG_CHECKPOINT, FONT_FLAG_SYNC_MASK, HEADER_BYTES, MAX_FRAME_BYTES, OP,
  STALE_RESYNC_THRESHOLD, SYNC_FONT_ID, UPLINK_LEN, UPLINK_OP, canonicalHeader,
  decodeFrame, parseChunkHeader,
  syncFlagsFromPayload,
} from './wire.js';
import { KdpRenderer } from './renderer.js';

export const EVENT = Object.freeze({
  NONE: 'NONE',
  BAD_INPUT: 'BAD_INPUT',
  STALE_DROPPED: 'STALE_DROPPED',
  FRAME_INCOMPLETE: 'FRAME_INCOMPLETE',
  FRAME_CRC_MISMATCH: 'FRAME_CRC_MISMATCH',
  FRAME_TOO_COMPLEX: 'FRAME_TOO_COMPLEX',
  FRAME_DECODE_ERR: 'FRAME_DECODE_ERR',
  PRE_SYNC_DROPPED: 'PRE_SYNC_DROPPED',
  FRAME_RENDERED: 'FRAME_RENDERED',
  CHECKPOINT_RENDERED: 'CHECKPOINT_RENDERED',
});

export class KdpMirrorClient {
  constructor() {
    this.renderer = new KdpRenderer();
    this.reset();
  }

  reset() {
    this.frameBuffer = new Uint8Array(MAX_FRAME_BYTES);
    this.frameLength = 0;
    this.framePending = false;
    this.frameGapped = false;
    this.frameSeq = 0;
    this.nextChunkIndex = 0;
    this.chunkCount = 0;
    this.frameSyncFlags = 0;
    this.lastCompletedSeq = -1;
    this.synced = false;
    this.resyncPending = false;
    this.staleStreak = 0;
    this.frameIndex = 0;
    this.lastDecode = null;
    this.lastEvent = EVENT.NONE;
    this.history = []; /* { seq, flags, payload: Uint8Array } */
    this.stats = {
      chunks_received: 0, bad_inputs: 0, stale_dropped: 0, gaps_detected: 0,
      frames_incomplete: 0, frames_crc_mismatch: 0, frames_too_complex: 0,
      frames_decode_err: 0, frames_presented: 0, checkpoints_rendered: 0,
      pre_sync_dropped: 0, resync_requests: 0, ops_decoded: 0,
      uplink_enc_sent: 0, uplink_btn_sent: 0, uplink_btn_retried: 0,
      uplink_btn_acked: 0,
    };
    /* Uplink / input descriptor state (desktop/kdp_client.c init). */
    this.input_encoders = 1;
    this.input_buttons = 1;
    this.input_flags = 0;
    this.input_resolution = ENCODER_RESOLUTION_DEFAULT;
    this.echo_enc = 0;
    this.echo_position = 0;
    this.echo_pressed = 0;
    this.echo_last_seq = 0;
    this.enc_id = 0;
    this.enc_position = 0;
    this.enc_dirty = false;
    this.btnRing = [];
    this.btnNextSeq = 0;
    this.lastEvent = EVENT.NONE;
  }

  get canvas() {
    return this.renderer.presented;
  }

  historyFrame(index) {
    return index < this.history.length ? this.history[index] : null;
  }

  pollResync() {
    const pending = this.resyncPending;
    this.resyncPending = false;
    if (pending) this.stats.resync_requests++;
    return pending;
  }

  decodedSyncFlags() {
    let flags = 0;
    if (this.lastDecode) {
      for (const cmd of this.lastDecode.commands) {
        if (cmd.opcode === OP.FONT_FACE && cmd.font === SYNC_FONT_ID &&
            (cmd.flags & FONT_FLAG_SYNC_MASK) !== 0) {
          flags |= cmd.flags & FONT_FLAG_SYNC_MASK;
        }
      }
    }
    return flags;
  }

  finishFrame(seq, flags) {
    this.framePending = false;
    const prev = this.lastCompletedSeq;
    this.lastCompletedSeq = seq;
    if (prev >= 0) {
      const delta = (seq - prev) & 0xff;
      if (delta > 1) {
        this.stats.gaps_detected++;
        this.resyncPending = true;
      }
    }
    this.stats.ops_decoded += this.lastDecode ? this.lastDecode.opCount : 0;

    if (this.frameGapped || this.nextChunkIndex !== this.chunkCount) {
      this.stats.frames_incomplete++;
      this.resyncPending = true;
      return EVENT.FRAME_INCOMPLETE;
    }

    const crcOffset = (flags & 1) !== 0 ? HEADER_BYTES : 0;
    const payload = crcOffset === 0
      ? this.frameBuffer.subarray(0, this.frameLength)
      : concatBytes(canonicalHeader(seq, flags), this.frameBuffer.subarray(0, this.frameLength));
    const decoded = decodeFrame(payload, flags, crcOffset);
    this.lastDecode = decoded;
    switch (decoded.status) {
      case DECODE_STATUS.OK:
        break;
      case DECODE_STATUS.CRC_MISMATCH:
        this.stats.frames_crc_mismatch++;
        this.resyncPending = true;
        return EVENT.FRAME_CRC_MISMATCH;
      case DECODE_STATUS.TOO_COMPLEX:
        this.stats.frames_too_complex++;
        return EVENT.FRAME_TOO_COMPLEX;
      case DECODE_STATUS.NO_END_FRAME:
        this.stats.frames_incomplete++;
        this.resyncPending = true;
        return EVENT.FRAME_INCOMPLETE;
      default:
        this.stats.frames_decode_err++;
        this.resyncPending = true;
        return EVENT.FRAME_DECODE_ERR;
    }

    const syncFlags = this.decodedSyncFlags();
    if (this.history.length >= CHECKPOINT_DEPTH) this.history.shift();
    this.history.push({
      seq, flags: syncFlags,
      payload: this.frameBuffer.slice(0, this.frameLength),
    });

    if ((syncFlags & FONT_FLAG_CHECKPOINT) !== 0) {
      this.synced = true;
      this.resyncPending = false;
      this.stats.checkpoints_rendered++;
      this.renderer.present(decoded.commands, true);
      this.frameIndex++;
      return EVENT.CHECKPOINT_RENDERED;
    }
    if (!this.synced) {
      this.stats.pre_sync_dropped++;
      this.resyncPending = true;
      return EVENT.PRE_SYNC_DROPPED;
    }
    this.stats.frames_presented++;
    this.renderer.present(decoded.commands, false);
    this.frameIndex++;
    return EVENT.FRAME_RENDERED;
  }

  feedChunk(chunk) {
    this.lastEvent = EVENT.NONE;
    this.stats.chunks_received++;
    if (!chunk || chunk.length < HEADER_BYTES) {
      this.stats.bad_inputs++;
      this.lastEvent = EVENT.BAD_INPUT;
      return this.lastEvent;
    }
    const h = parseChunkHeader(chunk);
    if (!h) {
      this.stats.bad_inputs++;
      this.lastEvent = EVENT.BAD_INPUT;
      return this.lastEvent;
    }
    const payload = chunk.subarray(HEADER_BYTES);
    const payloadLength = payload.length;
    const payloadSyncFlags = h.chunkIndex === 0 ? syncFlagsFromPayload(payload, payloadLength) : 0;
    let frameSyncFlags = payloadSyncFlags;
    if (this.framePending && h.frameSeq === this.frameSeq) {
      frameSyncFlags |= this.frameSyncFlags;
    }
    const payloadIsCheckpoint = (frameSyncFlags & FONT_FLAG_CHECKPOINT) !== 0;
    if (this.lastCompletedSeq >= 0 && !payloadIsCheckpoint &&
        ((h.frameSeq - this.lastCompletedSeq) & 0xff) > 127) {
      /* Wrap-safe signed stale check: int8_t(seq - last_completed_seq) <= 0. */
      this.stats.stale_dropped++;
      this.lastEvent = EVENT.STALE_DROPPED;
      if (this.staleStreak < 65535) this.staleStreak++;
      if (this.staleStreak === STALE_RESYNC_THRESHOLD) this.resyncPending = true;
      return this.lastEvent;
    }
    this.staleStreak = 0;

    if (!this.framePending || h.frameSeq !== this.frameSeq) {
      if (this.framePending) {
        this.stats.stale_dropped++;
        this.resyncPending = true;
      }
      this.framePending = true;
      this.frameGapped = h.chunkIndex !== 0;
      this.frameSeq = h.frameSeq;
      this.frameLength = 0;
      this.nextChunkIndex = h.chunkIndex;
      this.chunkCount = h.chunkCount;
      this.frameSyncFlags = payloadSyncFlags;
    } else {
      this.frameSyncFlags |= payloadSyncFlags;
    }

    if (h.chunkIndex < this.nextChunkIndex) return this.lastEvent; /* duplicate */
    if (h.chunkIndex > this.nextChunkIndex) {
      this.frameGapped = true;
      return this.lastEvent;
    }
    if (payloadLength > this.frameBuffer.length - this.frameLength) {
      this.framePending = false;
      this.stats.bad_inputs++;
      this.lastEvent = EVENT.BAD_INPUT;
      return this.lastEvent;
    }
    this.frameBuffer.set(payload, this.frameLength);
    this.frameLength += payloadLength;
    this.nextChunkIndex = h.chunkIndex + 1;

    if (h.chunkIndex + 1 === h.chunkCount) {
      this.lastEvent = this.finishFrame(h.frameSeq, h.flags);
    }
    return this.lastEvent;
  }

  feedFrame(payload, seq = this.frameIndex & 0xff, flags = 0) {
    this.lastEvent = EVENT.NONE;
    if (!payload || payload.length === 0 || payload.length > MAX_FRAME_BYTES) {
      this.stats.bad_inputs++;
      this.lastEvent = EVENT.BAD_INPUT;
      return this.lastEvent;
    }
    this.frameBuffer.set(payload);
    this.frameLength = payload.length;
    this.framePending = false;
    this.lastEvent = this.finishFrame(seq & 0xff, flags);
    return this.lastEvent;
  }

  /* ---- Uplink encoding (desktop/kdp_client.c) ---- */

  setEncoder(enc, position) {
    this.enc_id = enc & 0xff;
    this.enc_position = position | 0;
    this.enc_dirty = true;
  }

  encodeEncState() {
    if (!this.enc_dirty) return null;
    const out = new Uint8Array(UPLINK_LEN[UPLINK_OP.ENC_STATE]);
    out[0] = UPLINK_OP.ENC_STATE;
    out[1] = this.enc_id;
    out[2] = this.enc_position & 0xff;
    out[3] = (this.enc_position >> 8) & 0xff;
    this.enc_dirty = false;
    this.stats.uplink_enc_sent++;
    return out;
  }

  pushButton(btn, state) {
    if (this.btnRing.length >= BTN_QUEUE) this.btnRing.shift();
    this.btnRing.push({
      btn: btn & 0xff,
      state: state & 0xff,
      seq: this.btnNextSeq++ & 0xff,
      acked: false,
      retries: 0,
    });
  }

  encodeBtnEvent() {
    while (this.btnRing.length > 0 && this.btnRing[0].acked) this.btnRing.shift();
    if (this.btnRing.length === 0) return null;
    const ev = this.btnRing[0];
    const out = new Uint8Array(UPLINK_LEN[UPLINK_OP.BTN_EVENT]);
    out[0] = UPLINK_OP.BTN_EVENT;
    out[1] = ev.btn;
    out[2] = ev.state;
    out[3] = ev.seq;
    ev.retries++;
    if (ev.retries > 1) this.stats.uplink_btn_retried++;
    this.stats.uplink_btn_sent++;
    return out;
  }

  noteInputEcho(lastBtnSeq) {
    while (this.btnRing.length > 0) {
      const ev = this.btnRing[0];
      const delta = int8(lastBtnSeq - ev.seq);
      if (ev.acked || delta < 0) break;
      ev.acked = true;
      this.stats.uplink_btn_acked++;
      this.btnRing.shift();
    }
  }

  encodeResyncRequest() {
    const out = new Uint8Array(UPLINK_LEN[UPLINK_OP.RESYNC_REQUEST]);
    out[0] = UPLINK_OP.RESYNC_REQUEST;
    return out;
  }
}

function int8(v) {
  const b = v & 0xff;
  return b >= 0x80 ? b - 0x100 : b;
}

function concatBytes(a, b) {
  const out = new Uint8Array(a.length + b.length);
  out.set(a);
  out.set(b, a.length);
  return out;
}
