/* entry.ts — the hosted module's export surface, now an IMPORTING guest.
 *
 * asc with --runtime stub and the generated sketch bindings produces a module
 * whose only host calls are the scalar sketch imports in as/sketch.generated.ts
 * plus the two copy doors: the frame (sk.streamCopy, the WHOLE frame — see
 * closeFrame) and the CORE'S STATE (sk.stateRead). A tick of the core emits
 * its own state record, the host copies the lanes into this module, and the
 * pages read them through as/state.generated.ts — no side block, no capture,
 * no second model.
 */
import * as sk from "./sketch.generated";
import { Graphics } from "./graphics";
import { World } from "./world";
import { KestrelRouter, PresentationLoop } from "./runtime";
import { I32, i32FromU32 } from "./types";

/* THE HANDSHAKE (tools/sketch-api.json "abi"): the high half is the version,
 * the low half the door count, and lk_wasm_abi() answers the same number. A
 * host compares the two before it binds, so a guest built against another door
 * surface or lk_core layout is refused instead of drawing into a core that
 * lacks a verb. Version 8: the v8 transform door pair moved the count to 79; the pinned core layout moved to 4304 B. */
const ABI: i32 = 524367;

const INPUT_CAP: i32 = 65536;
/* The frame door's guest copy. The door carries every CLOSED segment, so the
 * cap must cover the core's RECORDER, not one segment: it is 8,192 B
 * (lk_wasm_sketch_capture_cap), and a smaller guest buffer would make the door
 * refuse a whole frame the core is holding. */
const FRAME_CAP: i32 = 8192;
/* The state channel's guest copy: the core's own region (leafos_core.h
 * LK_STATE_ARENA_BYTES), so both lanes always fit. */
const STATE_CAP: i32 = 256;

const inputBytes = new Uint8Array(INPUT_CAP);
const frameBytes = new Uint8Array(FRAME_CAP);
const stateBytes = new Uint8Array(STATE_CAP);

const graphics = new Graphics();
const liveWorld = new World();
const router = new KestrelRouter();
const presentation = new PresentationLoop(router);
let stateLen: I32 = 0;
let frameLen: I32 = 0;

/* The handshake answer. The guest's one symbol; the C side's one is
 * lk_wasm_abi(), and both read the number from the ONE table. */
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
export function state_cap(): I32 { return STATE_CAP; }
/* Bytes the host copied on the last call, and the named "the core emitted no
 * record" answer — a page asks this rather than reading a zero as screen 0. */
export function state_len(): I32 { return stateLen; }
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

/* The host's copy of the core's state lanes, then the parse: absent is a
 * NAMED answer and the pages draw the documented defaults. */
function readState(): bool {
  const len: I32 = sk.stateRead(<i32>stateBytes.dataStart, STATE_CAP);
  stateLen = len > 0 ? len : 0;
  return liveWorld.parse(stateBytes, stateLen);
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
  beginFrame();
  if (presentation.draw(graphics, liveWorld, tick) < 0) return -5;
  return closeFrame();
}
