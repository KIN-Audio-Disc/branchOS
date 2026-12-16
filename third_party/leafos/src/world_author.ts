/* world_author.ts — the typed AS-AUTHORED World fact store (Stage A, no ABI change).
 *
 * THIS FILE OWNS the typed store and its wire codec only. It knows no C lane,
 * no generated reader and no host byte buffer: the removable bridge lives in
 * core_lane_adapter.ts. No guest-authored World door is published here.
 *
 * The public fields mirror the pinned state_core TLV record in its generated
 * order (camelCase here, snake_case in the table). Field ids come ONLY from
 * src/generated/state.generated.ts and each field's width comes from its AS type via
 * sizeof<T>() — no number is typed for an id or a width.
 *
 * `encode` writes (id u8, width u8, little-endian value) triples into a
 * caller-owned buffer, then a reflected CRC-32 over those record bytes (poly
 * 0xEDB88320, init and final 0xFFFFFFFF, as in leafos_wire.h). The CRC proves
 * an authored field changed without moving any other field's bytes; it is NOT
 * sent on the old state channel in this slice.
 *
 * One store and one scratch buffer are built at module init. No method
 * allocates: the buffer is reused, and no draw grows memory.
 */
import * as st from "./generated/state.generated";

/* The DOCUMENTED DEFAULTS. One home for every non-zero default: field
 * initialisers, reset() and the temporary C-lane adapter all read these, so a
 * default cannot drift between the store and the bridge that fills it. Every
 * other field takes zero, which is its natural default. */
export const AUTHORED_DEFAULT_FG: u32 = 0xffffffff;
export const AUTHORED_DEFAULT_BG: u32 = 0xff000000;
export const AUTHORED_DEFAULT_ACCENT: u32 = 0xffffffff;
export const AUTHORED_DEFAULT_LAYERS: u32 = 0x01010101;
export const AUTHORED_DEFAULT_MEDIA_DUR: i32 = -1;
export const AUTHORED_DEFAULT_LABEL_AT: i32 = -1;

/* Field counts are from the pinned record: 13 u8, 2 i16, 6 u16, 1 u32,
 * 1 i32, plus the four CRC bytes. Widths are type-derived via sizeof<T>(),
 * never typed here. tests/leafos-as-world-author.test.mjs re-derives this
 * number from the generated RECORDS table, so a pin width change cannot
 * silently shrink the scratch. */
export const AUTHORED_RECORD_SCRATCH_BYTES: i32 =
  (2 + sizeof<u8>()) * 13 + (2 + sizeof<i16>()) * 2 +
  (2 + sizeof<u16>()) * 6 + (2 + sizeof<u32>()) +
  (2 + sizeof<i32>()) + sizeof<u32>();

/** One fully typed authored world. ONLY these fields are the store: the
 * scalar exports below are host probes, not a second model. */
export class AuthoredWorld {
  present: bool = false;

  screen: u8 = 0;
  playing: u8 = 0;
  selection: i16 = 0;
  mediaPos: u32 = 0;
  mediaDur: i32 = AUTHORED_DEFAULT_MEDIA_DUR;
  seek: u8 = 0;
  scrub: u8 = 0;
  volume: u8 = 0;
  queueIndex: i16 = 0;
  queueCount: u16 = 0;
  repeat: u8 = 0;
  packStatus: u8 = 0;
  packCount: u16 = 0;
  coverId: u16 = 0;
  reason: u8 = 0;
  navScreen: u8 = 0;
  navZone: u8 = 0;
  navAngleBam16: u16 = 0;
  navSeq: u16 = 0;
  navRadius: u16 = 0;
  navHitSector: u8 = 0;
  navHitTarget: u8 = 0;
  navHitAction: u8 = 0;

  /* state_host: the shell's facts. Same store, same defaults, same typed
   * names — a page cannot tell which lane a fact arrived on. */
  hostFg: u32 = AUTHORED_DEFAULT_FG;
  hostBg: u32 = AUTHORED_DEFAULT_BG;
  hostAccent: u32 = AUTHORED_DEFAULT_ACCENT;
  hostLayers: u32 = AUTHORED_DEFAULT_LAYERS;
  hostLabelAt: i32 = AUTHORED_DEFAULT_LABEL_AT;
  hostLabelLen: i32 = 0;
  hostCover: i32 = 0;

  /** Restore every field to its documented default. This is the ONE reset
   * point: a lane that is absent calls this instead of naming fields, so no
   * last tick's fact can survive into a draw and no default has two homes. */
  reset(): void {
    this.present = false;
    this.screen = 0;
    this.playing = 0;
    this.selection = 0;
    this.mediaPos = 0;
    this.mediaDur = AUTHORED_DEFAULT_MEDIA_DUR;
    this.seek = 0;
    this.scrub = 0;
    this.volume = 0;
    this.queueIndex = 0;
    this.queueCount = 0;
    this.repeat = 0;
    this.packStatus = 0;
    this.packCount = 0;
    this.coverId = 0;
    this.reason = 0;
    this.navScreen = 0;
    this.navZone = 0;
    this.navAngleBam16 = 0;
    this.navSeq = 0;
    this.navRadius = 0;
    this.navHitSector = 0;
    this.navHitTarget = 0;
    this.navHitAction = 0;
    this.hostFg = AUTHORED_DEFAULT_FG;
    this.hostBg = AUTHORED_DEFAULT_BG;
    this.hostAccent = AUTHORED_DEFAULT_ACCENT;
    this.hostLayers = AUTHORED_DEFAULT_LAYERS;
    this.hostLabelAt = AUTHORED_DEFAULT_LABEL_AT;
    this.hostLabelLen = 0;
    this.hostCover = 0;
  }

  /* A field header is (id, width); a refusal leaves the target untouched
   * beyond the bytes already written, so callers check the negative return. */
  private static head(t: Uint8Array, at: i32, id: i32, width: i32): i32 {
    if (at + 2 + width > t.length) return -1;
    t[at] = <u8>id;
    t[at + 1] = <u8>width;
    return at + 2;
  }

  private static putU8(t: Uint8Array, at: i32, id: i32, value: u8): i32 {
    const v: i32 = AuthoredWorld.head(t, at, id, sizeof<u8>());
    if (v < 0) return -1;
    t[v] = value;
    return v + sizeof<u8>();
  }

  private static putI16(t: Uint8Array, at: i32, id: i32, value: i16): i32 {
    const v: i32 = AuthoredWorld.head(t, at, id, sizeof<i16>());
    if (v < 0) return -1;
    t[v] = <u8>(value & 0xff);
    t[v + 1] = <u8>((value >> 8) & 0xff);
    return v + sizeof<i16>();
  }

  private static putU16(t: Uint8Array, at: i32, id: i32, value: u16): i32 {
    const v: i32 = AuthoredWorld.head(t, at, id, sizeof<u16>());
    if (v < 0) return -1;
    t[v] = <u8>(value & 0xff);
    t[v + 1] = <u8>((value >> 8) & 0xff);
    return v + sizeof<u16>();
  }

  private static putU32(t: Uint8Array, at: i32, id: i32, value: u32): i32 {
    const v: i32 = AuthoredWorld.head(t, at, id, sizeof<u32>());
    if (v < 0) return -1;
    for (let i: i32 = 0; i < sizeof<u32>(); i++) t[v + i] = <u8>(value >> (i * 8));
    return v + sizeof<u32>();
  }

  private static putI32(t: Uint8Array, at: i32, id: i32, value: i32): i32 {
    const v: i32 = AuthoredWorld.head(t, at, id, sizeof<i32>());
    if (v < 0) return -1;
    for (let i: i32 = 0; i < sizeof<i32>(); i++) t[v + i] = <u8>(value >> (i * 8));
    return v + sizeof<i32>();
  }

  /* Reflected CRC-32 over the record bytes only; the appended CRC is not
   * part of its own input. The polynomial is the one leafos_wire.h names. */
  private static crc(t: Uint8Array, len: i32): u32 {
    let sum: u32 = 0xffffffff;
    for (let i: i32 = 0; i < len; i++) {
      sum ^= <u32>t[i];
      for (let bit: i32 = 0; bit < 8; bit++) {
        const mask: u32 = (sum & 1) != 0 ? 0xffffffff : 0;
        sum = (sum >> 1) ^ (0xedb88320 & mask);
      }
    }
    return ~sum;
  }

  private static putCrc(t: Uint8Array, at: i32): i32 {
    if (at + sizeof<u32>() > t.length) return -1;
    const sum: u32 = AuthoredWorld.crc(t, at);
    for (let i: i32 = 0; i < sizeof<u32>(); i++) t[at + i] = <u8>(sum >> (i * 8));
    return at + sizeof<u32>();
  }

  /** Write every authored field in the pinned record order and return the
   * byte count (record + CRC), or -1 if the caller's buffer is too short. */
  encode(target: Uint8Array): i32 {
    let at: i32 = 0;
    at = AuthoredWorld.putU8(target, at, st.STATE_CORE_ID_SCREEN, this.screen);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_CORE_ID_PLAYING, this.playing);
    if (at < 0) return -1;
    at = AuthoredWorld.putI16(target, at, st.STATE_CORE_ID_SELECTION, this.selection);
    if (at < 0) return -1;
    at = AuthoredWorld.putU32(target, at, st.STATE_CORE_ID_MEDIA_POS, this.mediaPos);
    if (at < 0) return -1;
    at = AuthoredWorld.putI32(target, at, st.STATE_CORE_ID_MEDIA_DUR, this.mediaDur);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_CORE_ID_SEEK, this.seek);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_CORE_ID_SCRUB, this.scrub);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_CORE_ID_VOLUME, this.volume);
    if (at < 0) return -1;
    at = AuthoredWorld.putI16(target, at, st.STATE_CORE_ID_QUEUE_INDEX, this.queueIndex);
    if (at < 0) return -1;
    at = AuthoredWorld.putU16(target, at, st.STATE_CORE_ID_QUEUE_COUNT, this.queueCount);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_CORE_ID_REPEAT, this.repeat);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_CORE_ID_PACK_STATUS, this.packStatus);
    if (at < 0) return -1;
    at = AuthoredWorld.putU16(target, at, st.STATE_CORE_ID_PACK_COUNT, this.packCount);
    if (at < 0) return -1;
    at = AuthoredWorld.putU16(target, at, st.STATE_CORE_ID_COVER_ID, this.coverId);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_CORE_ID_REASON, this.reason);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_CORE_ID_NAV_SCREEN, this.navScreen);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_CORE_ID_NAV_ZONE, this.navZone);
    if (at < 0) return -1;
    at = AuthoredWorld.putU16(target, at, st.STATE_CORE_ID_NAV_ANGLE_BAM16, this.navAngleBam16);
    if (at < 0) return -1;
    at = AuthoredWorld.putU16(target, at, st.STATE_CORE_ID_NAV_SEQ, this.navSeq);
    if (at < 0) return -1;
    at = AuthoredWorld.putU16(target, at, st.STATE_CORE_ID_NAV_RADIUS, this.navRadius);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_CORE_ID_NAV_HIT_SECTOR, this.navHitSector);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_CORE_ID_NAV_HIT_TARGET, this.navHitTarget);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_CORE_ID_NAV_HIT_ACTION, this.navHitAction);
    if (at < 0) return -1;
    return AuthoredWorld.putCrc(target, at);
  }
}

/* ONE store and ONE caller-owned wire buffer, built at module init. The C-lane
 * scratch and its probes live in core_lane_adapter.ts, the removable boundary. */
const AUTHORED: AuthoredWorld = new AuthoredWorld();
const WIRE_SCRATCH: Uint8Array = new Uint8Array(AUTHORED_RECORD_SCRATCH_BYTES);

/** The single typed authored store. Pages reach it through World getters. */
export function authoredWorld(): AuthoredWorld { return AUTHORED; }

/* Scalar wire probes. Hosts and the byte-proof test reach these through the
 * authored_probes.ts façade; they are NOT a second model. */
export function authoredWirePtr(): i32 { return <i32>WIRE_SCRATCH.dataStart; }
export function authoredEncode(): i32 { return AUTHORED.encode(WIRE_SCRATCH); }

/** Set one authored field, named by its PINNED id, to a scalar value. */
export function authoredSet(id: i32, value: i32): void {
  switch (id) {
    case st.STATE_CORE_ID_SCREEN: AUTHORED.screen = <u8>value; return;
    case st.STATE_CORE_ID_PLAYING: AUTHORED.playing = <u8>value; return;
    case st.STATE_CORE_ID_SELECTION: AUTHORED.selection = <i16>value; return;
    case st.STATE_CORE_ID_MEDIA_POS: AUTHORED.mediaPos = <u32>value; return;
    case st.STATE_CORE_ID_MEDIA_DUR: AUTHORED.mediaDur = value; return;
    case st.STATE_CORE_ID_SEEK: AUTHORED.seek = <u8>value; return;
    case st.STATE_CORE_ID_SCRUB: AUTHORED.scrub = <u8>value; return;
    case st.STATE_CORE_ID_VOLUME: AUTHORED.volume = <u8>value; return;
    case st.STATE_CORE_ID_QUEUE_INDEX: AUTHORED.queueIndex = <i16>value; return;
    case st.STATE_CORE_ID_QUEUE_COUNT: AUTHORED.queueCount = <u16>value; return;
    case st.STATE_CORE_ID_REPEAT: AUTHORED.repeat = <u8>value; return;
    case st.STATE_CORE_ID_PACK_STATUS: AUTHORED.packStatus = <u8>value; return;
    case st.STATE_CORE_ID_PACK_COUNT: AUTHORED.packCount = <u16>value; return;
    case st.STATE_CORE_ID_COVER_ID: AUTHORED.coverId = <u16>value; return;
    case st.STATE_CORE_ID_REASON: AUTHORED.reason = <u8>value; return;
    case st.STATE_CORE_ID_NAV_SCREEN: AUTHORED.navScreen = <u8>value; return;
    case st.STATE_CORE_ID_NAV_ZONE: AUTHORED.navZone = <u8>value; return;
    case st.STATE_CORE_ID_NAV_ANGLE_BAM16: AUTHORED.navAngleBam16 = <u16>value; return;
    case st.STATE_CORE_ID_NAV_SEQ: AUTHORED.navSeq = <u16>value; return;
    case st.STATE_CORE_ID_NAV_RADIUS: AUTHORED.navRadius = <u16>value; return;
    case st.STATE_CORE_ID_NAV_HIT_SECTOR: AUTHORED.navHitSector = <u8>value; return;
    case st.STATE_CORE_ID_NAV_HIT_TARGET: AUTHORED.navHitTarget = <u8>value; return;
    case st.STATE_CORE_ID_NAV_HIT_ACTION: AUTHORED.navHitAction = <u8>value; return;
  }
}

/** Read one authored field, named by its PINNED id, as a scalar. */
export function authoredGet(id: i32): i32 {
  switch (id) {
    case st.STATE_CORE_ID_SCREEN: return <i32>AUTHORED.screen;
    case st.STATE_CORE_ID_PLAYING: return <i32>AUTHORED.playing;
    case st.STATE_CORE_ID_SELECTION: return <i32>AUTHORED.selection;
    case st.STATE_CORE_ID_MEDIA_POS: return <i32>AUTHORED.mediaPos;
    case st.STATE_CORE_ID_MEDIA_DUR: return AUTHORED.mediaDur;
    case st.STATE_CORE_ID_SEEK: return <i32>AUTHORED.seek;
    case st.STATE_CORE_ID_SCRUB: return <i32>AUTHORED.scrub;
    case st.STATE_CORE_ID_VOLUME: return <i32>AUTHORED.volume;
    case st.STATE_CORE_ID_QUEUE_INDEX: return <i32>AUTHORED.queueIndex;
    case st.STATE_CORE_ID_QUEUE_COUNT: return <i32>AUTHORED.queueCount;
    case st.STATE_CORE_ID_REPEAT: return <i32>AUTHORED.repeat;
    case st.STATE_CORE_ID_PACK_STATUS: return <i32>AUTHORED.packStatus;
    case st.STATE_CORE_ID_PACK_COUNT: return <i32>AUTHORED.packCount;
    case st.STATE_CORE_ID_COVER_ID: return <i32>AUTHORED.coverId;
    case st.STATE_CORE_ID_REASON: return <i32>AUTHORED.reason;
    case st.STATE_CORE_ID_NAV_SCREEN: return <i32>AUTHORED.navScreen;
    case st.STATE_CORE_ID_NAV_ZONE: return <i32>AUTHORED.navZone;
    case st.STATE_CORE_ID_NAV_ANGLE_BAM16: return <i32>AUTHORED.navAngleBam16;
    case st.STATE_CORE_ID_NAV_SEQ: return <i32>AUTHORED.navSeq;
    case st.STATE_CORE_ID_NAV_RADIUS: return <i32>AUTHORED.navRadius;
    case st.STATE_CORE_ID_NAV_HIT_SECTOR: return <i32>AUTHORED.navHitSector;
    case st.STATE_CORE_ID_NAV_HIT_TARGET: return <i32>AUTHORED.navHitTarget;
    case st.STATE_CORE_ID_NAV_HIT_ACTION: return <i32>AUTHORED.navHitAction;
  }
  return st.STATE_ABSENT;
}
