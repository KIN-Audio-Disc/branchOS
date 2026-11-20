/* screens/history/state.ts — the PACKED PAGE FACTS in, typed facts out.
 *
 * The native fixture driver (tests/test_as_history.c) loads the committed
 * synthetic user image, drives the REAL lk_history_page_draw and INTERPRETS
 * its closed wire segments into the facts below: token channels and alphas,
 * both menu gates, the stored and clamped cursor, the first visible row, the
 * total row count, each line's geometry and exact RGBA, every coverage row the
 * C rasteriser produced, the once-per-segment face, every run intent (x, y,
 * font, size, colour, angle, align and a slice of its own named blob) and one
 * NAMED BLOB per string — the title, each row's stamp and each row's
 * right-aligned entry. It writes scalar fields and named blobs: never an
 * opcode, frame header, CRC, segment boundary or payload byte range.
 *
 * The page turns those facts into a p5-shaped sketch with direct Graphics
 * verbs; this parser only validates the packed layout and hands out offsets.
 *
 * HEADER (32 bytes): u8 magic 0x55, u8 version 1,
 *   u16 visibleRows, u16 rowCount,
 *   i16 cursorStored, i16 cursorClamped, i16 firstRow,
 *   u8 fg[3], bg[3], ac[3],
 *   u8 washAlpha, hairAlpha, accentAlpha,
 *   u8 menuLayerVisible, u8 menuPolar,
 *   u8 faceFont, u8 faceFlags, u16 faceWeight, u8 faceFallback,
 *   u8 faceNameLen.
 * Then faceName[faceNameLen], the title's TEXT, and for each visible row:
 *   u8 lineCount, LINE[lineCount], TEXT stamp, TEXT entry.
 *   LINE  i16 x0, y0, x1, y1; u8 r, g, b, a
 *   TEXT  u8 nameLen, u8 align, u16 blobLen, u16 covCount, u16 runCount,
 *         name[nameLen], blob[blobLen], COV[covCount], RUN[runCount]
 *   COV   i16 x, y; u16 w, h, stride, n; u8 r, g, b, a; u8 cov[n]
 *   RUN   i16 x, y; u8 font, size; u16 colour; i16 angle;
 *         u8 align; u16 blobAt; u8 n
 */
export const HISTORY_MAGIC: u8 = 0x55;
export const HISTORY_VERSION: u8 = 1;
export const HISTORY_HEADER: i32 = 32;
export const LINE_FIXED: i32 = 12;
export const TEXT_FIXED: i32 = 8;
export const COV_FIXED: i32 = 16;
export const RUN_FIXED: i32 = 14;
export const MAX_ROWS: i32 = 8;

const O_ROWS: i32 = 2;
const O_ROW_COUNT: i32 = 4;
const O_CURSOR_STORED: i32 = 6;
const O_CURSOR_CLAMPED: i32 = 8;
const O_FIRST: i32 = 10;
const O_FG: i32 = 12;
const O_BG: i32 = 15;
const O_AC: i32 = 18;
const O_WASH_A: i32 = 21;
const O_HAIR_A: i32 = 22;
const O_ACCENT_A: i32 = 23;
const O_MENU_LAYER: i32 = 24;
const O_MENU_POLAR: i32 = 25;
const O_FACE_FONT: i32 = 26;
const O_FACE_FLAGS: i32 = 27;
const O_FACE_WEIGHT: i32 = 28;
const O_FACE_FALLBACK: i32 = 30;
const O_FACE_NAME_LEN: i32 = 31;

/* One reusable fact record. No draw allocates: parse() keeps row/text offsets
 * in fixed arrays and the page overwrites this same object. */
export class HistoryRecord {
  rows: i32 = 0;
  rowCount: i32 = 0;
  cursorStored: i32 = 0;
  cursorClamped: i32 = 0;
  firstRow: i32 = 0;
  fgR: u8 = 0; fgG: u8 = 0; fgB: u8 = 0;
  bgR: u8 = 0; bgG: u8 = 0; bgB: u8 = 0;
  acR: u8 = 0; acG: u8 = 0; acB: u8 = 0;
  washAlpha: u8 = 0;
  hairAlpha: u8 = 0;
  accentAlpha: u8 = 0;
  menuLayer: u8 = 0;
  menuPolar: u8 = 0;
  faceFont: u8 = 0;
  faceFlags: u8 = 0;
  faceWeight: u16 = 0;
  faceFallback: u8 = 0;
  faceNameAt: i32 = 0;
  faceNameLen: i32 = 0;
  /* one line fact */
  x0: i32 = 0; y0: i32 = 0; x1: i32 = 0; y1: i32 = 0;
  r: u8 = 0; g: u8 = 0; b: u8 = 0; a: u8 = 0;
  /* one named string and its intents */
  textAt: i32 = 0;
  nameAt: i32 = 0;
  nameLen: i32 = 0;
  align: u8 = 0;
  blobAt: i32 = 0;
  blobLen: i32 = 0;
  covAt: i32 = 0;
  covCount: i32 = 0;
  runsAt: i32 = 0;
  runCount: i32 = 0;
  /* one coverage fact */
  x: i32 = 0; y: i32 = 0; w: i32 = 0; h: i32 = 0; stride: i32 = 0;
  n: i32 = 0;
  covBlobAt: i32 = 0;
  /* one run fact */
  font: u8 = 0;
  size: u8 = 0;
  colour: u16 = 0;
  angle: i32 = 0;
  runAlign: u8 = 0;
  runBlobAt: i32 = 0;
  runN: i32 = 0;
}

export class HistoryInput {
  bytes: Uint8Array = new Uint8Array(0);
  readonly lineCounts: Uint8Array = new Uint8Array(MAX_ROWS);
  readonly lineAt: Int32Array = new Int32Array(MAX_ROWS);
  readonly stampAt: Int32Array = new Int32Array(MAX_ROWS);
  readonly entryAt: Int32Array = new Int32Array(MAX_ROWS);
  rows: i32 = 0;
  rowCount: i32 = 0;
  titleAt: i32 = 0;
  faceNameAt: i32 = HISTORY_HEADER;
  faceNameLen: i32 = 0;
  bad: bool = false;
  private limit: i32 = 0;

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
    if (len < HISTORY_HEADER || this.u8at(b, 0) != <i32>HISTORY_MAGIC ||
        this.u8at(b, 1) != <i32>HISTORY_VERSION) return false;
    this.rows = this.u16at(b, O_ROWS);
    this.rowCount = this.u16at(b, O_ROW_COUNT);
    this.faceNameLen = this.u8at(b, O_FACE_NAME_LEN);
    if (this.bad || this.rows <= 0 || this.rows > MAX_ROWS ||
        this.faceNameLen <= 0) return false;
    this.faceNameAt = HISTORY_HEADER;
    let at: i32 = HISTORY_HEADER + this.faceNameLen;
    if (at > len) { this.bad = true; return false; }
    this.titleAt = at;
    at = this.skipText(at);
    for (let i: i32 = 0; i < this.rows; i++) {
      if (at >= len) { this.bad = true; return false; }
      const count: i32 = this.u8at(b, at);
      if (count != 1 && count != 12) { this.bad = true; return false; }
      this.lineCounts[i] = <u8>count;
      at++;
      if (at + count * LINE_FIXED > len) { this.bad = true; return false; }
      this.lineAt[i] = at;
      at += count * LINE_FIXED;
      this.stampAt[i] = at;
      at = this.skipText(at);
      this.entryAt[i] = at;
      at = this.skipText(at);
    }
    if (at != len || this.bad) return false;
    return true;
  }

  private skipText(at: i32): i32 {
    if (at < 0 || at + TEXT_FIXED > this.limit) { this.bad = true; return at; }
    const b: Uint8Array = this.bytes;
    const nameLen: i32 = this.u8at(b, at);
    const blobLen: i32 = this.u16at(b, at + 2);
    const covCount: i32 = this.u16at(b, at + 4);
    const runCount: i32 = this.u16at(b, at + 6);
    if (nameLen <= 0 || blobLen <= 0 || covCount <= 0 || runCount <= 0) {
      this.bad = true;
      return at;
    }
    let p: i32 = at + TEXT_FIXED + nameLen + blobLen;
    if (p > this.limit) { this.bad = true; return at; }
    for (let i: i32 = 0; i < covCount; i++) {
      if (p + COV_FIXED > this.limit) { this.bad = true; return at; }
      p += COV_FIXED + this.u16at(b, p + 10);
    }
    p += runCount * RUN_FIXED;
    if (p > this.limit) { this.bad = true; return at; }
    return p;
  }

  lineOffset(index: i32): i32 { return this.lineAt[index]; }
  stampOffset(index: i32): i32 { return this.stampAt[index]; }
  entryOffset(index: i32): i32 { return this.entryAt[index]; }

  header(out: HistoryRecord): void {
    const b: Uint8Array = this.bytes;
    out.rows = this.rows;
    out.rowCount = this.rowCount;
    out.cursorStored = this.i16at(b, O_CURSOR_STORED);
    out.cursorClamped = this.i16at(b, O_CURSOR_CLAMPED);
    out.firstRow = this.i16at(b, O_FIRST);
    out.fgR = <u8>this.u8at(b, O_FG);
    out.fgG = <u8>this.u8at(b, O_FG + 1);
    out.fgB = <u8>this.u8at(b, O_FG + 2);
    out.bgR = <u8>this.u8at(b, O_BG);
    out.bgG = <u8>this.u8at(b, O_BG + 1);
    out.bgB = <u8>this.u8at(b, O_BG + 2);
    out.acR = <u8>this.u8at(b, O_AC);
    out.acG = <u8>this.u8at(b, O_AC + 1);
    out.acB = <u8>this.u8at(b, O_AC + 2);
    out.washAlpha = <u8>this.u8at(b, O_WASH_A);
    out.hairAlpha = <u8>this.u8at(b, O_HAIR_A);
    out.accentAlpha = <u8>this.u8at(b, O_ACCENT_A);
    out.menuLayer = <u8>this.u8at(b, O_MENU_LAYER);
    out.menuPolar = <u8>this.u8at(b, O_MENU_POLAR);
    out.faceFont = <u8>this.u8at(b, O_FACE_FONT);
    out.faceFlags = <u8>this.u8at(b, O_FACE_FLAGS);
    out.faceWeight = <u16>this.u16at(b, O_FACE_WEIGHT);
    out.faceFallback = <u8>this.u8at(b, O_FACE_FALLBACK);
    out.faceNameAt = this.faceNameAt;
    out.faceNameLen = this.faceNameLen;
  }

  line(at: i32, out: HistoryRecord): void {
    const b: Uint8Array = this.bytes;
    out.x0 = this.i16at(b, at);
    out.y0 = this.i16at(b, at + 2);
    out.x1 = this.i16at(b, at + 4);
    out.y1 = this.i16at(b, at + 6);
    out.r = <u8>this.u8at(b, at + 8);
    out.g = <u8>this.u8at(b, at + 9);
    out.b = <u8>this.u8at(b, at + 10);
    out.a = <u8>this.u8at(b, at + 11);
  }

  text(at: i32, out: HistoryRecord): void {
    const b: Uint8Array = this.bytes;
    out.textAt = at;
    out.nameLen = this.u8at(b, at);
    out.align = <u8>this.u8at(b, at + 1);
    out.blobLen = this.u16at(b, at + 2);
    out.covCount = this.u16at(b, at + 4);
    out.runCount = this.u16at(b, at + 6);
    out.nameAt = at + TEXT_FIXED;
    out.blobAt = out.nameAt + out.nameLen;
    out.covAt = out.blobAt + out.blobLen;
    out.runsAt = out.covAt;
    for (let i: i32 = 0; i < out.covCount; i++) {
      out.runsAt += COV_FIXED + this.u16at(b, out.runsAt + 10);
    }
  }

  coverage(index: i32, out: HistoryRecord): void {
    const b: Uint8Array = this.bytes;
    let at: i32 = out.covAt;
    for (let i: i32 = 0; i < index; i++) {
      at += COV_FIXED + this.u16at(b, at + 10);
    }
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
    out.covBlobAt = at + COV_FIXED;
  }

  run(index: i32, out: HistoryRecord): void {
    const b: Uint8Array = this.bytes;
    const at: i32 = out.runsAt + index * RUN_FIXED;
    out.x = this.i16at(b, at);
    out.y = this.i16at(b, at + 2);
    out.font = <u8>this.u8at(b, at + 4);
    out.size = <u8>this.u8at(b, at + 5);
    out.colour = <u16>this.u16at(b, at + 6);
    out.angle = this.i16at(b, at + 8);
    out.runAlign = <u8>this.u8at(b, at + 10);
    out.runBlobAt = out.blobAt + this.u16at(b, at + 11);
    out.runN = this.u8at(b, at + 13);
  }
}
