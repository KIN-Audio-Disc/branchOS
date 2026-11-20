/* screens/browse/state.ts — the PACKED PAGE FACTS in, typed facts out.
 *
 * The native driver (tests/test_as_browse.c) mounts the pinned catalog pack
 * exactly as test_pack_bind.c does, binds the same font face and atlas, fixes
 * the registry tokens and both menu gates, sets browse cursor/filter, leaves
 * layers[3] and the touch scrim at zero, drives the REAL C page
 * lk_browse_page_draw through lk_sketch_capture_set and INTERPRETS its closed
 * segments into the facts below: tokens and pen alphas, the five side-cover
 * distances' geometry boxes and exact image flags/dither/alpha (cover and
 * floor reflection), the dim shadow ellipse, the medallion's committed id and
 * footprint, the centre reflected foot, plus any placeholder/outline rects
 * and caption coverage/face/run facts. No RGB444 payload, opcode, frame
 * header, CRC or segment boundary crosses into AS: art stays in the caller's
 * store and the page only names its id.
 *
 * HEADER (40 bytes): u8 magic 0x58, version 1, menuLayer, menuPolar, mounted,
 *   filter, sideImages, medallionEmit, sprites, rects, texts, ellipseOn,
 *   i32 cursor, i32 count, fg[3], bg[3], ac[3], u8 washAlpha, dimAlpha,
 *   accentAlpha, groundAlpha, reserved[7].
 * Then SIDE IMAGE[sideImages], ELLIPSE (when ellipseOn), SPRITE[sprites],
 *   MED REFLECT image, RECT[rects], TEXT[texts].
 *   IMAGE     u16 id; i16 x,y; u16 w,h; u8 flags,dither,alpha,pad          (14)
 *   ELLIPSE   i16 cx,cy; u16 rx,ry; u8 r,g,b,a                            (12)
 *   SPRITE    u16 id; i16 x,y; u16 w,h,angle; u8 flags,dither,alpha,emit (17)
 *   RECT      u8 kind; i16 x,y; u16 w,h; u8 weight; u8 r,g,b,a          (14)
 *   TEXT      u8 nameLen, faceFont, faceFlags, u16 faceWeight, fallback,
 *             u8 faceNameLen, u16 blobLen, covCount, runCount, align      (14)
 *             name[nameLen], faceName[faceNameLen], blob[blobLen], COV[], RUN[]
 *   COV       i16 x,y; u16 w,h,stride,n; u8 r,g,b,a; u8 cov[n]          (16)
 *   RUN       i16 x,y; u8 font,size; u16 colour; i16 angle;
 *             u8 align; u16 blobAt; u8 n                                 (14)
 *
 * parse() validates every field and blob before a verb is emitted. One
 * reusable record and fixed offset arrays mean no draw allocates.
 */
export const BROWSE_MAGIC: u8 = 0x58;
export const BROWSE_VERSION: u8 = 1;
export const BROWSE_HEADER: i32 = 40;
export const IMAGE_FIXED: i32 = 14;
export const ELLIPSE_FIXED: i32 = 12;
export const SPRITE_FIXED: i32 = 17;
export const RECT_FIXED: i32 = 14;
export const TEXT_FIXED: i32 = 14;
export const COV_FIXED: i32 = 16;
export const RUN_FIXED: i32 = 14;
export const MAX_SIDE_IMAGES: i32 = 32;
export const MAX_SPRITES: i32 = 4;
export const MAX_RECTS: i32 = 16;
export const MAX_TEXTS: i32 = 8;

const O_MENU_LAYER: i32 = 2;
const O_MENU_POLAR: i32 = 3;
const O_MOUNTED: i32 = 4;
const O_FILTER: i32 = 5;
const O_SIDE_IMAGES: i32 = 6;
const O_MEDALLION_EMIT: i32 = 7;
const O_SPRITES: i32 = 8;
const O_RECTS: i32 = 9;
const O_TEXTS: i32 = 10;
const O_ELLIPSE: i32 = 11;
const O_CURSOR: i32 = 12;
const O_COUNT: i32 = 16;
const O_FG: i32 = 20;
const O_BG: i32 = 23;
const O_AC: i32 = 26;
const O_WASH_A: i32 = 29;
const O_DIM_A: i32 = 30;
const O_ACCENT_A: i32 = 31;
const O_GROUND_A: i32 = 32;

/* One fact record; the page overwrites it between draws. */
export class BrowseRecord {
  menuLayer: u8 = 0;
  menuPolar: u8 = 0;
  mounted: u8 = 0;
  filter: u8 = 0;
  cursor: i32 = 0;
  count: i32 = 0;
  fgR: u8 = 0; fgG: u8 = 0; fgB: u8 = 0;
  bgR: u8 = 0; bgG: u8 = 0; bgB: u8 = 0;
  acR: u8 = 0; acG: u8 = 0; acB: u8 = 0;
  washAlpha: u8 = 0; dimAlpha: u8 = 0;
  accentAlpha: u8 = 0; groundAlpha: u8 = 0;
  /* one scaled image (a side tile, its reflection, or the medallion foot) */
  imgRes: i32 = 0;
  imgX: i32 = 0; imgY: i32 = 0;
  imgW: i32 = 0; imgH: i32 = 0;
  imgFlags: i32 = 0; imgDither: i32 = 0; imgAlpha: i32 = 0;
  /* the dim ground ellipse under the centre */
  cx: i32 = 0; cy: i32 = 0; rx: i32 = 0; ry: i32 = 0;
  /* the medallion's committed sprite fact */
  spriteId: i32 = 0;
  spriteX: i32 = 0; spriteY: i32 = 0;
  spriteW: i32 = 0; spriteH: i32 = 0; spriteAngle: i32 = 0;
  spriteFlags: i32 = 0; spriteDither: i32 = 0; spriteAlpha: i32 = 0;
  spriteEmit: i32 = 0;
  /* one placeholder / selection-outline / ground rect */
  rectKind: i32 = 0;
  rectX: i32 = 0; rectY: i32 = 0; rectW: i32 = 0; rectH: i32 = 0;
  rectWeight: i32 = 0;
  /* one named caption and its intents */
  textAt: i32 = 0;
  nameAt: i32 = 0; nameLen: i32 = 0;
  faceFont: u8 = 0; faceFlags: u8 = 0; faceWeight: u16 = 0;
  faceFallback: u8 = 0; faceNameAt: i32 = 0; faceNameLen: i32 = 0;
  align: u8 = 0;
  blobAt: i32 = 0; blobLen: i32 = 0;
  covAt: i32 = 0; covCount: i32 = 0;
  runsAt: i32 = 0; runCount: i32 = 0;
  /* one coverage row, then one run intent */
  x: i32 = 0; y: i32 = 0; w: i32 = 0; h: i32 = 0; stride: i32 = 0;
  n: i32 = 0;
  covR: u8 = 0; covG: u8 = 0; covB: u8 = 0; covA: u8 = 0;
  covBlobAt: i32 = 0;
  font: u8 = 0; size: u8 = 0; colour: u16 = 0; angle: i32 = 0;
  runAlign: u8 = 0; runBlobAt: i32 = 0; runN: i32 = 0;
}

export class BrowseInput {
  bytes: Uint8Array = new Uint8Array(0);
  readonly sideAt: Int32Array = new Int32Array(MAX_SIDE_IMAGES);
  readonly spriteAt: Int32Array = new Int32Array(MAX_SPRITES);
  readonly rectAt: Int32Array = new Int32Array(MAX_RECTS);
  readonly textAt: Int32Array = new Int32Array(MAX_TEXTS);
  sideImages: i32 = 0;
  ellipseOn: i32 = 0;
  sprites: i32 = 0;
  rects: i32 = 0;
  texts: i32 = 0;
  ellipseAt: i32 = 0;
  medReflectAt: i32 = 0;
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

  private i32at(b: Uint8Array, at: i32): i32 {
    return <i32>(<u32>this.u16at(b, at) | ((<u32>this.u16at(b, at + 2)) << 16));
  }

  parse(b: Uint8Array, len: i32): bool {
    this.bytes = b;
    this.limit = len;
    this.bad = false;
    this.sideImages = 0;
    this.ellipseOn = 0;
    this.sprites = 0;
    this.rects = 0;
    this.texts = 0;
    if (len < BROWSE_HEADER + IMAGE_FIXED || this.u8at(b, 0) != <i32>BROWSE_MAGIC ||
        this.u8at(b, 1) != <i32>BROWSE_VERSION) return false;
    this.sideImages = this.u8at(b, O_SIDE_IMAGES);
    this.ellipseOn = this.u8at(b, O_ELLIPSE);
    this.sprites = this.u8at(b, O_SPRITES);
    this.rects = this.u8at(b, O_RECTS);
    this.texts = this.u8at(b, O_TEXTS);
    if (this.bad || this.sideImages <= 0 || this.sideImages > MAX_SIDE_IMAGES ||
        this.sprites < 0 || this.sprites > MAX_SPRITES ||
        this.rects < 0 || this.rects > MAX_RECTS ||
        this.texts < 0 || this.texts > MAX_TEXTS) return false;
    let at: i32 = BROWSE_HEADER;
    for (let i: i32 = 0; i < this.sideImages; i++) {
      if (at + IMAGE_FIXED > len) { this.bad = true; return false; }
      this.sideAt[i] = at;
      at += IMAGE_FIXED;
    }
    if (this.ellipseOn != 0) {
      if (at + ELLIPSE_FIXED > len) { this.bad = true; return false; }
      this.ellipseAt = at;
      at += ELLIPSE_FIXED;
    }
    for (let i: i32 = 0; i < this.sprites; i++) {
      if (at + SPRITE_FIXED > len) { this.bad = true; return false; }
      this.spriteAt[i] = at;
      at += SPRITE_FIXED;
    }
    if (at + IMAGE_FIXED > len) { this.bad = true; return false; }
    this.medReflectAt = at;
    at += IMAGE_FIXED;
    for (let i: i32 = 0; i < this.rects; i++) {
      if (at + RECT_FIXED > len) { this.bad = true; return false; }
      this.rectAt[i] = at;
      at += RECT_FIXED;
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

  header(out: BrowseRecord): void {
    const b: Uint8Array = this.bytes;
    out.menuLayer = <u8>this.u8at(b, O_MENU_LAYER);
    out.menuPolar = <u8>this.u8at(b, O_MENU_POLAR);
    out.mounted = <u8>this.u8at(b, O_MOUNTED);
    out.filter = <u8>this.u8at(b, O_FILTER);
    out.cursor = this.i32at(b, O_CURSOR);
    out.count = this.i32at(b, O_COUNT);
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
    out.dimAlpha = <u8>this.u8at(b, O_DIM_A);
    out.accentAlpha = <u8>this.u8at(b, O_ACCENT_A);
    out.groundAlpha = <u8>this.u8at(b, O_GROUND_A);
  }

  private image(at: i32, out: BrowseRecord): void {
    const b: Uint8Array = this.bytes;
    out.imgRes = this.u16at(b, at);
    out.imgX = this.i16at(b, at + 2);
    out.imgY = this.i16at(b, at + 4);
    out.imgW = this.u16at(b, at + 6);
    out.imgH = this.u16at(b, at + 8);
    out.imgFlags = this.u8at(b, at + 10);
    out.imgDither = this.u8at(b, at + 11);
    out.imgAlpha = this.u8at(b, at + 12);
  }

  side(index: i32, out: BrowseRecord): void { this.image(this.sideAt[index], out); }
  medReflect(out: BrowseRecord): void { this.image(this.medReflectAt, out); }

  ellipse(out: BrowseRecord): void {
    const b: Uint8Array = this.bytes;
    const at: i32 = this.ellipseAt;
    out.cx = this.i16at(b, at);
    out.cy = this.i16at(b, at + 2);
    out.rx = this.u16at(b, at + 4);
    out.ry = this.u16at(b, at + 6);
  }

  sprite(index: i32, out: BrowseRecord): void {
    const b: Uint8Array = this.bytes;
    const at: i32 = this.spriteAt[index];
    out.spriteId = this.u16at(b, at);
    out.spriteX = this.i16at(b, at + 2);
    out.spriteY = this.i16at(b, at + 4);
    out.spriteW = this.u16at(b, at + 6);
    out.spriteH = this.u16at(b, at + 8);
    out.spriteAngle = this.u16at(b, at + 10);
    out.spriteFlags = this.u8at(b, at + 12);
    out.spriteDither = this.u8at(b, at + 13);
    out.spriteAlpha = this.u8at(b, at + 14);
    out.spriteEmit = this.u8at(b, at + 15);
  }

  rect(index: i32, out: BrowseRecord): void {
    const b: Uint8Array = this.bytes;
    const at: i32 = this.rectAt[index];
    out.rectKind = this.u8at(b, at);
    out.rectX = this.i16at(b, at + 1);
    out.rectY = this.i16at(b, at + 3);
    out.rectW = this.u16at(b, at + 5);
    out.rectH = this.u16at(b, at + 7);
    out.rectWeight = this.u8at(b, at + 9);
    out.covR = <u8>this.u8at(b, at + 10);
    out.covG = <u8>this.u8at(b, at + 11);
    out.covB = <u8>this.u8at(b, at + 12);
    out.covA = <u8>this.u8at(b, at + 13);
  }

  text(index: i32, out: BrowseRecord): void {
    const at: i32 = this.textAt[index];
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

  coverage(index: i32, out: BrowseRecord): void {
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
    out.covR = <u8>this.u8at(b, at + 12);
    out.covG = <u8>this.u8at(b, at + 13);
    out.covB = <u8>this.u8at(b, at + 14);
    out.covA = <u8>this.u8at(b, at + 15);
    out.covBlobAt = at + COV_FIXED;
  }

  run(index: i32, out: BrowseRecord): void {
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
