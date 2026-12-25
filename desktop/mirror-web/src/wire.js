/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN Connect Mirror — KDP v8 wire definitions, CRC and op decoder.
 *
 * Transliterated from:
 *   src/ble_ids.h                  (advertised name + GATT UUIDs)
 *   src/kdp_protocol_table.inc     (GENERATED pin table: opcodes, lengths, offsets)
 *   src/kdp_protocol.h             (version, sync flags, crc16, colour helpers)
 *   src/kdp_uplink.h               (uplink opcodes / lengths / button states)
 *   desktop/kdp_decoder.c / .h     (frame walk + command decode)
 *
 * No second opinion about any wire fact: numbers below are the pin's own
 * numbers, named after the C macros that generate them.
 */

export const DEVICE_NAME = 'KIN Media';
export const KDP_SERVICE_UUID = '19b10000-0000-537e-4f6c-d104768a1214';
export const STATUS_UUID = '19b10000-1001-537e-4f6c-d104768a1214';
export const COMMAND_UUID = '19b10000-1002-537e-4f6c-d104768a1214';
export const KDP_CHUNK_UUID = '19b10000-1003-537e-4f6c-d104768a1214';
export const UPLINK_UUID = '19b10000-1004-537e-4f6c-d104768a1214';

export const VERSION = 8;
export const HEADER_BYTES = 6;
export const ATT_NOTIFY_OVERHEAD = 3;
export const ATT_MTU_MINIMUM = 23;
export const CANVAS_WIDTH = 240;
export const CANVAS_HEIGHT = 240;
export const CANVAS_PIXELS = CANVAS_WIDTH * CANVAS_HEIGHT;
export const MAX_FRAME_OPS = 256;
export const MAX_STOPS = 64;
export const CHECKPOINT_DEPTH = 8;
export const CHECKPOINT_INTERVAL = 90;
export const STALE_RESYNC_THRESHOLD = 128;
export const ENCODER_RESOLUTION_DEFAULT = 16;
export const MAX_FRAME_BYTES = 128 * 1024;

export const FLAG_EXTENSIONS = 0x01;
export const OP_EXTENSION_FIRST = 0xc0;
export const STYLE_FILL_ON = 0x01;
export const STYLE_STROKE_ON = 0x02;
export const STYLE_TEXT_STROKE_ON = 0x04;
export const BLEND_SRC = 0;
export const BLEND_SRC_OVER = 1;
export const BLEND_SRC_IN = 2;
export const TEXT_EM_Q8_MIN = 256;
export const FONT_FLAG_CHECKPOINT = 0x08;
export const FONT_FLAG_RESYNC = 0x10;
export const FONT_FLAG_SYNC_MASK = FONT_FLAG_CHECKPOINT | FONT_FLAG_RESYNC;
export const SYNC_FONT_ID = 0xff;
export const FONT_FALLBACK_SYSTEM = 0xff;
export const RES_KIND_IMAGE = 1;
export const RES_FMT_RGB565 = 1;
export const RES_FMT_RGB565A = 2;

export const OP = Object.freeze({
  END_FRAME: 0x00,
  CLEAR: 0x01,
  STYLE: 0x0c,
  RECT: 0x13,
  LINE: 0x10,
  TRIANGLE: 0x11,
  GRADIENT_LINEAR: 0x09,
  GRADIENT_RADIAL: 0x0a,
  CD_DISC: 0x12,
  CLIP: 0x40,
  CLIP_RESET: 0x41,
  TRANSFORM: 0x43,
  TRANSFORM_RESET: 0x44,
  PUSH: 0x45,
  POP: 0x46,
  RING: 0x4b,
  ARC: 0x4c,
  ELLIPSE: 0x4d,
  POLYGON: 0x4e,
  CURVE: 0x4f,
  RES_DECLARE: 0x80,
  RES_CHUNK: 0x81,
  RES_COMMIT: 0x82,
  RES_EVICT: 0x83,
  FONT_FACE: 0x84,
  INPUT_DESC: 0xc0,
  INPUT_STATE: 0xc1,
  STATE_HOST: 0xcb,
  STATE_CORE: 0xcd,
  MOTION_STATE: 0xcf,
  TEXT: 0xd0,
  POINT: 0xd2,
  COVERAGE_BLIT: 0xd3,
  IMAGE: 0xd4,
  TEXT_SHADOW: 0xd5,
});

export const UPLINK_OP = Object.freeze({
  RESYNC_REQUEST: 0x00,
  ENC_STATE: 0x01,
  BTN_EVENT: 0x02,
});
export const UPLINK_LEN = Object.freeze({ 0x00: 1, 0x01: 4, 0x02: 4 });
export const BTN_STATE = Object.freeze({ DOWN: 0, UP: 1, CLICK: 2 });
export const BTN_QUEUE = 8;

export const DECODE_STATUS = Object.freeze({
  OK: 'OK',
  NO_END_FRAME: 'NO_END_FRAME',
  TRAILING_BYTES: 'TRAILING_BYTES',
  UNKNOWN_OP: 'UNKNOWN_OP',
  TRUNCATED_OP: 'TRUNCATED_OP',
  TOO_COMPLEX: 'TOO_COMPLEX',
  CRC_MISMATCH: 'CRC_MISMATCH',
});

/* Little-endian readers (unaligned-safe, matching desktop/kdp_decoder.c). */
export function u16(p, off) {
  return p[off] | (p[off + 1] << 8);
}
export function i16(p, off) {
  const v = u16(p, off);
  return v >= 0x8000 ? v - 0x10000 : v;
}
export function u32(p, off) {
  return (u16(p, off) | (u16(p, off + 2) << 16)) >>> 0;
}
export function i32(p, off) {
  return u32(p, off) | 0;
}

/* CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection, no final xor.
 * Check value for "123456789" is 0x29B1. */
export function crc16(data, start = 0, end = data.length) {
  let crc = 0xffff;
  for (let i = start; i < end; i++) {
    crc ^= data[i] << 8;
    for (let bit = 0; bit < 8; bit++) {
      crc = crc & 0x8000 ? ((crc << 1) ^ 0x1021) & 0xffff : (crc << 1) & 0xffff;
    }
  }
  return crc;
}

/* IEEE CRC32 (poly 0xEDB88320) used by RES_COMMIT verification. */
export function crc32(data) {
  let crc = 0xffffffff;
  for (let i = 0; i < data.length; i++) {
    crc ^= data[i];
    for (let bit = 0; bit < 8; bit++) {
      crc = (crc >>> 1) ^ (0xedb88320 & (0 - (crc & 1)));
    }
  }
  return (crc ^ 0xffffffff) >>> 0;
}

export function rgb565(r, g, b) {
  return ((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3);
}

export function expandRgb565(c) {
  const r5 = (c >> 11) & 0x1f;
  const g6 = (c >> 5) & 0x3f;
  const b5 = c & 0x1f;
  return [(r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2)];
}

export function styleFromRgb565(c, mask = STYLE_FILL_ON, blend = BLEND_SRC) {
  const [r, g, b] = expandRgb565(c);
  return {
    mask,
    fill_r: r, fill_g: g, fill_b: b, fill_a: 255,
    stroke_r: r, stroke_g: g, stroke_b: b, stroke_a: 255,
    text_r: r, text_g: g, text_b: b, text_a: 255,
    stroke_weight: 1, text_stroke_weight: 0, cap: 0, join: 0, blend,
  };
}

/* Parse the 6-byte transport chunk header (src/kdp_transport.c). */
export function parseChunkHeader(chunk) {
  if (!chunk || chunk.length < HEADER_BYTES) return null;
  const h = {
    version: chunk[0],
    frameSeq: chunk[1],
    chunkIndex: chunk[2],
    chunkCount: chunk[3],
    flags: chunk[4],
    reserved: chunk[5],
  };
  if (h.version !== VERSION || h.chunkCount === 0 || h.chunkIndex >= h.chunkCount) return null;
  return h;
}

/* Payload length of a CORE op in either dialect (kdp_op_payload_length_core). */
function corePayloadLength(opcode, payload, available) {
  switch (opcode) {
    case OP.CLIP_RESET:
    case OP.TRANSFORM_RESET:
    case OP.PUSH:
    case OP.POP:
      return 0;
    case OP.END_FRAME:
    case OP.CLEAR:
    case OP.RES_EVICT:
      return 2;
    case OP.RING:
    case OP.RES_COMMIT:
      return 6;
    case OP.LINE:
    case OP.CLIP:
    case OP.ELLIPSE:
      return 8;
    case OP.RECT:
      return 9;
    case OP.ARC:
      return 10;
    case OP.TRIANGLE:
      return 12;
    case OP.CD_DISC:
    case OP.RES_DECLARE:
      return 13;
    case OP.STYLE:
      return 18;
    case OP.TRANSFORM:
      return 36;
    case OP.GRADIENT_LINEAR:
      if (available < 9) return null;
      return 10 + 3 * payload[8];
    case OP.GRADIENT_RADIAL:
      if (available < 7) return null;
      return 8 + 3 * payload[6];
    case OP.POLYGON:
      if (available < 1) return null;
      return 1 + 4 * payload[0];
    case OP.CURVE:
      if (available < 4) return null;
      return 4 + 4 * payload[3];
    case OP.RES_CHUNK:
      if (available < 8) return null;
      return 8 + u16(payload, 6);
    case OP.FONT_FACE:
      if (available < 6) return null;
      return 6 + payload[5];
    default:
      return null;
  }
}

/* Table payload bytes for a known extension in the flag-clear dialect
 * (kdp_extension_table_length). */
function extensionTableLength(opcode, payload, available) {
  switch (opcode) {
    case OP.INPUT_DESC:
    case OP.INPUT_STATE:
      return 5;
    case OP.TEXT:
      return available < 11 ? null : 16 + payload[10];
    case OP.TEXT_SHADOW:
      return 12;
    case OP.POINT:
      return 4;
    case OP.COVERAGE_BLIT:
      return available < 12 ? null : 13 + u16(payload, 10);
    case OP.IMAGE:
      return 15;
    /* TLV records have no length inside their payload; CLOSED refuses them. */
    case OP.STATE_CORE:
    case OP.STATE_HOST:
    case OP.MOTION_STATE:
    default:
      return null;
  }
}

/* kdp_op_payload_length_dialect(): core fixed, extension closed when flag 0,
 * generated u8 length when flag 1. */
export function payloadLength(opcode, payload, available, flags = 0) {
  if (opcode < OP_EXTENSION_FIRST) return corePayloadLength(opcode, payload, available);
  if ((flags & FLAG_EXTENSIONS) === 0) return extensionTableLength(opcode, payload, available);
  if (available < 1) return null;
  return 1 + payload[0];
}

/* Read one op into a command object using the generated field offsets
 * (desktop/kdp_decoder.c decode_op). */
function decodeOp(frame, off, flags) {
  const opcode = frame[off];
  const p = frame;
  const o = off + 1;
  const cmd = { opcode, data: null, data_len: 0 };
  switch (opcode) {
    case OP.END_FRAME:
      cmd.crc16 = u16(p, o + 0);
      break;
    case OP.CLEAR:
      cmd.colour = u16(p, o + 0);
      break;
    case OP.STYLE:
      cmd.style = {
        mask: p[o + 0],
        fill_r: p[o + 1], fill_g: p[o + 2], fill_b: p[o + 3], fill_a: p[o + 4],
        stroke_r: p[o + 5], stroke_g: p[o + 6], stroke_b: p[o + 7], stroke_a: p[o + 8],
        text_r: p[o + 9], text_g: p[o + 10], text_b: p[o + 11], text_a: p[o + 12],
        stroke_weight: p[o + 13], text_stroke_weight: p[o + 14],
        cap: p[o + 15], join: p[o + 16], blend: p[o + 17],
      };
      break;
    case OP.RECT:
      cmd.x0 = i16(p, o + 0); cmd.y0 = i16(p, o + 2);
      cmd.w = u16(p, o + 4); cmd.h = u16(p, o + 6); cmd.radius = p[o + 8];
      break;
    case OP.ELLIPSE:
      cmd.cx = i16(p, o + 0); cmd.cy = i16(p, o + 2);
      cmd.rx = u16(p, o + 4); cmd.ry = u16(p, o + 6);
      break;
    case OP.LINE:
      cmd.x0 = i16(p, o + 0); cmd.y0 = i16(p, o + 2);
      cmd.x1 = i16(p, o + 4); cmd.y1 = i16(p, o + 6);
      break;
    case OP.TEXT:
      cmd.x0 = i16(p, o + 0); cmd.y0 = i16(p, o + 2);
      cmd.text_angle_bam16 = u16(p, o + 4);
      cmd.em_q8 = u16(p, o + 6);
      cmd.font = p[o + 8]; cmd.align = p[o + 9];
      cmd.data_len = p[o + 10];
      cmd.tracking_q8 = i16(p, o + 11);
      cmd.word_q8 = i16(p, o + 13);
      cmd.text_flags = p[o + 15];
      cmd.data = cmd.data_len > 0 ? p.subarray(o + 16, o + 16 + cmd.data_len) : null;
      break;
    case OP.TEXT_SHADOW:
      cmd.shadow = {
        enable: p[o + 0], colour: p[o + 1], opacity: p[o + 2], reserved: p[o + 3],
        angle_bam16: u16(p, o + 4), distance_q8: i16(p, o + 6),
        blur_q8: u16(p, o + 8), grow_q8: i16(p, o + 10),
      };
      break;
    case OP.IMAGE:
      cmd.res = u16(p, o + 0);
      cmd.x0 = i16(p, o + 2); cmd.y0 = i16(p, o + 4);
      cmd.w = u16(p, o + 6); cmd.h = u16(p, o + 8);
      cmd.img_angle_bam16 = u16(p, o + 10);
      cmd.img_flags = p[o + 12]; cmd.dither = p[o + 13]; cmd.alpha = p[o + 14];
      break;
    case OP.TRIANGLE:
      cmd.x0 = i16(p, o + 0); cmd.y0 = i16(p, o + 2);
      cmd.x1 = i16(p, o + 4); cmd.y1 = i16(p, o + 6);
      cmd.x2 = i16(p, o + 8); cmd.y2 = i16(p, o + 10);
      break;
    case OP.GRADIENT_LINEAR:
      cmd.x0 = i16(p, o + 0); cmd.y0 = i16(p, o + 2);
      cmd.x1 = i16(p, o + 4); cmd.y1 = i16(p, o + 6);
      cmd.data_len = p[o + 8];
      decodeStops(cmd, p, o + 10, cmd.data_len);
      break;
    case OP.GRADIENT_RADIAL:
      cmd.cx = i16(p, o + 0); cmd.cy = i16(p, o + 2);
      cmd.r = u16(p, o + 4); cmd.data_len = p[o + 6];
      decodeStops(cmd, p, o + 8, cmd.data_len);
      break;
    case OP.CLIP:
      cmd.x0 = i16(p, o + 0); cmd.y0 = i16(p, o + 2);
      cmd.w = u16(p, o + 4); cmd.h = u16(p, o + 6);
      break;
    case OP.TRANSFORM: {
      cmd.matrix = new Array(9);
      for (let i = 0; i < 9; i++) cmd.matrix[i] = i32(p, o + i * 4);
      break;
    }
    case OP.RES_DECLARE:
      cmd.res = u16(p, o + 0); cmd.kind = p[o + 2]; cmd.lod = p[o + 3];
      cmd.w = u16(p, o + 4); cmd.h = u16(p, o + 6); cmd.fmt = p[o + 8];
      cmd.byte_length = u32(p, o + 9);
      break;
    case OP.RES_CHUNK:
      cmd.res = u16(p, o + 0); cmd.offset = u32(p, o + 2);
      cmd.data_len = u16(p, o + 6);
      cmd.data = cmd.data_len > 0 ? p.subarray(o + 8, o + 8 + cmd.data_len) : null;
      break;
    case OP.RES_COMMIT:
      cmd.res = u16(p, o + 0); cmd.crc32 = u32(p, o + 2);
      break;
    case OP.RES_EVICT:
      cmd.res = u16(p, o + 0);
      break;
    case OP.FONT_FACE:
      cmd.font = p[o + 0]; cmd.flags = p[o + 1];
      cmd.weight = u16(p, o + 2); cmd.fallback = p[o + 4];
      cmd.data_len = p[o + 5];
      cmd.data = cmd.data_len > 0 ? p.subarray(o + 6, o + 6 + cmd.data_len) : null;
      break;
    case OP.INPUT_DESC: {
      const base = flags & FLAG_EXTENSIONS ? o + 1 : o;
      cmd.data = p.subarray(base, base + 5);
      cmd.data_len = 5;
      cmd.input_encoders = p[base + 0]; cmd.input_buttons = p[base + 1];
      cmd.input_flags = p[base + 2]; cmd.input_resolution = u16(p, base + 3);
      break;
    }
    case OP.INPUT_STATE: {
      const base = flags & FLAG_EXTENSIONS ? o + 1 : o;
      cmd.data = p.subarray(base, base + 5);
      cmd.data_len = 5;
      cmd.input_encoders = p[base + 0];
      cmd.input_position = i16(p, base + 1);
      cmd.input_pressed = p[base + 3]; cmd.input_last_seq = p[base + 4];
      break;
    }
    default: {
      const base = flags & FLAG_EXTENSIONS ? o + 1 : o;
      cmd.data_len = p[base] > 0 ? p[base] : 0;
      cmd.data = cmd.data_len > 0 ? p.subarray(base + 1, base + 1 + cmd.data_len) : null;
      break;
    }
  }
  return cmd;
}

function decodeStops(cmd, p, off, count) {
  const n = Math.min(count, MAX_STOPS);
  cmd.stops = [];
  for (let i = 0; i < n; i++) {
    cmd.stops.push({ pos: p[off + i * 3], colour: u16(p, off + i * 3 + 1) });
  }
  cmd.stop_count = n;
}

/*
 * Walk a complete reassembled frame payload, validate its final END_FRAME
 * CRC-16 and return decoded commands. `crcOffset` is 0 for the flag-clear
 * dialect (CRC over the payload prefix) and 6 for the flagged dialect (CRC
 * over the canonical 6-byte header + ops, KDP_CRC_OFFSET(flags)).
 */
export function decodeFrame(frame, flags = 0, crcOffset = 0) {
  const result = {
    status: DECODE_STATUS.NO_END_FRAME,
    opCount: 0,
    commands: [],
    crcWire: 0,
    crcComputed: 0,
    endFrameOffset: frame.length,
    syncFlags: 0,
  };
  if (!frame || frame.length === 0) return result;

  let off = crcOffset;
  let endFrameOffset = frame.length;
  let ended = false;
  while (off < frame.length) {
    const opcode = frame[off];
    if (result.opCount >= MAX_FRAME_OPS) {
      result.status = DECODE_STATUS.TOO_COMPLEX;
      return result;
    }
    const available = frame.length - off - 1;
    const payloadView = frame.subarray(off + 1, off + 1 + available);
    const payloadBytes = payloadLength(opcode, payloadView, available, flags);
    if (payloadBytes === null || payloadBytes > available) {
      result.status = payloadBytes === null ? DECODE_STATUS.UNKNOWN_OP : DECODE_STATUS.TRUNCATED_OP;
      return result;
    }
    result.commands.push(decodeOp(frame, off, flags));
    result.opCount++;
    if (opcode === OP.END_FRAME) {
      endFrameOffset = off;
      ended = true;
    }
    off += 1 + payloadBytes;
  }

  const endBytes = 1 + 2; /* END_FRAME opcode + u16 crc16 */
  if (!ended || endFrameOffset + endBytes !== frame.length) {
    result.status = endFrameOffset + endBytes === frame.length
      ? DECODE_STATUS.NO_END_FRAME
      : DECODE_STATUS.TRAILING_BYTES;
    return result;
  }
  result.endFrameOffset = endFrameOffset;
  result.crcWire = u16(frame, endFrameOffset + 1);
  result.crcComputed = crc16(frame, crcOffset, endFrameOffset);
  if (result.crcWire !== result.crcComputed) {
    result.status = DECODE_STATUS.CRC_MISMATCH;
    return result;
  }
  for (const cmd of result.commands) {
    if (cmd.opcode === OP.FONT_FACE && cmd.font === SYNC_FONT_ID) {
      result.syncFlags |= cmd.flags & FONT_FLAG_SYNC_MASK;
    }
  }
  result.status = DECODE_STATUS.OK;
  return result;
}

/* The first chunk of a checkpoint carries the FONT_FACE signal op at byte 0
 * of its payload (src/kdp_stream.c checkpoint_assemble). */
export function syncFlagsFromPayload(payload, length) {
  if (length < 1 + 6 || payload[0] !== OP.FONT_FACE) return 0;
  if (payload[1] !== SYNC_FONT_ID) return 0;
  return payload[2] & FONT_FLAG_SYNC_MASK;
}

/* Slice a complete frame into transport chunks at a given ATT MTU
 * (src/kdp_transport.c): 6-byte header + (MTU - 3 - 6) payload bytes. */
export function frameToChunks(payload, frameSeq, mtu, flags = 0) {
  const capacity = Math.max(1, Math.max(mtu, ATT_MTU_MINIMUM) - ATT_NOTIFY_OVERHEAD - HEADER_BYTES);
  const chunks = Math.ceil(payload.length / capacity);
  if (chunks > 255) return [];
  const out = [];
  for (let index = 0; index < chunks; index++) {
    const slice = payload.subarray(index * capacity, (index + 1) * capacity);
    const chunk = new Uint8Array(HEADER_BYTES + slice.length);
    chunk[0] = VERSION;
    chunk[1] = frameSeq & 0xff;
    chunk[2] = index;
    chunk[3] = chunks;
    chunk[4] = flags & FLAG_EXTENSIONS;
    chunk[5] = 0;
    chunk.set(slice, HEADER_BYTES);
    out.push(chunk);
  }
  return out;
}

/* Canonical header used for the flagged dialect CRC (KDP.md §3.3). */
export function canonicalHeader(frameSeq, flags) {
  return Uint8Array.of(VERSION, frameSeq & 0xff, 0, 1, flags & FLAG_EXTENSIONS, 0);
}
