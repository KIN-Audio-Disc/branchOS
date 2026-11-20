/* screens/home/state.ts — the PACKED PAGE FACTS in, typed facts out.
 *
 * The native fixture driver (tests/test_as_home.c) generates the deterministic
 * RGB222 cover, binds it with lk_cover_bind, fixes the registry tokens, the two
 * menu gates, home_sel, the logical tick and a NON-ZERO ring_shadow, drives the
 * REAL C page lk_home_draw and INTERPRETS its closed wire segments into the
 * facts below: the wash channels and alpha, the six wedge facts (centre,
 * radius, weight, panel-BAM a0/a1 and exact ink), the six separator-spoke arc
 * facts, the medallion rim/ground disc and its sprite (resource id and box,
 * angle, flags, dither, alpha), the hub text fact and one NAMED BLOB per shadowed
 * sector label with every coverage row — including the rows the ring_shadow
 * bytes move — once-per-segment face and run intent.
 *
 * It packs NO RGB444 payload, opcode, frame header, CRC, segment boundary or
 * payload range. The art stays in the caller's resource store; the page only
 * names its id in the sprite fact. parse() validates the layout and hands out
 * offsets; page.ts decides which verbs express the picture and in what order.
 *
 * HEADER (16 bytes): u8 magic 0x57, u8 version 1,
 *   u8 menuLayer, u8 menuPolar, u8 hub, u8 ringOn,
 *   u8 wedgeCount, u8 spokeCount, u8 textCount, u8 wash[4], u8 reserved[3].
 * Then WEDGE[wedgeCount], SPOKE[spokeCount], RIM, SPRITE, TEXT[textCount].
 *   WEDGE/SPOKE  i16 cx, i16 cy, u16 r, u8 weight, u8 r,g,b,a, u16 a0, u16 a1
 *   RIM          i16 cx, i16 cy, u16 r, u8 r,g,b,a
 *   SPRITE       u16 id, i16 x,y, u16 w,h, u16 angle, u8 flags,dither,alpha, pad
 *   TEXT         u8 nameLen, faceFont, faceFlags, u16 faceWeight, u8 fallback,
 *                u8 faceNameLen, u16 blobLen, u16 covCount, u16 runCount, u8 align
 *                name[nameLen], faceName[faceNameLen], blob[blobLen], COV[], RUN[]
 *   COV          i16 x,y; u16 w,h,stride,n; u8 r,g,b,a; u8 cov[n]
 *   RUN          i16 x,y; u8 font,size; u16 colour; i16 angle;
 *                u8 align; u16 blobAt; u8 n
 *
 * The hub record is PRESENT but empty when a cover is bound: C gates
 * home_hub_label off in that case, so zero coverage rows and zero intents are
 * the faithful facts, not an omission from the stream.
 */
export const HOME_MAGIC: u8 = 0x57;
export const HOME_VERSION: u8 = 1;
export const HOME_HEADER: i32 = 16;
export const WEDGE_FIXED: i32 = 15;
export const SPOKE_FIXED: i32 = 15;
export const RIM_FIXED: i32 = 10;
export const SPRITE_FIXED: i32 = 16;
export const TEXT_FIXED: i32 = 14;
export const COV_FIXED: i32 = 16;
export const RUN_FIXED: i32 = 14;
export const MAX_WEDGES: i32 = 8;
export const MAX_SPOKES: i32 = 8;
export const MAX_TEXTS: i32 = 8;

const O_MENU_LAYER: i32 = 2;
const O_MENU_POLAR: i32 = 3;
const O_HUB: i32 = 4;
const O_RING: i32 = 5;
const O_WEDGES: i32 = 6;
const O_SPOKES: i32 = 7;
const O_TEXTS: i32 = 8;
const O_WASH: i32 = 9;

/* One reusable fact record. No draw allocates: parse() keeps wedge/spoke/text
 * offsets in fixed arrays and the page overwrites this same object. */
export class HomeRecord {
  menuLayer: u8 = 0;
  menuPolar: u8 = 0;
  hub: u8 = 0;
  ringOn: u8 = 0;
  washR: u8 = 0; washG: u8 = 0; washB: u8 = 0; washA: u8 = 0;
  /* one arc fact: a wedge, a separator, or the medallion rim/ground */
  cx: i32 = 0; cy: i32 = 0; r: i32 = 0; weight: i32 = 0;
  inkR: u8 = 0; inkG: u8 = 0; inkB: u8 = 0; inkA: u8 = 0;
  a0: i32 = 0; a1: i32 = 0;
  spriteId: i32 = 0;
  spriteX: i32 = 0; spriteY: i32 = 0;
  spriteW: i32 = 0; spriteH: i32 = 0; spriteAngle: i32 = 0;
  spriteFlags: i32 = 0; spriteDither: i32 = 0; spriteAlpha: i32 = 0;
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
  covR: u8 = 0; covG: u8 = 0; covB: u8 = 0; covA: u8 = 0;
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

export class HomeInput {
  bytes: Uint8Array = new Uint8Array(0);
  readonly wedgeAt: Int32Array = new Int32Array(MAX_WEDGES);
  readonly spokeAt: Int32Array = new Int32Array(MAX_SPOKES);
  readonly textAt: Int32Array = new Int32Array(MAX_TEXTS);
  wedges: i32 = 0;
  spokes: i32 = 0;
  texts: i32 = 0;
  rimAt: i32 = 0;
  spriteAt: i32 = 0;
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
    this.wedges = 0;
    this.spokes = 0;
    this.texts = 0;
    if (len < HOME_HEADER + WEDGE_FIXED + SPOKE_FIXED + RIM_FIXED +
        SPRITE_FIXED || this.u8at(b, 0) != <i32>HOME_MAGIC ||
        this.u8at(b, 1) != <i32>HOME_VERSION) return false;
    this.wedges = this.u8at(b, O_WEDGES);
    this.spokes = this.u8at(b, O_SPOKES);
    this.texts = this.u8at(b, O_TEXTS);
    if (this.bad || this.wedges <= 0 || this.wedges > MAX_WEDGES ||
        this.spokes <= 0 || this.spokes > MAX_SPOKES ||
        this.texts <= 0 || this.texts > MAX_TEXTS) return false;
    let at: i32 = HOME_HEADER;
    for (let i: i32 = 0; i < this.wedges; i++) {
      if (at + WEDGE_FIXED > len) { this.bad = true; return false; }
      this.wedgeAt[i] = at;
      at += WEDGE_FIXED;
    }
    for (let i: i32 = 0; i < this.spokes; i++) {
      if (at + SPOKE_FIXED > len) { this.bad = true; return false; }
      this.spokeAt[i] = at;
      at += SPOKE_FIXED;
    }
    if (at + RIM_FIXED + SPRITE_FIXED > len) { this.bad = true; return false; }
    this.rimAt = at;
    at += RIM_FIXED;
    this.spriteAt = at;
    at += SPRITE_FIXED;
    for (let i: i32 = 0; i < this.texts; i++) {
      if (at >= len) { this.bad = true; return false; }
      this.textAt[i] = at;
      at = this.skipText(at, i == 0);
      if (this.bad) return false;
    }
    if (at != len || this.bad) return false;
    return true;
  }

  /* The hub record is the one allowed to be empty: C draws no hub line while
   * a cover is bound, and that gate is a fact too. */
  private skipText(at: i32, isHub: i32): i32 {
    if (at < 0 || at + TEXT_FIXED > this.limit) { this.bad = true; return at; }
    const b: Uint8Array = this.bytes;
    const nameLen: i32 = this.u8at(b, at);
    const faceNameLen: i32 = this.u8at(b, at + 6);
    const blobLen: i32 = this.u16at(b, at + 7);
    const covCount: i32 = this.u16at(b, at + 9);
    const runCount: i32 = this.u16at(b, at + 11);
    if (nameLen <= 0 || faceNameLen < 0 || blobLen < 0 ||
        covCount < 0 || runCount < 0) { this.bad = true; return at; }
    if (isHub == 0 && (faceNameLen <= 0 || blobLen <= 0 ||
                      covCount <= 0 || runCount <= 0)) {
      this.bad = true; return at;
    }
    if (isHub != 0 && (faceNameLen | blobLen | covCount | runCount) != 0) {
      this.bad = true; return at;
    }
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

  header(out: HomeRecord): void {
    const b: Uint8Array = this.bytes;
    out.menuLayer = <u8>this.u8at(b, O_MENU_LAYER);
    out.menuPolar = <u8>this.u8at(b, O_MENU_POLAR);
    out.hub = <u8>this.u8at(b, O_HUB);
    out.ringOn = <u8>this.u8at(b, O_RING);
    out.washR = <u8>this.u8at(b, O_WASH);
    out.washG = <u8>this.u8at(b, O_WASH + 1);
    out.washB = <u8>this.u8at(b, O_WASH + 2);
    out.washA = <u8>this.u8at(b, O_WASH + 3);
  }

  private arc(at: i32, out: HomeRecord): void {
    const b: Uint8Array = this.bytes;
    out.cx = this.i16at(b, at);
    out.cy = this.i16at(b, at + 2);
    out.r = this.u16at(b, at + 4);
    out.weight = this.u8at(b, at + 6);
    out.inkR = <u8>this.u8at(b, at + 7);
    out.inkG = <u8>this.u8at(b, at + 8);
    out.inkB = <u8>this.u8at(b, at + 9);
    out.inkA = <u8>this.u8at(b, at + 10);
    out.a0 = this.u16at(b, at + 11);
    out.a1 = this.u16at(b, at + 13);
  }

  wedge(index: i32, out: HomeRecord): void {
    this.arc(this.wedgeAt[index], out);
  }

  spoke(index: i32, out: HomeRecord): void {
    this.arc(this.spokeAt[index], out);
  }

  rim(out: HomeRecord): void {
    const at: i32 = this.rimAt;
    const b: Uint8Array = this.bytes;
    out.cx = this.i16at(b, at);
    out.cy = this.i16at(b, at + 2);
    out.r = this.u16at(b, at + 4);
    out.inkR = <u8>this.u8at(b, at + 6);
    out.inkG = <u8>this.u8at(b, at + 7);
    out.inkB = <u8>this.u8at(b, at + 8);
    out.inkA = <u8>this.u8at(b, at + 9);
  }

  sprite(out: HomeRecord): void {
    const at: i32 = this.spriteAt;
    const b: Uint8Array = this.bytes;
    out.spriteId = this.u16at(b, at);
    out.spriteX = this.i16at(b, at + 2);
    out.spriteY = this.i16at(b, at + 4);
    out.spriteW = this.u16at(b, at + 6);
    out.spriteH = this.u16at(b, at + 8);
    out.spriteAngle = this.u16at(b, at + 10);
    out.spriteFlags = this.u8at(b, at + 12);
    out.spriteDither = this.u8at(b, at + 13);
    out.spriteAlpha = this.u8at(b, at + 14);
  }

  text(at: i32, out: HomeRecord): void {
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

  coverage(index: i32, out: HomeRecord): void {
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

  run(index: i32, out: HomeRecord): void {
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
