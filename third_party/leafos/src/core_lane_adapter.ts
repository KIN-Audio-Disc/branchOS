/* core_lane_adapter.ts — the TEMPORARY C-lane -> AS-store bridge.
 *
 * This is the ONLY file that knows a C state lane exists. The typed store and
 * its wire codec in world_author.ts know nothing about state_core readers or
 * the host's byte buffer; the World view in world.ts calls adoptCoreLanes and
 * adoptHostLanes and never reads a generated lane accessor itself.
 *
 * REMOVE THIS FILE WHOLE at the ABI bump that publishes guest-authored World
 * doors: the host will then read the authored store directly and this adapter
 * stops being a source of facts. Nothing else needs editing for that removal.
 */
import * as st from "./generated/state.generated";
import {
  authoredWorld, AUTHORED_DEFAULT_FG, AUTHORED_DEFAULT_BG,
  AUTHORED_DEFAULT_ACCENT, AUTHORED_DEFAULT_LAYERS
} from "./world_author";
import { STATE_LANE_BYTES, LABEL_BYTE_CAP } from "./state_lane_io";

/* The scratch the host fills through authoredLanePtr before calling
 * authoredFromCore. Reused between presents; nothing allocates per draw. */
const LANE_SCRATCH: Uint8Array = new Uint8Array(STATE_LANE_BYTES);

/* An ABSENT field takes a documented default, never a sentinel a page would
 * draw. `present` is the named answer, separate from any field value. */
function absentOr(v: i32, fallback: i32): i32 {
  return v == st.STATE_ABSENT ? fallback : v;
}

/** Adopt the C-produced core lane into the one typed authored store.
 * Returns the named `present` answer; absent lanes leave defaults, never
 * last tick's facts. */
export function adoptCoreLanes(b: Uint8Array, len: i32): bool {
  const world = authoredWorld();
  world.present = st.statePresent(b, len);
  if (!world.present) {
    /* The store owns its defaults; this bridge only says WHEN to restore
     * them. Naming the fields here would put a second copy of every default
     * in the file that is deleted at the ABI bump. */
    world.reset();
    return false;
  }
  world.screen = <u8>absentOr(st.stateCoreScreen(b, len), 0);
  world.playing = <u8>(absentOr(st.stateCorePlaying(b, len), 0) != 0 ? 1 : 0);
  world.selection = <i16>(absentOr(st.stateCoreSelection(b, len), 0) & 0xffff);
  world.mediaPos = <u32>absentOr(st.stateCoreMediaPos(b, len), 0);
  world.mediaDur = absentOr(st.stateCoreMediaDur(b, len), -1);
  world.seek = <u8>absentOr(st.stateCoreSeek(b, len), 0);
  world.scrub = <u8>absentOr(st.stateCoreScrub(b, len), 0);
  world.volume = <u8>absentOr(st.stateCoreVolume(b, len), 0);
  world.queueIndex = <i16>(absentOr(st.stateCoreQueueIndex(b, len), 0) & 0xffff);
  world.queueCount = <u16>absentOr(st.stateCoreQueueCount(b, len), 0);
  world.repeat = <u8>absentOr(st.stateCoreRepeat(b, len), 0);
  world.packStatus = <u8>absentOr(st.stateCorePackStatus(b, len), 0);
  world.packCount = <u16>absentOr(st.stateCorePackCount(b, len), 0);
  world.coverId = <u16>absentOr(st.stateCoreCoverId(b, len), 0);
  world.reason = <u8>absentOr(st.stateCoreReason(b, len), 0);
  world.navScreen = <u8>absentOr(st.stateCoreNavScreen(b, len), 0);
  world.navZone = <u8>absentOr(st.stateCoreNavZone(b, len), 0);
  world.navAngleBam16 = <u16>absentOr(st.stateCoreNavAngleBam16(b, len), 0);
  world.navSeq = <u16>absentOr(st.stateCoreNavSeq(b, len), 0);
  world.navRadius = <u16>absentOr(st.stateCoreNavRadius(b, len), 0);
  world.navHitSector = <u8>absentOr(st.stateCoreNavHitSector(b, len), 0);
  world.navHitTarget = <u8>absentOr(st.stateCoreNavHitTarget(b, len), 0);
  world.navHitAction = <u8>absentOr(st.stateCoreNavHitAction(b, len), 0);
  return true;
}

/** Adopt the C-produced host lane into the same typed store. Absent fields
 * take the documented defaults; an out-of-range label offset takes -1. */
export function adoptHostLanes(b: Uint8Array, len: i32): bool {
  const world = authoredWorld();
  const fg: i32 = st.stateHostFg(b, len);
  world.hostFg = <u32>absentOr(fg, <i32>AUTHORED_DEFAULT_FG);
  const bg: i32 = st.stateHostBg(b, len);
  world.hostBg = <u32>absentOr(bg, <i32>AUTHORED_DEFAULT_BG);
  const accent: i32 = st.stateHostAccent(b, len);
  world.hostAccent = <u32>absentOr(accent, <i32>AUTHORED_DEFAULT_ACCENT);
  const layers: i32 = st.stateHostLayers(b, len);
  world.hostLayers = <u32>absentOr(layers, <i32>AUTHORED_DEFAULT_LAYERS);
  const labelAt: i32 = st.stateHostLabelAt(b, len);
  const labelLen: i32 = st.stateHostLabelLen(b, len);
  world.hostLabelAt =
    labelAt > 0 && labelLen >= 0 && labelLen <= LABEL_BYTE_CAP ? labelAt : -1;
  world.hostLabelLen = world.hostLabelAt > 0 ? labelLen : 0;
  world.hostCover = absentOr(st.stateHostCover(b, len), 0);
  return st.stateHostAt(b, len) >= 0;
}

export function lanePtr(): i32 { return <i32>LANE_SCRATCH.dataStart; }
export function laneCap(): i32 { return LANE_SCRATCH.length; }
export function adoptScratch(len: i32): bool { return adoptCoreLanes(LANE_SCRATCH, len); }
export function adoptHostScratch(len: i32): bool { return adoptHostLanes(LANE_SCRATCH, len); }
