/* entry.ts — the hosted module's whole export surface.
 *
 * `asc as/entry.ts --runtime stub --use abort= --use trace=` produces a module
 * that instantiates in Node with {} imports: no DOM, no WASI, no allocator
 * exports, no host functions. The host writes the packed input at input_ptr(),
 * calls draw(byteLength), then reads ops_ptr()/ops_len(). Ops are a sequence of
 * [u16 segment length][wire frame bytes], identical to the C capture door.
 */
import { OpWriter } from "./wire";
import { Graphics, StyleDiffStack, DIFF_DEPTH, DIFF_KEYS } from "./graphics";
import { World, WORLD_BYTES } from "./world";
import { KestrelRouter, PresentationLoop } from "./runtime";
import { I32, i32FromU8, i32FromU32 } from "./types";

/* HISTORY's page facts carry every C raster row as a named blob: ~25 KB for
 * the synthetic image. One bounded input arena, allocated at module init. */
const INPUT_CAP: i32 = 65536;
const FRAME_CAP: i32 = 4096;
/* HISTORY closes one segment per raster row and per exact line (well over a
 * thousand on the synthetic image), so the bounded op arena is larger. It is
 * still one allocation at module init: no draw grows linear memory. */
const OPS_CAP: i32 = 131072;
const SHAPE_CAP: i32 = 255 * 4;
/* HISTORY closes one segment per C raster row and exact line (over a thousand).
 * This is a RECORD CAPACITY, not framing: wire.ts still emits every header,
 * CRC and length prefix. */
const SEGMENT_CAP: i32 = 4096;

const inputBytes = new Uint8Array(INPUT_CAP);
const frameBytes = new Uint8Array(FRAME_CAP);
const opsBytes = new Uint8Array(OPS_CAP);
const diffKeys = new Uint8Array(DIFF_DEPTH * DIFF_KEYS);
const diffPrev = new Uint32Array(DIFF_DEPTH * DIFF_KEYS);
const diffBase = new Uint32Array(DIFF_DEPTH);
const diffParents = new Uint32Array(DIFF_DEPTH);
const shapeBytes = new Uint8Array(SHAPE_CAP);
/* The live World is a SEPARATE 64-byte host-written block. A page capture and
 * a World fact are deliberately different inputs: drawPage stays byte-proof,
 * drawWorld/present are the creative-template seam. */
const worldBytes = new Uint8Array(WORLD_BYTES);

/* The generic writer's 256-segment ceiling is a PLAYLIST-era capacity bound.
 * A page needs more records; it does NOT need a second framing implementation.
 * The only difference is the constructor argument — every header, CRC, length
 * prefix and seq wrap comes from wire.ts, so the two paths cannot frame
 * differently. ops_segments() still reports the true count. */
class PageWriter extends OpWriter {
  constructor(frame: Uint8Array, out: Uint8Array) {
    super(frame, out, SEGMENT_CAP);
  }
}

const writer = new PageWriter(frameBytes, opsBytes);
const diffs = new StyleDiffStack(diffKeys, diffPrev, diffBase, diffParents);
const graphics = new Graphics(writer, diffs, shapeBytes);
const liveWorld = new World();
const router = new KestrelRouter();
const presentation = new PresentationLoop(router);
let worldReady: bool = false;

export function input_ptr(): I32 { return <i32>inputBytes.dataStart; }
export function input_cap(): I32 { return INPUT_CAP; }
export function ops_ptr(): I32 { return <i32>opsBytes.dataStart; }
export function ops_len(): I32 { return writer.outLen; }
export function ops_segments(): I32 { return writer.segments; }
export function overflow(): I32 { return writer.overflow || diffs.overflow ? 1 : 0; }

export function world_ptr(): I32 { return <i32>worldBytes.dataStart; }
export function world_cap(): I32 { return WORLD_BYTES; }
export function world_screen(): I32 { return worldReady ? i32FromU8(liveWorld.screen) : -1; }
export function active_sketch(): I32 { return router.active; }
export function presented_ticks(): I32 { return i32FromU32(presentation.presented); }

/* Every draw starts a fresh numbered stream, exactly as the native capture
 * door does when a test installs it at a segment boundary. */
function beginFrame(): void {
  writer.outLen = 0;
  writer.segments = 0;
  writer.overflow = false;
  writer.seq = 0;
  writer.len = 0;
  writer.open = false;
  writer.begin();
}

/* The capture-derived page doors remain in the export surface for ABI
 * stability, but the C pages and their AS ports were retired. They refuse by
 * name; only drawWorld/present draw. */
export function draw(len: i32): i32 {
  return len < 0 || len > INPUT_CAP ? -2 : -1;
}

export function drawPage(len: i32): i32 {
  return len < 0 || len > INPUT_CAP ? -2 : -1;
}

/* Parse a host-written World block and present it on that block's logical
 * tick. The block carries facts only — no capture, no op bytes, no art blob. */
export function drawWorld(len: i32): i32 {
  if (!liveWorld.parse(worldBytes, len)) return -4;
  worldReady = true;
  beginFrame();
  if (presentation.draw(graphics, liveWorld, i32FromU32(liveWorld.tick)) < 0) return -5;
  return writer.outLen;
}

/* The 60 Hz host calls present every tick; the loop presents on even ticks
 * and refuses repeats. The World stays whatever the last drawWorld supplied. */
export function present(tick: i32): i32 {
  if (!worldReady || !liveWorld.parse(worldBytes, WORLD_BYTES)) return -3;
  beginFrame();
  if (presentation.draw(graphics, liveWorld, tick) < 0) return -5;
  return writer.outLen;
}
