/* screens/playing/state.ts — the PACKED PAGE FACTS in, typed facts out.
 *
 * The native fixture driver (tests/test_as_playing.c) generates the
 * deterministic RGB222 cover with cover_fill, binds it with lk_cover_bind,
 * installs a caller-owned resource store, fixes the registry tokens, the layer
 * gates, PLAYING's finger facts and the LIKED store, drives the REAL C page
 * lk_playing_draw and INTERPRETS its closed wire segments into the facts below:
 * the token channels and pen alphas, the face and gate flags, the rim/ground
 * geometry, the medallion sprite fields (id, box, angle, flags, dither, alpha),
 * the twelve control-line geometries with exact RGBA, the pip, and one NAMED
 * BLOB per string (five transport glyphs and the transport state) with every
 * coverage row, once-per-segment face and run intent the C rasteriser emitted.
 *
 * It packs NO RGB444 payload, opcode, frame header, CRC, segment boundary or
 * payload byte range. The snapshot lives in the caller's resource store; the
 * page only names its id in the sprite fact. This parser validates the packed
 * layout and hands out offsets; page.ts decides which verbs express the
 * picture and in what order.
 *
 * HEADER (66 bytes): u8 magic 0x56, u8 version 1,
 *   u8 faceLayer, u8 rowsLayer, u8 bandLayer, u8 scrimOn,
 *   u8 playing, u8 playTouch, u8 volume, u8 seek,
 *   u8 batteryKnown, u8 batteryPct, u8 charging, u8 flashTicks,
 *   u8 fg[3], bg[3], ac[3],
 *   u8 washAlpha, rimAlpha, groundAlpha, accentAlpha, inkAlpha,
 *   u8 rimWeight, u16 rimRadius, u16 discRadius, i16 cx, i16 cy,
 *   i16 pipX, i16 pipY, u16 pipW, u16 pipH, u8 pip[4],
 *   u16 spriteId, i16 spriteX, i16 spriteY, u16 spriteW, u16 spriteH,
 *   u16 spriteAngle, u8 spriteFlags, u8 spriteDither, u8 spriteAlpha,
 *   u8 lineCount, u8 textCount.
 * Then LINE[lineCount], then TEXT[textCount].
 *   LINE  i16 x0, y0, x1, y1; u8 r, g, b, a
 *   TEXT  u8 nameLen, faceFont, faceFlags, u16 faceWeight, u8 faceFallback,
 *         u8 faceNameLen, u16 blobLen, u16 covCount, u16 runCount, u8 align
 *         name[nameLen], faceName[faceNameLen], blob[blobLen], COV[covCount],
 *         RUN[runCount]
 *   COV   i16 x, y; u16 w, h, stride, n; u8 r, g, b, a; u8 cov[n]
 *   RUN   i16 x, y; u8 font, size; u16 colour; i16 angle;
 *         u8 align; u16 blobAt; u8 n
 */
export const PLAYING_MAGIC: u8 = 0x56;
export const PLAYING_VERSION: u8 = 1;
export const PLAYING_HEADER: i32 = 66;
export const LINE_FIXED: i32 = 12;
export const TEXT_FIXED: i32 = 14;
export const COV_FIXED: i32 = 16;
export const RUN_FIXED: i32 = 14;
export const MAX_LINES: i32 = 16;
export const MAX_TEXTS: i32 = 8;

const O_FACE_LAYER: i32 = 2;
const O_ROWS_LAYER: i32 = 3;
const O_BAND_LAYER: i32 = 4;
const O_SCRIM: i32 = 5;
const O_PLAYING: i32 = 6;
const O_PLAY_TOUCH: i32 = 7;
const O_VOLUME: i32 = 8;
const O_SEEK: i32 = 9;
const O_BATTERY_KNOWN: i32 = 10;
const O_BATTERY_PCT: i32 = 11;
const O_CHARGING: i32 = 12;
const O_FLASH: i32 = 13;
const O_FG: i32 = 14;
const O_BG: i32 = 17;
const O_AC: i32 = 20;
const O_WASH_A: i32 = 23;
const O_RIM_A: i32 = 24;
const O_GROUND_A: i32 = 25;
const O_ACCENT_A: i32 = 26;
const O_INK_A: i32 = 27;
const O_RIM_W: i32 = 28;
const O_RIM_R: i32 = 29;
const O_DISC_R: i32 = 31;
const O_CX: i32 = 33;
const O_CY: i32 = 35;
const O_PIP_X: i32 = 37;
const O_PIP_Y: i32 = 39;
const O_PIP_W: i32 = 41;
const O_PIP_H: i32 = 43;
const O_PIP: i32 = 45;
const O_SPRITE_ID: i32 = 49;
const O_SPRITE_X: i32 = 51;
const O_SPRITE_Y: i32 = 53;
const O_SPRITE_W: i32 = 55;
const O_SPRITE_H: i32 = 57;
const O_SPRITE_ANGLE: i32 = 59;
const O_SPRITE_FLAGS: i32 = 61;
const O_SPRITE_DITHER: i32 = 62;
const O_SPRITE_ALPHA: i32 = 63;
const O_LINES: i32 = 64;
const O_TEXTS: i32 = 65;

/* One reusable fact record. No draw allocates: parse() keeps line/text offsets
 * in fixed arrays and the page overwrites this same object. */
export class PlayingRecord {
  faceLayer: u8 = 0;
  rowsLayer: u8 = 0;
  bandLayer: u8 = 0;
  scrimOn: u8 = 0;
  playing: u8 = 0;
  playTouch: u8 = 0;
  volume: u8 = 0;
  seek: u8 = 0;
  batteryKnown: u8 = 0;
  batteryPct: u8 = 0;
  charging: u8 = 0;
  flashTicks: u8 = 0;
  fgR: u8 = 0; fgG: u8 = 0; fgB: u8 = 0;
  bgR: u8 = 0; bgG: u8 = 0; bgB: u8 = 0;
  acR: u8 = 0; acG: u8 = 0; acB: u8 = 0;
  washAlpha: u8 = 0;
  rimAlpha: u8 = 0;
  groundAlpha: u8 = 0;
  accentAlpha: u8 = 0;
  inkAlpha: u8 = 0;
  rimWeight: u8 = 0;
  rimRadius: i32 = 0;
  discRadius: i32 = 0;
  cx: i32 = 0;
  cy: i32 = 0;
  pipX: i32 = 0;
  pipY: i32 = 0;
  pipW: i32 = 0;
  pipH: i32 = 0;
  pipR: u8 = 0; pipG: u8 = 0; pipB: u8 = 0; pipA: u8 = 0;
  spriteId: i32 = 0;
  spriteX: i32 = 0;
  spriteY: i32 = 0;
  spriteW: i32 = 0;
  spriteH: i32 = 0;
  spriteAngle: i32 = 0;
  spriteFlags: i32 = 0;
  spriteDither: i32 = 0;
  spriteAlpha: i32 = 0;
  /* one line fact */
  x0: i32 = 0; y0: i32 = 0; x1: i32 = 0; y1: i32 = 0;
  r: u8 = 0; g: u8 = 0; b: u8 = 0; a: u8 = 0;
  /* one named string and its intents */
  textAt: i32 = 0;
  nameAt: i32 = 0;
  nameLen: i32 = 0;
  faceFont: u8 = 0;
  faceFlags: u8 = 0;
  faceWeight: u16 = 0;
  faceFallback: u8 = 0;
  faceNameAt: i32 = 0;
  faceNameLen: i32 = 0;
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

export class PlayingInput {
  bytes: Uint8Array = new Uint8Array(0);
  readonly lineAt: Int32Array = new Int32Array(MAX_LINES);
  readonly textAt: Int32Array = new Int32Array(MAX_TEXTS);
  lines: i32 = 0;
  texts: i32 = 0;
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
   * shape. A malformed layout is a refusal, never a guess at another field. */
  parse(b: Uint8Array, len: i32): bool {
    this.bytes = b;
    this.limit = len;
    this.bad = false;
    this.lines = 0;
    this.texts = 0;
    if (len < PLAYING_HEADER || this.u8at(b, 0) != <i32>PLAYING_MAGIC ||
        this.u8at(b, 1) != <i32>PLAYING_VERSION) return false;
    this.lines = this.u8at(b, O_LINES);
    this.texts = this.u8at(b, O_TEXTS);
    if (this.bad || this.lines <= 0 || this.lines > MAX_LINES ||
        this.texts <= 0 || this.texts > MAX_TEXTS) return false;
    let at: i32 = PLAYING_HEADER;
    for (let i: i32 = 0; i < this.lines; i++) {
      if (at + LINE_FIXED > len) { this.bad = true; return false; }
      this.lineAt[i] = at;
      at += LINE_FIXED;
    }
    for (let i: i32 = 0; i < this.texts; i++) {
      if (at >= len) { this.bad = true; return false; }
      this.textAt[i] = at;
      at = this.skipText(at);
      if (this.bad) return false;
    }
    if (at != len || this.bad) return false;
    return true;
  }

  private skipText(at: i32): i32 {
    if (at < 0 || at + TEXT_FIXED > this.limit) { this.bad = true; return at; }
    const b: Uint8Array = this.bytes;
    const nameLen: i32 = this.u8at(b, at);
    const faceNameLen: i32 = this.u8at(b, at + 6);
    const blobLen: i32 = this.u16at(b, at + 7);
    const covCount: i32 = this.u16at(b, at + 9);
    const runCount: i32 = this.u16at(b, at + 11);
    if (nameLen <= 0 || faceNameLen <= 0 || blobLen <= 0 ||
        covCount <= 0 || runCount <= 0) { this.bad = true; return at; }
    let p: i32 = at + TEXT_FIXED + nameLen + faceNameLen + blobLen;
    if (p > this.limit) { this.bad = true; return at; }
    for (let i: i32 = 0; i < covCount; i++) {
      if (p + COV_FIXED > this.limit) { this.bad = true; return at; }
      p += COV_FIXED + this.u16at(b, p + 10);
    }
    p += runCount * RUN_FIXED;
    if (p > this.limit) { this.bad = true; return at; }
    return p;
  }

  header(out: PlayingRecord): void {
    const b: Uint8Array = this.bytes;
    out.faceLayer = <u8>this.u8at(b, O_FACE_LAYER);
    out.rowsLayer = <u8>this.u8at(b, O_ROWS_LAYER);
    out.bandLayer = <u8>this.u8at(b, O_BAND_LAYER);
    out.scrimOn = <u8>this.u8at(b, O_SCRIM);
    out.playing = <u8>this.u8at(b, O_PLAYING);
    out.playTouch = <u8>this.u8at(b, O_PLAY_TOUCH);
    out.volume = <u8>this.u8at(b, O_VOLUME);
    out.seek = <u8>this.u8at(b, O_SEEK);
    out.batteryKnown = <u8>this.u8at(b, O_BATTERY_KNOWN);
    out.batteryPct = <u8>this.u8at(b, O_BATTERY_PCT);
    out.charging = <u8>this.u8at(b, O_CHARGING);
    out.flashTicks = <u8>this.u8at(b, O_FLASH);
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
    out.rimAlpha = <u8>this.u8at(b, O_RIM_A);
    out.groundAlpha = <u8>this.u8at(b, O_GROUND_A);
    out.accentAlpha = <u8>this.u8at(b, O_ACCENT_A);
    out.inkAlpha = <u8>this.u8at(b, O_INK_A);
    out.rimWeight = <u8>this.u8at(b, O_RIM_W);
    out.rimRadius = this.u16at(b, O_RIM_R);
    out.discRadius = this.u16at(b, O_DISC_R);
    out.cx = this.i16at(b, O_CX);
    out.cy = this.i16at(b, O_CY);
    out.pipX = this.i16at(b, O_PIP_X);
    out.pipY = this.i16at(b, O_PIP_Y);
    out.pipW = this.u16at(b, O_PIP_W);
    out.pipH = this.u16at(b, O_PIP_H);
    out.pipR = <u8>this.u8at(b, O_PIP);
    out.pipG = <u8>this.u8at(b, O_PIP + 1);
    out.pipB = <u8>this.u8at(b, O_PIP + 2);
    out.pipA = <u8>this.u8at(b, O_PIP + 3);
    out.spriteId = this.u16at(b, O_SPRITE_ID);
    out.spriteX = this.i16at(b, O_SPRITE_X);
    out.spriteY = this.i16at(b, O_SPRITE_Y);
    out.spriteW = this.u16at(b, O_SPRITE_W);
    out.spriteH = this.u16at(b, O_SPRITE_H);
    out.spriteAngle = this.u16at(b, O_SPRITE_ANGLE);
    out.spriteFlags = this.u8at(b, O_SPRITE_FLAGS);
    out.spriteDither = this.u8at(b, O_SPRITE_DITHER);
    out.spriteAlpha = this.u8at(b, O_SPRITE_ALPHA);
  }

  line(at: i32, out: PlayingRecord): void {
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

  text(at: i32, out: PlayingRecord): void {
    const b: Uint8Array = this.bytes;
    out.textAt = at;
    out.nameLen = this.u8at(b, at);
    out.faceFont = <u8>this.u8at(b, at + 1);
    out.faceFlags = <u8>this.u8at(b, at + 2);
    out.faceWeight = <u16>this.u16at(b, at + 3);
    out.faceFallback = <u8>this.u8at(b, at + 5);
    out.faceNameLen = this.u8at(b, at + 6);
    out.blobLen = this.u16at(b, at + 7);
    out.covCount = this.u16at(b, at + 9);
    out.runCount = this.u16at(b, at + 11);
    out.align = <u8>this.u8at(b, at + 13);
    out.nameAt = at + TEXT_FIXED;
    out.faceNameAt = out.nameAt + out.nameLen;
    out.blobAt = out.faceNameAt + out.faceNameLen;
    out.covAt = out.blobAt + out.blobLen;
    out.runsAt = out.covAt;
    for (let i: i32 = 0; i < out.covCount; i++) {
      out.runsAt += COV_FIXED + this.u16at(b, out.runsAt + 10);
    }
  }

  coverage(index: i32, out: PlayingRecord): void {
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

  run(index: i32, out: PlayingRecord): void {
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
