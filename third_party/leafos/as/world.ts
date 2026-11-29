/* world.ts — the one live fact record the creative template reads.
 *
 * A World block is NOT a page capture. The host writes the C core's current
 * state into this fixed 64-byte ABI every logical tick; sketches and components
 * read it directly. No opcode, frame header, coverage row, art blob or
 * capture-derived page fact is allowed in here. The block is allocated once at
 * module init, so a draw never grows linear memory.
 *
 * Layout (little endian, all offsets from block start):
 *   0  u16 magic (0x574c "WL")      2  u8 version
 *   3  u8 screen                   4  u8 menuPolar
 *   5  u8 menuLayer                6  u8 playing
 *   7  u8 ringOn                   8  u8 inputType
 *   9  u8 inputCode               10  u16 selection
 *  12  u16 sectorCount            14  u32 logical tick
 *  18  u8 battery                 19  u8 packStatus
 *  20  u16 packCount              22  u16 coverId
 *  24  u32 mediaPosition          28  u32 mediaDuration
 *  32  u8 reason                  33  u8 hint
 *  34  u16 frameCount            36  rgba fg
 *  40  rgba bg                    44  rgba accent
 *  48  u8 layerMask[4]            52  u16 labelLen
 *  54  u16 reserved               56  u8 label[8]
 */
import { U8, U16, U32, I32, Slot, Byte, FrameCount, i32FromU8, i32FromU16 } from "./types";

export const WORLD_MAGIC: u16 = 0x574c;
export const WORLD_VERSION: u8 = 1;
export const WORLD_BYTES: i32 = 64;
export const LABEL_CAP: i32 = 8;

const O_MAGIC: i32 = 0;
const O_VERSION: i32 = 2;
const O_SCREEN: i32 = 3;
const O_MENU_POLAR: i32 = 4;
const O_MENU_LAYER: i32 = 5;
const O_PLAYING: i32 = 6;
const O_RING: i32 = 7;
const O_INPUT_TYPE: i32 = 8;
const O_INPUT_CODE: i32 = 9;
const O_SELECTION: i32 = 10;
const O_SECTORS: i32 = 12;
const O_TICK: i32 = 14;
const O_BATTERY: i32 = 18;
const O_PACK_STATUS: i32 = 19;
const O_PACK_COUNT: i32 = 20;
const O_COVER: i32 = 22;
const O_MEDIA_POS: i32 = 24;
const O_MEDIA_DUR: i32 = 28;
const O_REASON: i32 = 32;
const O_HINT: i32 = 33;
const O_FRAME_COUNT: i32 = 34;
const O_FG: i32 = 36;
const O_BG: i32 = 40;
const O_ACCENT: i32 = 44;
const O_LAYERS: i32 = 48;
const O_LABEL_LEN: i32 = 52;
const O_LABEL: i32 = 56;

/* The typed view. Every field is a named fact the host owns; nothing here
 * caches a picture. Reused across draws: parse() overwrites these fields. */
export class World {
  bytes: Uint8Array = new Uint8Array(0);
  screen: U8 = 0;
  menuPolar: U8 = 0;
  menuLayer: U8 = 0;
  playing: U8 = 0;
  ringOn: U8 = 0;
  inputType: U8 = 0;
  inputCode: U8 = 0;
  selection: U16 = 0;
  sectorCount: U16 = 0;
  tick: U32 = 0;
  battery: U8 = 0;
  packStatus: U8 = 0;
  packCount: U16 = 0;
  coverId: U16 = 0;
  mediaPos: U32 = 0;
  mediaDur: U32 = 0;
  reason: U8 = 0;
  hint: U8 = 0;
  frameCount: FrameCount = 0;
  labelLen: I32 = 0;
  labelAt: I32 = O_LABEL;

  private u8at(b: Uint8Array, at: I32): I32 {
    if (at < 0 || at >= b.length) return -1;
    return i32FromU8(b[at]);
  }

  private u16at(b: Uint8Array, at: I32): I32 {
    const lo = this.u8at(b, at);
    const hi = this.u8at(b, at + 1);
    if (lo < 0 || hi < 0) return -1;
    return lo | (hi << 8);
  }

  private u32at(b: Uint8Array, at: I32): I32 {
    const lo = this.u16at(b, at);
    const hi = this.u16at(b, at + 2);
    if (lo < 0 || hi < 0) return -1;
    return lo | (hi << 16);
  }

  /* Refuse a short or malformed block by name. A guessed World is worse than
   * no frame: the router would draw a picture from facts nobody supplied.
   * The literal field casts below are the host pin's ABI table: keep their shape. */
  parse(b: Uint8Array, len: i32): bool {
    if (len != WORLD_BYTES || b.length < WORLD_BYTES) return false;
    if (this.u16at(b, O_MAGIC) != i32FromU16(WORLD_MAGIC)) return false;
    if (this.u8at(b, O_VERSION) != i32FromU8(WORLD_VERSION)) return false;
    const labelLen = this.u16at(b, O_LABEL_LEN);
    if (labelLen < 0 || labelLen > LABEL_CAP) return false;
    const tick = this.u32at(b, O_TICK);
    const pos = this.u32at(b, O_MEDIA_POS);
    const dur = this.u32at(b, O_MEDIA_DUR);
    if (tick < 0 || pos < 0 || dur < 0) return false;
    this.bytes = b;
    this.screen = <u8>this.u8at(b, O_SCREEN);
    this.menuPolar = <u8>this.u8at(b, O_MENU_POLAR);
    this.menuLayer = <u8>this.u8at(b, O_MENU_LAYER);
    this.playing = <u8>this.u8at(b, O_PLAYING);
    this.ringOn = <u8>this.u8at(b, O_RING);
    this.inputType = <u8>this.u8at(b, O_INPUT_TYPE);
    this.inputCode = <u8>this.u8at(b, O_INPUT_CODE);
    this.selection = <u16>this.u16at(b, O_SELECTION);
    this.sectorCount = <u16>this.u16at(b, O_SECTORS);
    this.tick = <u32>tick;
    this.battery = <u8>this.u8at(b, O_BATTERY);
    this.packStatus = <u8>this.u8at(b, O_PACK_STATUS);
    this.packCount = <u16>this.u16at(b, O_PACK_COUNT);
    this.coverId = <u16>this.u16at(b, O_COVER);
    this.mediaPos = <u32>pos;
    this.mediaDur = <u32>dur;
    this.reason = <u8>this.u8at(b, O_REASON);
    this.hint = <u8>this.u8at(b, O_HINT);
    this.frameCount = <u16>this.u16at(b, O_FRAME_COUNT);
    this.labelLen = labelLen;
    this.labelAt = O_LABEL;
    return true;
  }

  token(slot: Slot, part: Byte): I32 {
    const base = O_FG + slot * 4 + part;
    const v = this.u8at(this.bytes, base);
    return v < 0 ? 0 : v;
  }

  layer(slot: Slot): I32 {
    const v = this.u8at(this.bytes, O_LAYERS + slot);
    return v < 0 ? 0 : v;
  }
}
