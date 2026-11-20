/* entry.ts — the hosted module's whole export surface.
 *
 * `asc as/entry.ts --runtime stub --use abort= --use trace=` produces a module
 * that instantiates in Node with {} imports: no DOM, no WASI, no allocator
 * exports, no host functions. The host writes the packed input at input_ptr(),
 * calls draw(byteLength), then reads ops_ptr()/ops_len(). Ops are a sequence of
 * [u16 segment length][wire frame bytes], identical to the C capture door.
 */
import { OpWriter, frameChecksum, HEADER_BYTES, OP_END_FRAME } from "./wire";
import { Graphics, StyleDiffStack, DIFF_DEPTH, DIFF_KEYS } from "./graphics";
import { PlaylistInput, drawPlaylist, INPUT_MAGIC as PLAYLIST_MAGIC } from "./screens/playlist";
import { SettingsInput, drawSettings, SETTINGS_MAGIC } from "./screens/settings";
import { HistoryInput, drawHistory, HISTORY_MAGIC } from "./screens/history";
import { PlayingInput, drawPlaying, PLAYING_MAGIC } from "./screens/playing";
import { HomeInput, drawHome, HOME_MAGIC } from "./screens/home";
import { BrowseInput, drawBrowse, BROWSE_MAGIC } from "./screens/browse";
import { World, WORLD_BYTES } from "./world";
import { KestrelRouter, PresentationLoop } from "./runtime";

/* HISTORY's page facts carry every C raster row as a named blob: ~25 KB for
 * the synthetic image. One bounded input arena, allocated at module init. */
const INPUT_CAP: i32 = 65536;
const FRAME_CAP: i32 = 4096;
/* HISTORY closes one segment per raster row and per exact line (well over a
 * thousand on the synthetic image), so the bounded op arena is larger. It is
 * still one allocation at module init: no draw grows linear memory. */
const OPS_CAP: i32 = 131072;
const SHAPE_CAP: i32 = 255 * 4;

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

/* The generic writer's frozen 256-segment ceiling is a PLAYLIST-era bound.
 * HISTORY closes one segment per C coverage row and per exact line (over a
 * thousand). wire.ts is the frozen emitters file and is not edited here: this
 * ONE writer subclass keeps its framing, checksum, field order and seq wrap
 * verbatim and raises only the record ceiling to the bounded output buffer.
 * The bytes are unchanged; ops_segments() still reports the true count. */
class PageWriter extends OpWriter {
  flush(): void {
    if (!this.open) return;
    if (this.len <= HEADER_BYTES) {
      this.open = false;
      this.seq = <u8>(this.seq + 1);
      return;
    }
    if (this.len + 3 > this.frame.length) { this.overflow = true; return; }
    const at: i32 = this.len;
    this.len += 3;
    const sum: u16 = frameChecksum(this.frame, HEADER_BYTES, at - HEADER_BYTES);
    this.frame[at] = OP_END_FRAME;
    this.frame[at + 1] = <u8>sum;
    this.frame[at + 2] = <u8>((<u32>sum) >> 8);
    this.open = false;
    const size: i32 = at + 3;
    if (size > 0xffff || this.outLen + 2 + size > this.out.length) {
      this.overflow = true;
      return;
    }
    this.out[this.outLen] = <u8>size;
    this.out[this.outLen + 1] = <u8>(size >> 8);
    for (let i: i32 = 0; i < size; i++) this.out[this.outLen + 2 + i] = this.frame[i];
    this.outLen += 2 + size;
    this.segments += 1;
    this.seq = <u8>(this.seq + 1);
  }
}

const writer = new PageWriter(frameBytes, opsBytes);
const diffs = new StyleDiffStack(diffKeys, diffPrev, diffBase, diffParents);
const graphics = new Graphics(writer, diffs, shapeBytes);
const playlist = new PlaylistInput();
const settings = new SettingsInput();
const history = new HistoryInput();
const playing = new PlayingInput();
const home = new HomeInput();
const browse = new BrowseInput();
const liveWorld = new World();
const router = new KestrelRouter();
const presentation = new PresentationLoop(router);
let worldReady: bool = false;

export function input_ptr(): i32 { return <i32>inputBytes.dataStart; }
export function input_cap(): i32 { return INPUT_CAP; }
export function ops_ptr(): i32 { return <i32>opsBytes.dataStart; }
export function ops_len(): i32 { return writer.outLen; }
export function ops_segments(): i32 { return writer.segments; }
export function overflow(): i32 { return writer.overflow || diffs.overflow ? 1 : 0; }

export function world_ptr(): i32 { return <i32>worldBytes.dataStart; }
export function world_cap(): i32 { return WORLD_BYTES; }
export function world_screen(): i32 { return worldReady ? <i32>liveWorld.screen : -1; }
export function active_sketch(): i32 { return router.active; }
export function presented_ticks(): i32 { return <i32>presentation.presented; }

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

/* The playlist shim keeps its name and its one-page contract. */
export function draw(len: i32): i32 {
  if (len < 0 || len > INPUT_CAP) return -2;
  beginFrame();
  if (!playlist.parse(inputBytes, len)) return -1;
  drawPlaylist(graphics, playlist);
  return writer.outLen;
}

/* Generic page dispatch: the packed input's magic names the page. Unrecognised
 * magic is a refusal, never a best guess at another screen's fields. */
export function drawPage(len: i32): i32 {
  if (len < 0 || len > INPUT_CAP) return -2;
  beginFrame();
  const magic: i32 = len > 0 ? <i32>inputBytes[0] : -1;
  if (magic == <i32>PLAYLIST_MAGIC) {
    if (!playlist.parse(inputBytes, len)) return -1;
    drawPlaylist(graphics, playlist);
    return writer.outLen;
  }
  if (magic == <i32>SETTINGS_MAGIC) {
    if (!settings.parse(inputBytes, len)) return -1;
    drawSettings(graphics, settings);
    return writer.outLen;
  }
  if (magic == <i32>HISTORY_MAGIC) {
    if (!history.parse(inputBytes, len)) return -1;
    drawHistory(graphics, history);
    return writer.outLen;
  }
  if (magic == <i32>PLAYING_MAGIC) {
    if (!playing.parse(inputBytes, len)) return -1;
    drawPlaying(graphics, playing);
    return writer.outLen;
  }
  if (magic == <i32>HOME_MAGIC) {
    if (!home.parse(inputBytes, len)) return -1;
    drawHome(graphics, home);
    return writer.outLen;
  }
  if (magic == <i32>BROWSE_MAGIC) {
    if (!browse.parse(inputBytes, len)) return -1;
    drawBrowse(graphics, browse);
    return writer.outLen;
  }
  return -1;
}

/* Parse a host-written World block and present it on that block's logical
 * tick. The block carries facts only — no capture, no op bytes, no art blob. */
export function drawWorld(len: i32): i32 {
  if (!liveWorld.parse(worldBytes, len)) return -4;
  worldReady = true;
  beginFrame();
  if (presentation.draw(graphics, liveWorld, <i32>liveWorld.tick) < 0) return -5;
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
