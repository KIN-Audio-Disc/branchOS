/* graphics.ts — the AssemblyScript operations layer.
 *
 * THE p5 SHAPE OF THE API, not a second renderer. Graphics owns a `states`
 * record with the fields p5 puts on p5.Renderer (fillColor/strokeColor/
 * fillSet/strokeSet/strokeWeight/rectMode/ellipseMode/imageMode/textFont/
 * textSize/textAlign/tint plus the leafOS text slot and colour mode), and
 * exposes p5's setter names as methods. AssemblyScript cannot declare a field
 * and a method with one name, so the record is the `states` member exactly as
 * it is in p5 (`renderer.states`), not a flattened duplicate.
 *
 * One fixed-depth diff stack mirrors p5.Renderer.push/pop and States.takeDiff:
 * a key is marked before its first change in a scope, its previous value is
 * saved, and pop re-applies everything the scope changed. No draw call allocates
 * and there is no DOM anywhere.
 *
 * MODES are resolved here, before emission, with the same four cases as
 * external/references/p5js v2.4.0 src/core/helpers.js modeAdjust. p5 returns
 * x.5 for an odd CENTER dimension; the wire's x is i16, so this integer port
 * truncates toward zero (the C cast of p5's value) and states that rule in
 * docs/GRAPHICS_API.md. Geometry never reaches gyrfalcon unresolved.
 *
 * PEN TRIPLES: fill()/stroke() append the enable (0x47/0x49, whose colour is
 * the lossy RGB565 word), then pen_rgb888 (0x53, exact 8-bit channels) and
 * pen_alpha (0x50) — the same three ops, in the same order, the C pen kit
 * emits. A fill-driven rect is pen_rect (0x51), not fill_rect: the C page's
 * lk_fill + lk_box pair and this API produce the same bytes.
 */
import { OpWriter, Color, rgb565, PEN_FILL, PEN_STROKE } from "./wire";
import {
  U8, U32, I32, BAM16, Colour565, EmPx, Slot,
  RectMode, EllipseMode, ImageMode, AlignMode, ColourMode, FontId,
  u8Wrap, u32Wrap, i32FromU8, i32FromU32
} from "./types";

/* p5's modes are strings on the reference; these are the wire-local enum. The
 * order matches modeAdjust's if-chain so a mode number is never guessed. */
export const CORNER: RectMode = 0;
export const CORNERS: RectMode = 1;
export const RADIUS: RectMode = 2;
export const CENTER: EllipseMode = 3;

export const LEFT: AlignMode = 0;
export const CENTRE: AlignMode = 1;
export const RIGHT: AlignMode = 2;

export const RGB: ColourMode = 0;
export const HSB: ColourMode = 1;
export const HSL: ColourMode = 2;

export const DIFF_DEPTH: I32 = 8;
export const DIFF_KEYS: I32 = 14;

const KEY_FILL: I32 = 0;
const KEY_FILL_SET: I32 = 1;
const KEY_STROKE: I32 = 2;
const KEY_STROKE_SET: I32 = 3;
const KEY_WEIGHT: I32 = 4;
const KEY_RECT_MODE: I32 = 5;
const KEY_ELLIPSE_MODE: I32 = 6;
const KEY_IMAGE_MODE: I32 = 7;
const KEY_TEXT_FONT: I32 = 8;
const KEY_TEXT_SIZE: I32 = 9;
const KEY_TEXT_ALIGN: I32 = 10;
const KEY_TINT: I32 = 11;
const KEY_COLOUR_MODE: I32 = 12;
const KEY_TEXT_SLOT: I32 = 13;

export class Box {
  x: I32 = 0;
  y: I32 = 0;
  w: I32 = 0;
  h: I32 = 0;
}

/* Writes into a caller-owned Box. A draw must not allocate: a fresh Box per
 * rect/ellipse call is exactly what made the stub runtime grow linear memory
 * and detach a host's Uint8Array view after enough frames. */
export function modeAdjust(a: i32, b: i32, c: i32, d: i32, mode: u8,
                           box: Box): void {
  if (mode == CORNER) {
    box.x = a; box.y = b;
    box.w = c < 0 ? -c : c;
    box.h = d < 0 ? -d : d;
  } else if (mode == CORNERS) {
    box.x = a < c ? a : c;
    box.y = b < d ? b : d;
    box.w = c > a ? c - a : a - c;
    box.h = d > b ? d - b : b - d;
  } else if (mode == RADIUS) {
    const hw: i32 = c < 0 ? -c : c;
    const hh: i32 = d < 0 ? -d : d;
    box.x = a - hw; box.y = b - hh;
    box.w = 2 * hw; box.h = 2 * hh;
  } else { /* CENTER: p5's w/2 is truncated to the wire's i16 domain */
    const w: i32 = c < 0 ? -c : c;
    const h: i32 = d < 0 ? -d : d;
    box.x = a - w / 2; box.y = b - h / 2;
    box.w = w; box.h = h;
  }
}

function pack(c: Color): U32 {
  return <u32>c.r | ((<u32>c.g) << 8) | ((<u32>c.b) << 16) | ((<u32>c.a) << 24);
}

function unpackInto(dst: Color, v: U32): void {
  dst.r = u8Wrap(v & 0xff);
  dst.g = u8Wrap((v >> 8) & 0xff);
  dst.b = u8Wrap((v >> 16) & 0xff);
  dst.a = u8Wrap((v >> 24) & 0xff);
}

function copyColor(dst: Color, src: Color): void {
  dst.r = src.r; dst.g = src.g; dst.b = src.b; dst.a = src.a;
}

/* The p5 renderer's style record, held as one member of Graphics. */
export class States {
  fillColor: Color = new Color(255, 255, 255, 255);
  strokeColor: Color = new Color(0, 0, 0, 255);
  fillSet: bool = true;
  strokeSet: bool = true;
  strokeWeight: U8 = 1;
  rectMode: RectMode = CORNER;
  ellipseMode: EllipseMode = CENTER;
  imageMode: ImageMode = CORNER;
  textFont: FontId = 1;
  textSize: EmPx = 1;
  textAlign: AlignMode = LEFT;
  tint: Color = new Color(255, 255, 255, 255);
  /* leafOS additions: colourMode is an operation-layer conversion, and the
   * text slot is the palette index text_styled names. */
  colourMode: ColourMode = RGB;
  textSlot: Slot = 0;
}

/* Fixed-depth key + previous-value stack, with the same "mark once per scope"
 * rule as States.setValue/takeDiff. No arrays grow and nothing is allocated
 * after the record is built.
 *
 * The scope boundary is the LAST entry of the CURRENT scope, never a count
 * captured at push time: p5's States.takeDiff hands push() the diff accumulated
 * SO FAR, and applyDiff restores what the scope that just ended CHANGED. A key
 * first changed inside the scope is the one pop must put back, even when it was
 * already clean at push time. The parent's dirty mask is kept separately and
 * re-armed on pop, so a nested scope cannot overwrite the parent's saved value. */
export class StyleDiffStack {
  private keys: Uint8Array;
  private previous: Uint32Array;
  private bases: Uint32Array;
  private parents: Uint32Array;
  private length: I32 = 0;
  private depth: I32 = 0;
  private dirty: U32 = 0;
  overflow: bool = false;

  constructor(keys: Uint8Array, previous: Uint32Array,
              bases: Uint32Array, parents: Uint32Array) {
    this.keys = keys;
    this.previous = previous;
    this.bases = bases;
    this.parents = parents;
  }

  mark(key: I32, current: U32): void {
    const bit: U32 = (<u32>1) << key;
    if ((this.dirty & bit) != 0) return;
    this.dirty |= bit;
    if (this.length >= this.keys.length) { this.overflow = true; return; }
    this.keys[this.length] = u8Wrap(key);
    this.previous[this.length] = current;
    this.length += 1;
  }

  push(): bool {
    if (this.depth >= this.bases.length) { this.overflow = true; return false; }
    this.bases[this.depth] = u32Wrap(this.length);
    this.parents[this.depth] = this.dirty; /* takeDiff */
    this.depth += 1;
    this.dirty = 0;
    return true;
  }

  pop(g: Graphics): bool {
    if (this.depth == 0) { this.overflow = true; return false; }
    this.depth -= 1;
    const base: I32 = i32FromU32(this.bases[this.depth]);
    const end: I32 = this.length;
    for (let i: I32 = base; i < end; i++) {
      g.restore(i32FromU8(this.keys[i]), this.previous[i]);
    }
    this.length = base;
    this.dirty = this.parents[this.depth]; /* applyDiff: the parent's map again */
    return true;
  }
}

export class Graphics {
  readonly states: States = new States();
  readonly w: OpWriter;
  readonly diffs: StyleDiffStack;

  private verts: Uint8Array;
  private vertexCount: i32 = 0;
  /* One Box and one Color per Graphics, reused by every draw. No per-frame
   * object lives on the bump allocator, so memory never grows mid-session. */
  private box: Box = new Box();
  private scratch: Color = new Color();

  constructor(w: OpWriter, diffs: StyleDiffStack, verts: Uint8Array) {
    this.w = w;
    this.diffs = diffs;
    this.verts = verts;
  }

  private mark(key: I32, current: U32): void { this.diffs.mark(key, current); }

  restore(key: I32, value: U32): void {
    const s: States = this.states;
    switch (key) {
      case KEY_FILL: unpackInto(s.fillColor, value); break;
      case KEY_FILL_SET: s.fillSet = value != 0; break;
      case KEY_STROKE: unpackInto(s.strokeColor, value); break;
      case KEY_STROKE_SET: s.strokeSet = value != 0; break;
      case KEY_WEIGHT: s.strokeWeight = u8Wrap(value); break;
      case KEY_RECT_MODE: s.rectMode = u8Wrap(value); break;
      case KEY_ELLIPSE_MODE: s.ellipseMode = u8Wrap(value); break;
      case KEY_IMAGE_MODE: s.imageMode = u8Wrap(value); break;
      case KEY_TEXT_FONT: s.textFont = u8Wrap(value); break;
      case KEY_TEXT_SIZE: s.textSize = u8Wrap(value); break;
      case KEY_TEXT_ALIGN: s.textAlign = u8Wrap(value); break;
      case KEY_TINT: unpackInto(s.tint, value); break;
      case KEY_COLOUR_MODE: s.colourMode = u8Wrap(value); break;
      case KEY_TEXT_SLOT: s.textSlot = u8Wrap(value); break;
    }
  }

  flush(): void { this.w.flush(); }

  /* ── colour ──────────────────────────────────────────────────────────── */
  color(r: I32, g: I32, b: I32, a: I32 = 255): Color {
    const out: Color = this.scratch;
    if (this.states.colourMode == RGB) {
      out.r = u8Wrap(r); out.g = u8Wrap(g); out.b = u8Wrap(b); out.a = u8Wrap(a);
    } else if (this.states.colourMode == HSB) {
      hsbToRgb(r, g, b, a, out);
    } else {
      hslToRgb(r, g, b, a, out);
    }
    return out;
  }

  colorMode(mode: ColourMode): void {
    this.mark(KEY_COLOUR_MODE, <u32>this.states.colourMode);
    this.states.colourMode = mode;
  }

  /* ── state setters ───────────────────────────────────────────────────── */
  fill(c: Color): void {
    const s: States = this.states;
    this.mark(KEY_FILL, pack(s.fillColor));
    this.mark(KEY_FILL_SET, s.fillSet ? 1 : 0);
    copyColor(s.fillColor, c);
    s.fillSet = true;
    /* enable, exact channels, one coverage — the C pen's three-op triple. */
    this.w.fill(rgb565(c.r, c.g, c.b));
    this.w.penRgb888(PEN_FILL, c.r, c.g, c.b);
    this.w.penAlpha(c.a);
  }

  noFill(): void {
    this.mark(KEY_FILL_SET, this.states.fillSet ? 1 : 0);
    this.states.fillSet = false;
    this.w.noFill();
  }

  stroke(c: Color): void {
    const s: States = this.states;
    this.mark(KEY_STROKE, pack(s.strokeColor));
    this.mark(KEY_STROKE_SET, s.strokeSet ? 1 : 0);
    copyColor(s.strokeColor, c);
    s.strokeSet = true;
    this.w.stroke(rgb565(c.r, c.g, c.b), s.strokeWeight);
    this.w.penRgb888(PEN_STROKE, c.r, c.g, c.b);
    this.w.penAlpha(c.a);
  }

  noStroke(): void {
    this.mark(KEY_STROKE_SET, this.states.strokeSet ? 1 : 0);
    this.states.strokeSet = false;
    this.w.noStroke();
  }

  strokeWeight(weight: I32): void {
    this.mark(KEY_WEIGHT, <u32>this.states.strokeWeight);
    this.states.strokeWeight = u8Wrap(weight);
  }

  rectMode(mode: RectMode): void {
    this.mark(KEY_RECT_MODE, <u32>this.states.rectMode);
    this.states.rectMode = mode;
  }

  ellipseMode(mode: EllipseMode): void {
    this.mark(KEY_ELLIPSE_MODE, <u32>this.states.ellipseMode);
    this.states.ellipseMode = mode;
  }

  imageMode(mode: ImageMode): void {
    this.mark(KEY_IMAGE_MODE, <u32>this.states.imageMode);
    this.states.imageMode = mode;
  }

  textFont(font: FontId): void {
    this.mark(KEY_TEXT_FONT, <u32>this.states.textFont);
    this.states.textFont = font;
  }

  textSize(size: EmPx): void {
    this.mark(KEY_TEXT_SIZE, <u32>this.states.textSize);
    this.states.textSize = size;
  }

  textAlign(align: AlignMode): void {
    this.mark(KEY_TEXT_ALIGN, <u32>this.states.textAlign);
    this.states.textAlign = align;
  }

  tint(c: Color): void {
    this.mark(KEY_TINT, pack(this.states.tint));
    copyColor(this.states.tint, c);
  }

  /* The text_styled slot is not a p5 style; it is the leafOS palette index a
   * page names explicitly, so it joins the same scope stack. */
  textSlot(slot: Slot): void {
    this.mark(KEY_TEXT_SLOT, <u32>this.states.textSlot);
    this.states.textSlot = slot;
  }

  push(): void { if (this.diffs.push()) this.w.push(); }
  pop(): void { if (this.diffs.pop(this)) this.w.pop(); }

  /* ── drawing ─────────────────────────────────────────────────────────── */
  background(c: Color): void { this.w.clear(rgb565(c.r, c.g, c.b)); }

  rect(x: i32, y: i32, w: i32, h: i32, radius: i32 = 0): void {
    const s: States = this.states;
    const b: Box = this.box;
    modeAdjust(x, y, w, h, s.rectMode, b);
    if (radius > 0) {
      this.w.roundRect(b.x, b.y, b.w, b.h,
                       rgb565(s.fillColor.r, s.fillColor.g, s.fillColor.b), radius);
    } else if (s.fillSet) {
      this.w.penRect(b.x, b.y, b.w, b.h);
    } else if (s.strokeSet) {
      this.w.rectOutlineRgba(b.x, b.y, b.w, b.h, s.strokeWeight, s.strokeColor);
    }
  }

  /* The p5-shaped outline circle: the general pen `ring` verb the writer
   * already emits (0x4B). As with `circle`, the caller names a DIAMETER so the
   * wire gets the radius; the stroke state (colour, exact channels, alpha and
   * weight) is the caller's, exactly as it is for `arc`. No new opcode. */
  ring(cx: i32, cy: i32, d: i32): void {
    this.w.ring(cx, cy, (d < 0 ? -d : d) / 2);
  }

  circle(cx: i32, cy: i32, d: i32): void {
    if (this.states.ellipseMode == CENTER) {
      this.w.penDisc(cx, cy, (d < 0 ? -d : d) / 2);
      return;
    }
    const b: Box = this.box;
    modeAdjust(cx, cy, d, d, this.states.ellipseMode, b);
    if (b.w == b.h) {
      this.w.penDisc(b.x + b.w / 2, b.y + b.h / 2, b.w / 2);
    } else {
      this.ellipse(cx, cy, d, d);
    }
  }

  ellipse(cx: i32, cy: i32, w: i32, h: i32): void {
    const b: Box = this.box;
    modeAdjust(cx, cy, w, h, this.states.ellipseMode, b);
    this.w.ellipse(b.x + b.w / 2, b.y + b.h / 2, b.w / 2, b.h / 2);
  }

  /* Angles are wire BAM16 here (0 = +x, increasing towards +y). No radians
   * conversion in the operations layer: no float may enter the hot path. */
  arc(cx: I32, cy: I32, w: I32, h: I32,
      startAngle: BAM16, stopAngle: BAM16): void {
    const b: Box = this.box;
    modeAdjust(cx, cy, w, h, this.states.ellipseMode, b);
    const r: I32 = b.w > b.h ? b.w / 2 : b.h / 2;
    this.w.arc(b.x + b.w / 2, b.y + b.h / 2, r, startAngle, stopAngle);
  }

  line(x0: i32, y0: i32, x1: i32, y1: i32): void {
    const s: States = this.states;
    this.w.lineRgba(x0, y0, x1, y1, s.strokeSet ? s.strokeColor : s.fillColor);
  }

  /* A general exact-RGBA line for pages that CARRY their ink as a fact.
   * `line()` above reads the p5 pen state; giving it HISTORY's hairline and
   * bar alphas would need a stroke()/fill() setter, and each setter emits the
   * pen's three enable/channels/alpha ops that the C page never emits. This
   * verb takes the four channels directly and emits exactly one line_rgba,
   * with no state change. No existing verb's bytes are touched. */
  lineRgba(x0: i32, y0: i32, x1: i32, y1: i32, c: Color): void {
    this.w.lineRgba(x0, y0, x1, y1, c);
  }

  point(x: i32, y: i32): void {
    const s: States = this.states;
    this.w.pointRgba(x, y, s.strokeSet ? s.strokeColor : s.fillColor);
  }

  triangle(x0: i32, y0: i32, x1: i32, y1: i32, x2: i32, y2: i32): void {
    const c: Color = this.states.fillColor;
    this.w.triangle(x0, y0, x1, y1, x2, y2, rgb565(c.r, c.g, c.b));
  }

  quad(x0: i32, y0: i32, x1: i32, y1: i32,
       x2: i32, y2: i32, x3: i32, y3: i32): void {
    this.vertexCount = 0;
    this.vertex(x0, y0); this.vertex(x1, y1);
    this.vertex(x2, y2); this.vertex(x3, y3);
    this.endShape();
  }

  beginShape(): void { this.vertexCount = 0; }

  vertex(x: i32, y: i32): void {
    if (this.vertexCount >= 255 || this.vertexCount * 4 + 4 > this.verts.length) return;
    const a: i32 = this.vertexCount * 4;
    this.verts[a] = u8Wrap(x);
    this.verts[a + 1] = u8Wrap(x >> 8);
    this.verts[a + 2] = u8Wrap(y);
    this.verts[a + 3] = u8Wrap(y >> 8);
    this.vertexCount += 1;
  }

  endShape(kind: i32 = 0): void {
    if (this.vertexCount == 0) return;
    if (kind == 0) {
      this.w.polygon(this.verts, this.vertexCount);
    } else {
      this.w.curve(kind, 0, 2, this.verts, this.vertexCount);
    }
    this.vertexCount = 0;
  }

  /* ── text seam and coverage ────────────────────────────────────────────
   * These are GENERAL wire verbs, not a SETTINGS painter: the caller decides
   * when a segment declares its face, which run is upright or rotated and
   * where a coverage row lands. No verb here samples a glyph or changes the
   * existing `text()` (text_styled) path the PLAYLIST page uses. */
  fontFace(font: i32, flags: i32, weight: i32, fallback: i32,
           name: Uint8Array, n: i32, from: i32 = 0): void {
    this.w.fontFace(font, flags, weight, fallback, name, n, from);
  }

  textRun(x: I32, y: I32, font: FontId, size: EmPx, colour: Colour565,
          utf8: Uint8Array, n: I32, from: I32 = 0): void {
    this.w.text(x, y, font, size, colour, utf8, n, from);
  }

  textRunAngle(x: I32, y: I32, font: FontId, size: EmPx, colour: Colour565,
               angleBam16: BAM16, utf8: Uint8Array, n: I32, from: I32 = 0): void {
    this.w.textAngle(x, y, font, size, colour, angleBam16, utf8, n, from);
  }

  coverageRow(x: i32, y: i32, w: i32, h: i32, stride: i32, c: Color,
              cov: Uint8Array, n: i32, from: i32 = 0): void {
    this.w.coverageBlit(x, y, w, h, stride, n, c, cov, from);
  }

  /* UTF-8 bytes, not an allocated JS string: a page's labels are static.
   * ONE text verb for every AS page: `text_angle` (0xC2), which leafOS's
   * replay seam paints through the core's MSDF sampler. Angle 0 is upright;
   * the `from` offset lets a caller draw a slice of a shared byte arena.
   * textRun/textRunAngle remain ONLY as low-level wire verbs for fixtures.
   */
  text(utf8: Uint8Array, x: I32, y: I32, size: I32, n: I32 = -1,
       angleBam16: BAM16 = 0, colour: Colour565 = 0xffff, from: I32 = 0): void {
    const len: I32 = n < 0 ? utf8.length - from : n;
    const s: States = this.states;
    const em: I32 = size >= 0 ? size : s.textSize;
    this.w.textAngle(x, y, s.textFont, u8Wrap(em), colour, angleBam16, utf8, len, from);
  }

  image(res: i32, x: i32, y: i32, w: i32, h: i32, alpha: i32 = 255): void {
    const b: Box = this.box;
    modeAdjust(x, y, w, h, this.states.imageMode, b);
    this.w.blit(b.x, b.y, b.w, b.h, res, alpha);
  }

  /* ── gyrfalcon 0.12.0 image resources ────────────────────────────────
   * A resource is caller-owned: declare one LOD, stream its bytes in chunks
   * from the caller's memory (0x81 is the only op with an art-sized blob), then
   * commit before drawing. Ids are the caller's handles; font ids are separate.
   */
  resourceDeclare(res: i32, kind: i32, lod: i32, w: i32, h: i32,
                  fmt: i32, bytes: u32): void {
    this.w.resourceDeclare(res, kind, lod, w, h, fmt, bytes);
  }

  resourceChunk(res: i32, offset: u32, data: Uint8Array, n: i32,
                from: i32 = 0): void {
    this.w.resourceChunk(res, offset, data, n, from);
  }

  resourceCommit(res: i32, crc32: u32): void {
    this.w.resourceCommit(res, crc32);
  }

  /* The resource-store door: drop one id before the host restreams it. The
   * emitter is one 0x83 + u16 res op; nothing here changes a draw verb. */
  resourceEvict(res: i32): void {
    this.w.resourceEvict(res);
  }

  /* sprite 0xC9 draws the LOD's own box (rotation, mirror and row fade come
   * from flags); imageScaled 0xCA maps it edge to edge into any box with the
   * explicit medallion/reflect footprint selectors. */
  sprite(res: I32, x: I32, y: I32, w: I32, h: I32,
         angleBam16: BAM16, flags: I32, dither: I32, alpha: I32): void {
    this.w.sprite(res, x, y, w, h, angleBam16, flags, dither, alpha);
  }

  imageScaled(res: i32, x: i32, y: i32, w: i32, h: i32,
              flags: i32, dither: i32, alpha: i32): void {
    this.w.imageDraw(res, x, y, w, h, flags, dither, alpha);
  }
}

/* Integer-only HSB/HSL conversion. Input channels are 0..255, one turn is
 * 256, and every division rounds with +127/+1 so there is no float and no
 * libm call. Gradients and their ops stay out of this layer. */
function hueChannel(h: i32, s: i32, v: i32): i32 {
  const sector: i32 = (h * 6) / 256;
  const f: i32 = (h * 6) - sector * 256;
  const p: i32 = (v * (255 - s) + 127) / 255;
  const q: i32 = (v * (255 - (s * f + 127) / 255) + 127) / 255;
  const t: i32 = (v * (255 - (s * (255 - f) + 127) / 255) + 127) / 255;
  switch (sector & 5) {
    case 0: return v;
    case 1: return q;
    case 2: return p;
    case 3: return p;
    case 4: return t;
    default: return v;
  }
}

function hsbToRgb(r: i32, g: i32, b: i32, a: i32, out: Color): void {
  out.r = u8Wrap(hueChannel(r, g, b));
  out.g = u8Wrap(hueChannel((r + 256 - 43) & 255, g, b));
  out.b = u8Wrap(hueChannel((r + 256 - 85) & 255, g, b));
  out.a = u8Wrap(a);
}

function hslChannel(p: i32, q: i32, hue: i32): i32 {
  let h: i32 = hue % 256;
  if (h < 0) h += 256;
  if (h < 43) return q + ((p - q) * h + 21) / 43;
  if (h < 128) return p;
  if (h < 171) return q + ((p - q) * (171 - h) + 21) / 43;
  return p;
}

function hslToRgb(r: i32, g: i32, b: i32, a: i32, out: Color): void {
  const l: i32 = b;
  const s: i32 = g;
  const q: i32 = l <= 127 ? (l + (l * s + 127) / 255)
                          : (l + s - (l * (255 - s) + 127) / 255);
  const p: i32 = 2 * l - q;
  out.r = u8Wrap(hslChannel(p, q, r));
  out.g = u8Wrap(hslChannel(p, q, (r + 256 - 43) & 255));
  out.b = u8Wrap(hslChannel(p, q, (r + 256 - 85) & 255));
  out.a = u8Wrap(a);
}
