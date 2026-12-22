/* world_author.ts — the typed AS-AUTHORED World fact store and its ONE fill point.
 *
 * THIS FILE OWNS the typed store, its wire codec and adoptLanes: the only
 * method that reads the generated lanes and writes a fact. Pages read the same
 * fields through getters, and the host reads the encoded bytes through the
 * worldAuthored door. There is no second store, no second fill point and no
 * second home for a default; resource bytes stay host-side behind doors.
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
import { STATE_LANE_BYTES, LABEL_BYTE_CAP } from "./state_lane_io";
import { TRANSPORT, REFUSAL_NONE } from "./sound/transport";
import { QUEUE } from "./sound/queue";

/* An ABSENT field takes a documented default, never a sentinel a page would
 * draw. `present` is the named answer, separate from any field value. */
function absentOr(v: i32, fallback: i32): i32 {
  return v == st.STATE_ABSENT ? fallback : v;
}

/* The DOCUMENTED DEFAULTS. One home for every non-zero default: field
 * initialisers, reset() and the one adoptLanes fill method all read these,
 * so a default cannot drift between the store and the code that fills it.
 * Every other field takes zero, which is its natural default. */
export const AUTHORED_DEFAULT_FG: u32 = 0xffffffff;
export const AUTHORED_DEFAULT_BG: u32 = 0xff000000;
export const AUTHORED_DEFAULT_ACCENT: u32 = 0xffffffff;
export const AUTHORED_DEFAULT_LAYERS: u32 = 0x01010101;
export const AUTHORED_DEFAULT_MEDIA_DUR: i32 = -1;
export const AUTHORED_DEFAULT_LABEL_AT: i32 = -1;
/* The leafOS-authored state_host fields (ids 70,71,72,75,76,77,78,79). One
 * home for their non-zero default: queue_index has no cursor (0xFFFF). */
export const AUTHORED_DEFAULT_MEDIA_STATUS: u8 = 0;
export const AUTHORED_DEFAULT_MEDIA_RELEASE_ID: u32 = 0;
export const AUTHORED_DEFAULT_MEDIA_TRACK_NO: u16 = 0;
export const AUTHORED_DEFAULT_QUEUE_INDEX: u16 = 0xffff;
export const AUTHORED_DEFAULT_QUEUE_COUNT: u16 = 0;
export const AUTHORED_DEFAULT_QUEUE_REPEAT: u8 = 0;
export const AUTHORED_DEFAULT_QUEUE_CONTEXT: u8 = 0;
export const AUTHORED_DEFAULT_MEDIA_REFUSAL: u8 = 0;

/* Field counts are from the pinned one-store record: 13 u8, 2 i16, 6 u16,
 * 1 u32, 1 i32 from state_core plus the leafOS-authored state_host fields
 * (4 u8, 1 u32, 3 u16), plus the four CRC bytes. Widths are type-derived via
 * sizeof<T>(), never typed here. tests/leafos-as-world-author.test.mjs
 * re-derives this number from the generated RECORDS table, so a pin width
 * change cannot silently shrink the scratch. */
export const AUTHORED_RECORD_SCRATCH_BYTES: i32 =
  (2 + sizeof<u8>()) * 17 + (2 + sizeof<i16>()) * 2 +
  (2 + sizeof<u16>()) * 9 + (2 + sizeof<u32>()) * 2 +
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

  /* AS-ONLY facts. The pinned ops.json table does not declare ids for a gift
   * tap or an IMU reading, and this change does NOT move the pin or the wire:
   * these five fields therefore have NO TLV triple and NO id. `worldAuthored`
   * publishes the pinned record only; these are facts the AS pages author and
   * read, never a second wire mirror. `imu*` is a typed projection of the
   * core's ALREADY-WIRED generated nav/motion fields (world.ts), NOT a sensor
   * and NOT a new state field. `giftAction` is the generated nav action id and
   * `giftTap` the generated sector index of the tap.
   */
  giftSeq: u16 = 0;
  giftAction: u8 = 0;
  giftTap: u8 = 0;
  imuAzimuthBam16: u16 = 0;
  imuRadiusQ16: i32 = 0;

  /* state_host: the shell's facts. Same store, same defaults, same typed
   * names — a page cannot tell which lane a fact arrived on. */
  hostFg: u32 = AUTHORED_DEFAULT_FG;
  hostBg: u32 = AUTHORED_DEFAULT_BG;
  hostAccent: u32 = AUTHORED_DEFAULT_ACCENT;
  hostLayers: u32 = AUTHORED_DEFAULT_LAYERS;
  hostLabelAt: i32 = AUTHORED_DEFAULT_LABEL_AT;
  hostLabelLen: i32 = 0;
  hostCover: i32 = 0;

  /* state_host media/queue fields owned by leafOS (ids 70..72, 75..79).
   * They are computed by the sound machines and published here; the shell
   * mirrors them verbatim into the lane and never decides them. The host-fact
   * fields (73,74,80..84) are READ-ONLY in leafOS and are not encoded. */
  hostMediaStatus: u8 = AUTHORED_DEFAULT_MEDIA_STATUS;
  hostMediaReleaseId: u32 = AUTHORED_DEFAULT_MEDIA_RELEASE_ID;
  hostMediaTrackNo: u16 = AUTHORED_DEFAULT_MEDIA_TRACK_NO;
  hostQueueIndex: u16 = AUTHORED_DEFAULT_QUEUE_INDEX;
  hostQueueCount: u16 = AUTHORED_DEFAULT_QUEUE_COUNT;
  hostQueueRepeat: u8 = AUTHORED_DEFAULT_QUEUE_REPEAT;
  hostQueueContext: u8 = AUTHORED_DEFAULT_QUEUE_CONTEXT;
  hostMediaRefusal: u8 = AUTHORED_DEFAULT_MEDIA_REFUSAL;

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
    /* An absent lane resets the AS-only facts too: no last tick's gift or
     * projection may survive into the next presentation. */
    this.giftSeq = 0;
    this.giftAction = 0;
    this.giftTap = 0;
    this.imuAzimuthBam16 = 0;
    this.imuRadiusQ16 = 0;
    this.hostFg = AUTHORED_DEFAULT_FG;
    this.hostBg = AUTHORED_DEFAULT_BG;
    this.hostAccent = AUTHORED_DEFAULT_ACCENT;
    this.hostLayers = AUTHORED_DEFAULT_LAYERS;
    this.hostLabelAt = AUTHORED_DEFAULT_LABEL_AT;
    this.hostLabelLen = 0;
    this.hostCover = 0;
    this.hostMediaStatus = AUTHORED_DEFAULT_MEDIA_STATUS;
    this.hostMediaReleaseId = AUTHORED_DEFAULT_MEDIA_RELEASE_ID;
    this.hostMediaTrackNo = AUTHORED_DEFAULT_MEDIA_TRACK_NO;
    this.hostQueueIndex = AUTHORED_DEFAULT_QUEUE_INDEX;
    this.hostQueueCount = AUTHORED_DEFAULT_QUEUE_COUNT;
    this.hostQueueRepeat = AUTHORED_DEFAULT_QUEUE_REPEAT;
    this.hostQueueContext = AUTHORED_DEFAULT_QUEUE_CONTEXT;
    this.hostMediaRefusal = AUTHORED_DEFAULT_MEDIA_REFUSAL;
  }

  /** THE ONE FILL POINT. Adopt the generated core|host lane at offset 0 and
   * the motion lane appended after `stateLen` into THIS store. A missing core
   * lane is a named absence: reset every field to its documented default so
   * no last tick's fact can reach a draw. `motionLen` is 0 until the router's
   * screen request has copied the motion read behind core|host; absent motion
   * names 0, never a stale projection. Returns the named `present` answer. */
  adoptLanes(core: Uint8Array, stateLen: i32, motionLen: i32): bool {
    this.present = st.statePresent(core, stateLen);
    if (!this.present) {
      this.reset();
      return false;
    }
    this.screen = <u8>absentOr(st.stateCoreScreen(core, stateLen), 0);
    this.playing = <u8>(absentOr(st.stateCorePlaying(core, stateLen), 0) != 0 ? 1 : 0);
    this.selection = <i16>(absentOr(st.stateCoreSelection(core, stateLen), 0) & 0xffff);
    this.mediaPos = <u32>absentOr(st.stateCoreMediaPos(core, stateLen), 0);
    this.mediaDur = absentOr(st.stateCoreMediaDur(core, stateLen), AUTHORED_DEFAULT_MEDIA_DUR);
    this.seek = <u8>absentOr(st.stateCoreSeek(core, stateLen), 0);
    this.scrub = <u8>absentOr(st.stateCoreScrub(core, stateLen), 0);
    this.volume = <u8>absentOr(st.stateCoreVolume(core, stateLen), 0);
    this.queueIndex = <i16>(absentOr(st.stateCoreQueueIndex(core, stateLen), 0) & 0xffff);
    this.queueCount = <u16>absentOr(st.stateCoreQueueCount(core, stateLen), 0);
    this.repeat = <u8>absentOr(st.stateCoreRepeat(core, stateLen), 0);
    this.packStatus = <u8>absentOr(st.stateCorePackStatus(core, stateLen), 0);
    this.packCount = <u16>absentOr(st.stateCorePackCount(core, stateLen), 0);
    this.coverId = <u16>absentOr(st.stateCoreCoverId(core, stateLen), 0);
    this.reason = <u8>absentOr(st.stateCoreReason(core, stateLen), 0);
    this.navScreen = <u8>absentOr(st.stateCoreNavScreen(core, stateLen), 0);
    this.navZone = <u8>absentOr(st.stateCoreNavZone(core, stateLen), 0);
    this.navAngleBam16 = <u16>absentOr(st.stateCoreNavAngleBam16(core, stateLen), 0);
    this.navSeq = <u16>absentOr(st.stateCoreNavSeq(core, stateLen), 0);
    this.navRadius = <u16>absentOr(st.stateCoreNavRadius(core, stateLen), 0);
    this.navHitSector = <u8>absentOr(st.stateCoreNavHitSector(core, stateLen), 0);
    this.navHitTarget = <u8>absentOr(st.stateCoreNavHitTarget(core, stateLen), 0);
    this.navHitAction = <u8>absentOr(st.stateCoreNavHitAction(core, stateLen), 0);

    /* state_host lives in the SAME store. An out-of-range label offset is a
     * refusal, not a pointer a page may read past its bounded extent. */
    this.hostFg = <u32>absentOr(st.stateHostFg(core, stateLen), <i32>AUTHORED_DEFAULT_FG);
    this.hostBg = <u32>absentOr(st.stateHostBg(core, stateLen), <i32>AUTHORED_DEFAULT_BG);
    this.hostAccent = <u32>absentOr(st.stateHostAccent(core, stateLen), <i32>AUTHORED_DEFAULT_ACCENT);
    this.hostLayers = <u32>absentOr(st.stateHostLayers(core, stateLen), <i32>AUTHORED_DEFAULT_LAYERS);
    const labelAt: i32 = st.stateHostLabelAt(core, stateLen);
    const labelLen: i32 = st.stateHostLabelLen(core, stateLen);
    this.hostLabelAt = labelAt > 0 && labelLen >= 0 && labelLen <= LABEL_BYTE_CAP
      ? labelAt : AUTHORED_DEFAULT_LABEL_AT;
    this.hostLabelLen = this.hostLabelAt > 0 ? labelLen : 0;
    this.hostCover = absentOr(st.stateHostCover(core, stateLen), 0);
    /* The leafOS-authored state_host fields are adopted from the lane so a
     * page reads one mirrored answer; absent names the documented default. */
    this.hostMediaStatus = <u8>absentOr(
      st.stateHostMediaStatus(core, stateLen), <i32>AUTHORED_DEFAULT_MEDIA_STATUS);
    this.hostMediaReleaseId = <u32>absentOr(
      st.stateHostMediaReleaseId(core, stateLen), <i32>AUTHORED_DEFAULT_MEDIA_RELEASE_ID);
    this.hostMediaTrackNo = <u16>absentOr(
      st.stateHostMediaTrackNo(core, stateLen), <i32>AUTHORED_DEFAULT_MEDIA_TRACK_NO);
    this.hostQueueIndex = <u16>absentOr(
      st.stateHostQueueIndex(core, stateLen), <i32>AUTHORED_DEFAULT_QUEUE_INDEX);
    this.hostQueueCount = <u16>absentOr(
      st.stateHostQueueCount(core, stateLen), <i32>AUTHORED_DEFAULT_QUEUE_COUNT);
    this.hostQueueRepeat = <u8>absentOr(
      st.stateHostQueueRepeat(core, stateLen), <i32>AUTHORED_DEFAULT_QUEUE_REPEAT);
    this.hostQueueContext = <u8>absentOr(
      st.stateHostQueueContext(core, stateLen), <i32>AUTHORED_DEFAULT_QUEUE_CONTEXT);
    this.hostMediaRefusal = <u8>absentOr(
      st.stateHostMediaRefusal(core, stateLen), <i32>AUTHORED_DEFAULT_MEDIA_REFUSAL);

    /* AS-ONLY IMU projection. Both sources are generated fields the core
     * ALREADY wires: nav_angle_bam16 (BAM16) in the core lane and
     * motion_value_q16 (Q16) in the motion lane appended behind core|host.
     * These are re-labellings, not sensors, wire fields or new ids. */
    this.imuAzimuthBam16 = <u16>absentOr(st.stateCoreNavAngleBam16(core, stateLen), 0);
    this.imuRadiusQ16 = absentOr(
      st.motionStateMotionValueQ16(core, stateLen + motionLen), 0);
    return true;
  }

  /** Record one page-owned gift tap in the ONE store. The sequence is
   * monotonic and SATURATES at 0xffff: wrapping would make it go backwards.
   * No generated id, no C producer and no publish door are involved. */
  recordGift(action: u8, sector: u8): void {
    this.giftSeq = this.giftSeq < 0xffff ? this.giftSeq + 1 : <u16>0xffff;
    this.giftAction = action;
    this.giftTap = sector;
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
    /* The leafOS-authored state_host fields travel in the SAME TLV+CRC record,
     * in id order. Host-fact ids (73,74,80..84) are read-only and never
     * encoded here. */
    at = AuthoredWorld.putU8(target, at, st.STATE_HOST_ID_MEDIA_STATUS, this.hostMediaStatus);
    if (at < 0) return -1;
    at = AuthoredWorld.putU32(target, at, st.STATE_HOST_ID_MEDIA_RELEASE_ID, this.hostMediaReleaseId);
    if (at < 0) return -1;
    at = AuthoredWorld.putU16(target, at, st.STATE_HOST_ID_MEDIA_TRACK_NO, this.hostMediaTrackNo);
    if (at < 0) return -1;
    at = AuthoredWorld.putU16(target, at, st.STATE_HOST_ID_QUEUE_INDEX, this.hostQueueIndex);
    if (at < 0) return -1;
    at = AuthoredWorld.putU16(target, at, st.STATE_HOST_ID_QUEUE_COUNT, this.hostQueueCount);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_HOST_ID_QUEUE_REPEAT, this.hostQueueRepeat);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_HOST_ID_QUEUE_CONTEXT, this.hostQueueContext);
    if (at < 0) return -1;
    at = AuthoredWorld.putU8(target, at, st.STATE_HOST_ID_MEDIA_REFUSAL, this.hostMediaRefusal);
    if (at < 0) return -1;
    return AuthoredWorld.putCrc(target, at);
  }
}

/* ONE store and TWO caller-owned buffers, built at module init: the wire
 * scratch for the encoded record and the lane scratch behind a host door.
 * Neither is a model or a fill point — only adoptLanes writes facts. */
const AUTHORED: AuthoredWorld = new AuthoredWorld();
const WIRE_SCRATCH: Uint8Array = new Uint8Array(AUTHORED_RECORD_SCRATCH_BYTES);
const LANE_SCRATCH: Uint8Array = new Uint8Array(STATE_LANE_BYTES);

/** The single typed authored store. Pages reach it through World getters. */
export function authoredWorld(): AuthoredWorld { return AUTHORED; }

/* Host-written lane bytes behind a door, reused between presents. The
 * byte-proof test fills exactly this buffer and calls the ONE fill method;
 * no accessor or default is named outside the store. */
export function authoredLanePtr(): i32 { return <i32>LANE_SCRATCH.dataStart; }
export function authoredLaneCap(): i32 { return LANE_SCRATCH.length; }
export function authoredAdoptLanes(stateLen: i32, motionLen: i32): bool {
  return AUTHORED.adoptLanes(LANE_SCRATCH, stateLen, motionLen);
}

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
    case st.STATE_HOST_ID_MEDIA_STATUS: AUTHORED.hostMediaStatus = <u8>value; return;
    case st.STATE_HOST_ID_MEDIA_RELEASE_ID: AUTHORED.hostMediaReleaseId = <u32>value; return;
    case st.STATE_HOST_ID_MEDIA_TRACK_NO: AUTHORED.hostMediaTrackNo = <u16>value; return;
    case st.STATE_HOST_ID_QUEUE_INDEX: AUTHORED.hostQueueIndex = <u16>value; return;
    case st.STATE_HOST_ID_QUEUE_COUNT: AUTHORED.hostQueueCount = <u16>value; return;
    case st.STATE_HOST_ID_QUEUE_REPEAT: AUTHORED.hostQueueRepeat = <u8>value; return;
    case st.STATE_HOST_ID_QUEUE_CONTEXT: AUTHORED.hostQueueContext = <u8>value; return;
    case st.STATE_HOST_ID_MEDIA_REFUSAL: AUTHORED.hostMediaRefusal = <u8>value; return;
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
    case st.STATE_HOST_ID_MEDIA_STATUS: return <i32>AUTHORED.hostMediaStatus;
    case st.STATE_HOST_ID_MEDIA_RELEASE_ID: return <i32>AUTHORED.hostMediaReleaseId;
    case st.STATE_HOST_ID_MEDIA_TRACK_NO: return <i32>AUTHORED.hostMediaTrackNo;
    case st.STATE_HOST_ID_QUEUE_INDEX: return <i32>AUTHORED.hostQueueIndex;
    case st.STATE_HOST_ID_QUEUE_COUNT: return <i32>AUTHORED.hostQueueCount;
    case st.STATE_HOST_ID_QUEUE_REPEAT: return <i32>AUTHORED.hostQueueRepeat;
    case st.STATE_HOST_ID_QUEUE_CONTEXT: return <i32>AUTHORED.hostQueueContext;
    case st.STATE_HOST_ID_MEDIA_REFUSAL: return <i32>AUTHORED.hostMediaRefusal;
  }
  return st.STATE_ABSENT;
}

/** Copy the leafOS sound machines' authored facts into the ONE store through
 * the declared authoredSet fill point. Called before the authored record is
 * encoded so the published bytes carry the current transport/queue state.
 * Host-fact fields (73,74,80..84) are READ-ONLY in leafOS and never written
 * here. */
export function syncSoundFacts(): void {
  const hasQueue: bool = QUEUE.hasCursor();
  const releaseId: u32 = hasQueue ? QUEUE.currentRelease() : TRANSPORT.releaseId;
  const trackNo: u16 = hasQueue ? QUEUE.currentTrack() : TRANSPORT.trackNo;
  const refusal: u8 = TRANSPORT.refusal != REFUSAL_NONE
    ? TRANSPORT.refusal : QUEUE.refusal;
  authoredSet(st.STATE_HOST_ID_MEDIA_STATUS, <i32>TRANSPORT.status);
  authoredSet(st.STATE_HOST_ID_MEDIA_RELEASE_ID, <i32>releaseId);
  authoredSet(st.STATE_HOST_ID_MEDIA_TRACK_NO, <i32>trackNo);
  authoredSet(st.STATE_HOST_ID_QUEUE_INDEX, <i32>QUEUE.wireIndex());
  authoredSet(st.STATE_HOST_ID_QUEUE_COUNT, QUEUE.count);
  authoredSet(st.STATE_HOST_ID_QUEUE_REPEAT, <i32>QUEUE.repeatMode);
  authoredSet(st.STATE_HOST_ID_QUEUE_CONTEXT, <i32>QUEUE.context);
  authoredSet(st.STATE_HOST_ID_MEDIA_REFUSAL, <i32>refusal);
}
