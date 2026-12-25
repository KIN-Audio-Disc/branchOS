/* entry.ts — the hosted module's export surface, now an IMPORTING guest.
 *
 * asc with --runtime stub and the generated sketch bindings produces a module
 * whose only host calls are the scalar sketch imports in src/generated/sketch.generated.ts
 * plus the copy doors: the frame (sk.streamCopy, the WHOLE frame — see
 * closeFrame), the CORE'S STATE (sk.stateReadLane) and the ONE guest→host fact
 * door (sk.worldAuthored). A tick of the core emits its own state records; the
 * host copies core|host ONCE here, the router asks for MOTION alone after a
 * screen request, and the pages read both through
 * src/generated/state.generated.ts — no side block, no capture, no second model.
 * The authored store's encoded bytes go back out through sk.worldAuthored:
 * src/world_author.ts is their only fill point.
 */
import * as sk from "./generated/sketch.generated";
import { ABI } from "./generated/abi.generated";
import { Graphics } from "./graphics";
import { World } from "./world";
import { STATE_LANE_BYTES, copyStateLanes } from "./state_lane_io";
import { STATE_LANE_CORE, STATE_LANE_HOST } from "./generated/state.generated";
import { authoredEncode, authoredWirePtr, authoredWorld, syncSoundFacts } from "./world_author";
import { KestrelRouter, PresentationLoop } from "./runtime";
import { TRANSPORT, REFUSAL_NONE } from "./sound/transport";
import { Albatross } from "./albatross";
import { streetpassStore } from "./streetpass/store";
import { AvatarReadout } from "./streetpass/avatar";
import { ChartModel } from "./streetpass/charts";
import { syncSoundFacts } from "./world_author";
import { motionTo, motionCancel, seekValue } from "./generated/sketch.generated";
import { I32, i32FromU32 } from "./types";

/* THE HANDSHAKE: the high half is the wire version, the low half the door
 * count. src/generated/abi.generated.ts is the ONE home for the number; a host compares
 * this answer with lk_wasm_abi() before it binds, so a guest built against
 * another door surface or lk_core layout is refused instead of drawing into
 * a core that lacks a verb. */

/* Retired capture-door bound only: draw/drawPage refuse by name and the
 * present() path never reads this buffer. 4 KiB keeps the 2/2-page fixed
 * memory authority honest without a 64 KiB static allocation at start(). */
const INPUT_CAP: i32 = 4096;
/* The frame door's guest copy. The door carries every CLOSED segment, so the
 * cap must cover the core's RECORDER, not one segment: it is 8,192 B
 * (lk_wasm_sketch_capture_cap), and a smaller guest buffer would make the door
 * refuse a whole frame the core is holding. */
const FRAME_CAP: i32 = 8192;
/* The state channel's guest copy is state_lane_io.STATE_LANE_BYTES
 * (leafos_core.h LK_STATE_ARENA_BYTES): one prefix for core|host, one for the
 * motion read. The capacity and its copy-in door share one module. */

const inputBytes = new Uint8Array(INPUT_CAP);
const frameBytes = new Uint8Array(FRAME_CAP);
const stateBytes = new Uint8Array(STATE_LANE_BYTES);

const graphics = new Graphics();
const liveWorld = new World();
const router = new KestrelRouter();
const presentation = new PresentationLoop(router);
let stateLen: I32 = 0;
let frameLen: I32 = 0;

/* The handshake answer. The guest's one symbol; the C side's one is
 * lk_wasm_abi(), and both read the number from the ONE generated view. */
export function abi(): i32 { return ABI; }

export function input_ptr(): I32 { return <i32>inputBytes.dataStart; }
export function input_cap(): I32 { return INPUT_CAP; }
export function ops_ptr(): I32 { return <i32>frameBytes.dataStart; }
export function ops_len(): I32 { return frameLen; }
/* One record per segment the core CLOSED, walked by the stream's own [u16
 * length] framing: a covered page's frame is several of them, and answering
 * `1` for a multi-segment mirror would be the truncation again, in a count. */
export function ops_segments(): I32 {
  let at: I32 = 0;
  let count: I32 = 0;
  while (at + 2 <= frameLen) {
    const size: I32 = <i32>frameBytes[at] | (<i32>frameBytes[at + 1] << 8);
    /* A short or overrunning record is the door's refusal, never a prefix to
     * walk off the end of. */
    if (size <= 0 || at + 2 + size > frameLen) break;
    at += 2 + size;
    count += 1;
  }
  return count;
}
export function overflow(): I32 { return frameLen < 0 ? 1 : 0; }

/* The state channel's guest side: the host copies what the core emitted into
 * state_ptr(), which needs at most state_cap() bytes. */
export function state_ptr(): I32 { return <i32>stateBytes.dataStart; }
export function state_cap(): I32 { return STATE_LANE_BYTES; }
/* Bytes the host copied on the last call, and the named "the core emitted no
 * record" answer — a page asks this rather than reading a zero as screen 0. */
export function state_len(): I32 { return stateLen; }
/* The motion-only buffer and its last read, named for hosts that prove the
 * lane split instead of reading a second whole-state copy. */
export function motion_ptr(): I32 { return <i32>liveWorld.motionBytes.dataStart; }
export function motion_cap(): I32 { return liveWorld.motionBytes.length; }
export function motion_len(): I32 { return liveWorld.motionLen; }
export function state_present(): I32 { return liveWorld.present ? 1 : 0; }
export function screen(): I32 { return stateLen > 0 ? <i32>liveWorld.screen : -1; }
export function active_sketch(): I32 { return router.active; }
/* The one new door: the AS router will resolve page targets from the core's
 * nav record and call this; Phase 1 ships the binding, not that decision. */
export function requestScreen(id: i32): I32 { return sk.screenReq(id); }
/* The AS-owned history, readable and probeable without a C nav export. The
 * router, not the core, answers push/pop; -1 is the named refusal. */
export function navDepth(): I32 { return router.stack.depth; }
export function navCurrent(): I32 { return router.stack.current(); }
export function navZone(): I32 { return router.nav.lastZone; }
export function navPush(id: i32): I32 { return router.stack.push(id); }
export function navPop(): I32 { return router.stack.pop(); }
export function navReset(): void { router.stack.reset(0); }
export function presented_ticks(): I32 { return i32FromU32(presentation.presented); }

/* The pinned door table's 34 leafos + 6 Albatross imports stay unchanged.
 * These doors are RETIRED as play-ring authorities: present() never crosses
 * them. This explicit compatibility probe holds the bindings so the shipped
 * module's import set still matches the pin; passing run != 0 crosses them
 * only for a host-side binding check, never for a drawing decision. */
/* Host status doors into the ONE machine. The audible host calls these on
 * a canonical track load and on every play/pause status change; present()
 * then adopts the confirmed facts (ids 73/74/80) against that host answer. */
export function hostTrackLoad(releaseId: I32, trackNo: I32, durationMs: I32): I32 {
  const code: I32 = TRANSPORT.adoptAuthorityLoad(
    <u32>releaseId, <u16>trackNo, durationMs);
  syncSoundFacts();
  return code == <i32>REFUSAL_NONE ? 1 : code;
}
export function hostPlaying(bit: I32): I32 {
  TRANSPORT.reportHostPlaying(bit);
  syncSoundFacts();
  return <i32>TRANSPORT.status;
}

export function retiredRingDoors(run: I32): I32 {
  if (run == 0) return seekValue();
  const alb = new Albatross();
  return motionTo(255, 0, 0, 0) + motionCancel(255) + seekValue() +
         alb.durationSeconds() + alb.positionSeconds();
}

/* READ-ONLY OBSERVABILITY of the ONE authored store, not fact doors: no host
 * import, no C producer, no wire field and no second model. They exist so a
 * host test can name the AS-only gift/IMU facts the pinned record does not
 * encode; pages reach the same fields through authoredWorld(). */
export function authoredGiftSeq(): I32 { return <i32>authoredWorld().giftSeq; }
export function authoredGiftAction(): I32 { return <i32>authoredWorld().giftAction; }
export function authoredGiftTap(): I32 { return <i32>authoredWorld().giftTap; }
export function authoredImuAzimuthBam16(): I32 {
  return <i32>authoredWorld().imuAzimuthBam16;
}
export function authoredImuRadiusQ16(): I32 { return authoredWorld().imuRadiusQ16; }

/* Phase 1 StreetPass AS-ONLY facts. These are guest exports (host -> guest
 * calls), NOT wasm imports, state_host ids, ops.json fields or a C producer.
 * The installed controller has no PaWr, so they carry local profile/encounter
 * summary bytes only; PAWR_TRANSPORT_UNSUPPORTED is the named refusal on an
 * @gift encounter intent. Phase 2 may promote typed fields behind an
 * owner-gated ops.json + cascade. */
export function hostAvatarProfile(consent: I32, g0: I32, g1: I32, g2: I32,
                                  region: I32, mm: I32, dd: I32): I32 {
  return <i32>streetpassStore().setAvatar(<u8>consent, <u8>g0, <u8>g1, <u8>g2,
                                          <u16>region, <u8>mm, <u8>dd);
}
export function hostEncounter(pubLo: I32, pubHi: I32, digLo: I32, digHi: I32,
                              seenAtTicks: I32, transport: I32, consent: I32,
                              chartGenre: I32): I32 {
  return <i32>streetpassStore().recordEncounter(<u32>pubLo, <u32>pubHi,
    <u32>digLo, <u32>digHi, <u32>seenAtTicks, <u8>transport, <u8>consent,
    <u8>chartGenre);
}
export function streetPassReset(): void { streetpassStore().reset(); }
export function streetPassAuthority(): I32 { return <i32>streetpassStore().authority(); }
export function streetPassIntentRefusal(): I32 {
  return <i32>streetpassStore().intentRefusal;
}
export function streetPassEncounterCount(): I32 {
  return <i32>streetpassStore().encounterCount;
}
export function streetPassLastSeenTicks(): I32 {
  return <i32>streetpassStore().lastSeenTicks;
}
export function streetPassHistogramAt(i: I32): I32 {
  return <i32>streetpassStore().histogramAt(i);
}
const SP_AVATAR_PROBE: AvatarReadout = new AvatarReadout();
const SP_CHART_PROBE: ChartModel = new ChartModel();
export function streetPassHostMediaPosMs(): I32 { return <i32>liveWorld.hostMediaPosMs; }
export function streetPassHostMediaDurMs(): I32 { return liveWorld.hostMediaDurMs; }
export function streetPassChartRow(i: I32): I32 {
  SP_AVATAR_PROBE.read(liveWorld, streetpassStore());
  SP_CHART_PROBE.read(liveWorld, streetpassStore(), SP_AVATAR_PROBE);
  return i >= 0 && i < 6 ? SP_CHART_PROBE.rowValue[i] : -1;
}

/* THE ONE GUEST→HOST FACT DOOR. The authored store produced its own TLV+CRC
 * bytes; this only hands their address, length and named present flag to the
 * host door. No field is named, encoded or copied a second time here. */
function publishAuthored(): I32 {
  syncSoundFacts();
  const len: I32 = authoredEncode();
  if (len < 0) return -6;
  return sk.worldAuthored(authoredWirePtr(), len,
                          authoredWorld().present ? 1 : 0);
}

/* Installing the core's capture door is the only public seq rewind: every
 * frame starts at seq 0, exactly as the captured page frames did. The host
 * binds begin() to that install, so the recorder this frame fills is a fresh
 * one: nothing of the previous frame's mirror survives into this one. */
function beginFrame(): void {
  frameLen = 0;
  sk.begin();
  /* A page that left a transform active would leave it in the CORE across
   * segments as well as in this façade. Reset both at the frame seam: the op
   * lands in the NEW segment, after the capture door has rewound the stream,
   * so a mirror sees the state the first draw actually used. */
  if (!graphics.transformIsIdentity()) graphics.resetTransform();
}

/* THE MIRROR IS THE WHOLE FRAME. A blit CLOSES its segment, so a covered page
 * emits several and a one-segment door answers only the last of them — the
 * ops AFTER the cover, not the cover. This door copies the recorder's closed
 * records in the order the core closed them: the stream the executor itself
 * replays, so the ops a mirror consumer reads are the ops that were run. */
function closeFrame(): I32 {
  const len: I32 = sk.streamCopy(<i32>frameBytes.dataStart, FRAME_CAP);
  /* A refusal is -(need + 1) and is kept as the number it is: overflow() names
   * it, and present() returns it rather than a frame that looks whole. */
  frameLen = len;
  return frameLen;
}

/* ONE core|host read per present, then the bind: absent is a NAMED answer
 * and the pages draw the documented defaults. Motion has its own read and its
 * own buffer in the router, never a second whole-state copy here. */
function readState(): bool {
  const len: I32 = copyStateLanes(<i32>stateBytes.dataStart, STATE_LANE_BYTES,
                                  STATE_LANE_CORE | STATE_LANE_HOST);
  stateLen = len > 0 ? len : 0;
  /* bindCoreHostLanes adopts these bytes into the ONE typed authored store. */
  return liveWorld.bindCoreHostLanes(stateBytes, stateLen);
}

/* The retired capture doors stay in the export surface for ABI stability;
 * they refuse by name. Only present() draws. */
export function draw(len: i32): i32 {
  return len < 0 || len > INPUT_CAP ? -2 : -1;
}

export function drawPage(len: i32): i32 {
  return len < 0 || len > INPUT_CAP ? -2 : -1;
}

export function drawWorld(len: i32): i32 {
  /* It used to take the World block's length. The state is the core's now and
   * the tick is an argument, so this name has nothing left to say: present()
   * with the tick is the one drawing door. */
  return -1;
}

/* The host calls this once per logical 60 Hz tick with the core's tick index;
 * the ring presents on even ticks only. */
export function present(tick: i32): i32 {
  readState();
  /* ONE adoption of confirmed host facts per present, before any draw. */
  if (liveWorld.present) {
    TRANSPORT.adoptHostFacts(<i32>liveWorld.hostMediaPosMs,
                             liveWorld.hostMediaDurMs, liveWorld.hostAudioAsset);
  }
  beginFrame();
  if (presentation.draw(graphics, liveWorld, tick) < 0) return -5;
  if (publishAuthored() < 0) return -6;
  return closeFrame();
}
