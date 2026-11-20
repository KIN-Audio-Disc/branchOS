/* screens/settings/state.ts — the PACKED PAGE FACTS in, typed facts out.
 *
 * The native fixture driver (tests/test_as_text_seam.c) drives the real C
 * SETTINGS page, reads its CLOSED wire segments through the sketch capture
 * door and INTERPRETS those ops into the facts below: the registry's token
 * channels, the four pen alphas, the medallion centre and radius, the two
 * menu gates, the uppercased screen name, the face declaration, every run
 * intent and every coverage row the C rasteriser produced. It writes SCALAR
 * FIELDS and named blobs — never a frame header, an opcode, a CRC, a segment
 * boundary or a run of payload bytes lifted from the capture.
 *
 * The page turns those facts into a p5-shaped sketch with direct Graphics
 * verbs; this parser only validates the packed layout and hands out offsets.
 *
 * HEADER (34 bytes): u8 magic 0x54, u8 version 2,
 *   u16 rows, u16 runs,
 *   u8 nameLen, u8 menuLayerVisible, u8 menuPolar,
 *   i16 cx, i16 cy, u16 radius,
 *   u8 fg[3], u8 bg[3], u8 ac[3],
 *   u8 washAlpha, u8 accentAlpha, u8 groundAlpha, u8 inkAlpha,
 *   u8 faceFont, u8 faceFlags, u16 faceWeight, u8 faceFallback,
 *   u8 faceNameLen.
 * Then name[nameLen], rows, the face's six fixed fields + faceName[n],
 * and the runs.
 *   ROW  i16 x, i16 y; u16 w, h, stride, n; u8 r, g, b, a; u8 cov[n]
 *   RUN  i16 x, i16 y; u8 font, size; u16 colour; i16 angle;
 *        u8 nameAt, u8 n — the run's UTF-8 is name[nameAt .. nameAt+n).
 */
export const SETTINGS_MAGIC: u8 = 0x54;
export const SETTINGS_VERSION: u8 = 2;
export const SETTINGS_HEADER: i32 = 34;
export const MAX_RECORDS: i32 = 256;

const O_ROWS: i32 = 2;
const O_RUNS: i32 = 4;
const O_NAME_LEN: i32 = 6;
const O_MENU_LAYER: i32 = 7;
const O_MENU_POLAR: i32 = 8;
const O_CX: i32 = 9;
const O_CY: i32 = 11;
const O_RADIUS: i32 = 13;
const O_FG: i32 = 15;
const O_BG: i32 = 18;
const O_AC: i32 = 21;
const O_WASH_ALPHA: i32 = 24;
const O_ACCENT_ALPHA: i32 = 25;
const O_GROUND_ALPHA: i32 = 26;
const O_INK_ALPHA: i32 = 27;
const O_FACE_FONT: i32 = 28;
const O_FACE_FLAGS: i32 = 29;
const O_FACE_WEIGHT: i32 = 30;
const O_FACE_FALLBACK: i32 = 32;
const O_FACE_NAME_LEN: i32 = 33;

const ROW_FIXED: i32 = 16;
const RUN_FIXED: i32 = 12;

/* One reusable fact record. No draw allocates: parse() keeps row/run offsets
 * in fixed arrays and the page overwrites this same object. */
export class SettingsRecord {
  cx: i32 = 0;
  cy: i32 = 0;
  radius: i32 = 0;
  menuLayer: u8 = 0;
  menuPolar: u8 = 0;
  fgR: u8 = 0; fgG: u8 = 0; fgB: u8 = 0;
  bgR: u8 = 0; bgG: u8 = 0; bgB: u8 = 0;
  acR: u8 = 0; acG: u8 = 0; acB: u8 = 0;
  washAlpha: u8 = 0;
  accentAlpha: u8 = 0;
  groundAlpha: u8 = 0;
  inkAlpha: u8 = 0;
  faceFont: u8 = 0;
  faceFlags: u8 = 0;
  faceWeight: u16 = 0;
  faceFallback: u8 = 0;
  faceNameLen: i32 = 0;
  nameAt: i32 = 0;
  nameLen: i32 = 0;
  x: i32 = 0;
  y: i32 = 0;
  w: i32 = 0;
  h: i32 = 0;
  stride: i32 = 0;
  angle: i32 = 0;
  colour: u16 = 0;
  font: u8 = 0;
  size: u8 = 0;
  r: u8 = 0;
  g: u8 = 0;
  b: u8 = 0;
  a: u8 = 0;
  n: i32 = 0;
  blobAt: i32 = 0;
}

export class SettingsInput {
  bytes: Uint8Array = new Uint8Array(0);
  rowOffsets: Int32Array = new Int32Array(MAX_RECORDS);
  runOffsets: Int32Array = new Int32Array(MAX_RECORDS);
  rows: i32 = 0;
  runs: i32 = 0;
  nameAt: i32 = SETTINGS_HEADER;
  nameLen: i32 = 0;
  faceNameAt: i32 = 0;
  faceNameLen: i32 = 0;
  bad: bool = false;
  private limit: i32 = 0;
  private rowsAt: i32 = 0;
  private runsAt: i32 = 0;

  private u8at(b: Uint8Array, at: i32): i32 {
    if (at < 0 || at >= this.limit || at >= b.length) { this.bad = true; return 0; }
    return <i32>b[at];
  }

  private u16at(b: Uint8Array, at: i32): i32 {
    return this.u8at(b, at) | (this.u8at(b, at + 1) << 8);
  }

  private i16at(b: Uint8Array, at: i32): i32 {
    const v: i32 = this.u16at(b, at);
    return v < 0x8000 ? v : v - 0x10000;
  }

  /* Validate every fact and every named blob before the sketch draws one
   * shape. A malformed layout is a refusal, never a guess at a field. */
  parse(b: Uint8Array, len: i32): bool {
    this.bytes = b;
    this.limit = len;
    this.bad = false;
    this.rows = 0;
    this.runs = 0;
    if (len < SETTINGS_HEADER || this.u8at(b, 0) != <i32>SETTINGS_MAGIC ||
        this.u8at(b, 1) != <i32>SETTINGS_VERSION) return false;
    this.rows = this.u16at(b, O_ROWS);
    this.runs = this.u16at(b, O_RUNS);
    this.nameLen = this.u8at(b, O_NAME_LEN);
    this.faceNameLen = this.u8at(b, O_FACE_NAME_LEN);
    if (this.bad || this.rows > MAX_RECORDS || this.runs > MAX_RECORDS ||
        this.nameLen <= 0 || this.faceNameLen <= 0) return false;
    this.nameAt = SETTINGS_HEADER;
    this.rowsAt = this.nameAt + this.nameLen;
    if (this.rowsAt > len) { this.bad = true; return false; }
    let at: i32 = this.rowsAt;
    for (let i: i32 = 0; i < this.rows; i++) {
      if (at + ROW_FIXED > len) { this.bad = true; return false; }
      const size: i32 = ROW_FIXED + this.u16at(b, at + 10);
      if (size < ROW_FIXED || at + size > len) { this.bad = true; return false; }
      this.rowOffsets[i] = at;
      at += size;
    }
    this.faceNameAt = at + 6;
    if (this.faceNameAt + this.faceNameLen > len) { this.bad = true; return false; }
    at = this.faceNameAt + this.faceNameLen;
    this.runsAt = at;
    for (let i: i32 = 0; i < this.runs; i++) {
      if (at + RUN_FIXED > len) { this.bad = true; return false; }
      const n: i32 = this.u8at(b, at + 11);
      const sliceAt: i32 = this.u8at(b, at + 10);
      const size: i32 = RUN_FIXED + n;
      if (n <= 0 || size < RUN_FIXED || at + size > len ||
          sliceAt + n > this.nameLen) { this.bad = true; return false; }
      this.runOffsets[i] = at;
      at += size;
    }
    if (at != len || this.bad) return false;
    return true;
  }

  header(out: SettingsRecord): void {
    const b: Uint8Array = this.bytes;
    out.cx = this.i16at(b, O_CX);
    out.cy = this.i16at(b, O_CY);
    out.radius = this.u16at(b, O_RADIUS);
    out.menuLayer = <u8>this.u8at(b, O_MENU_LAYER);
    out.menuPolar = <u8>this.u8at(b, O_MENU_POLAR);
    out.fgR = <u8>this.u8at(b, O_FG);
    out.fgG = <u8>this.u8at(b, O_FG + 1);
    out.fgB = <u8>this.u8at(b, O_FG + 2);
    out.bgR = <u8>this.u8at(b, O_BG);
    out.bgG = <u8>this.u8at(b, O_BG + 1);
    out.bgB = <u8>this.u8at(b, O_BG + 2);
    out.acR = <u8>this.u8at(b, O_AC);
    out.acG = <u8>this.u8at(b, O_AC + 1);
    out.acB = <u8>this.u8at(b, O_AC + 2);
    out.washAlpha = <u8>this.u8at(b, O_WASH_ALPHA);
    out.accentAlpha = <u8>this.u8at(b, O_ACCENT_ALPHA);
    out.groundAlpha = <u8>this.u8at(b, O_GROUND_ALPHA);
    out.inkAlpha = <u8>this.u8at(b, O_INK_ALPHA);
    out.nameAt = this.nameAt;
    out.nameLen = this.nameLen;
  }

  face(out: SettingsRecord): void {
    const b: Uint8Array = this.bytes;
    out.faceFont = <u8>this.u8at(b, O_FACE_FONT);
    out.faceFlags = <u8>this.u8at(b, O_FACE_FLAGS);
    out.faceWeight = <u16>this.u16at(b, O_FACE_WEIGHT);
    out.faceFallback = <u8>this.u8at(b, O_FACE_FALLBACK);
    out.faceNameLen = this.faceNameLen;
    out.blobAt = this.faceNameAt;
  }

  row(index: i32, out: SettingsRecord): void {
    const b: Uint8Array = this.bytes;
    const at: i32 = this.rowOffsets[index];
    out.x = this.i16at(b, at);
    out.y = this.i16at(b, at + 2);
    out.w = this.u16at(b, at + 4);
    out.h = this.u16at(b, at + 6);
    out.stride = this.u16at(b, at + 8);
    out.n = this.u16at(b, at + 10);
    out.r = <u8>this.u8at(b, at + 12);
    out.g = <u8>this.u8at(b, at + 13);
    out.b = <u8>this.u8at(b, at + 14);
    out.a = <u8>this.u8at(b, at + 15);
    out.blobAt = at + 16;
  }

  run(index: i32, out: SettingsRecord): void {
    const b: Uint8Array = this.bytes;
    const at: i32 = this.runOffsets[index];
    out.x = this.i16at(b, at);
    out.y = this.i16at(b, at + 2);
    out.font = <u8>this.u8at(b, at + 4);
    out.size = <u8>this.u8at(b, at + 5);
    out.colour = <u16>this.u16at(b, at + 6);
    out.angle = this.i16at(b, at + 8);
    out.n = this.u8at(b, at + 11);
    out.blobAt = this.nameAt + this.u8at(b, at + 10);
  }
}
