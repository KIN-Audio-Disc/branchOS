/* graphics.ts — the p5 façade over the ONE generated v6 style door and the
 * two v8 transform doors.
 *
 * Every ink fact (fill, stroke, text, per-ink alpha, both weights, cap, join
 * and the single blend) is one 18-field style record. Setters change a field
 * and re-emit the whole record; the core's push/pop ops own scope, and this
 * façade re-emits the full saved record after a pop so a later read cannot
 * name a half-restored style. The 16.16 canvas matrix is composed HERE, in one
 * reused nine-word scratch, and crossed as one 36-byte blob; push/pop save it
 * beside the style so the mirror and the executor cannot disagree. Integer
 * only, no heap after module init. */
import * as sk from "./generated/sketch.generated";
import {
  bamSinQ16, bamCosQ16, Q16_ONE, MATRIX_WORDS, MATRIX_THIRD_ROW,
  MATRIX_IDX_A, MATRIX_IDX_B, MATRIX_IDX_C,
  MATRIX_IDX_D, MATRIX_IDX_E, MATRIX_IDX_F
} from "./generated/pins.generated";
import { I32, Angle, BAM16, Colour565, FontId, EmPx, Slot } from "./types";

export type Colour = sk.Colour;
export { bamSinQ16, bamCosQ16 } from "./generated/pins.generated";

const WHITE: Colour = new sk.Colour();
WHITE.r = 255; WHITE.g = 255; WHITE.b = 255; WHITE.a = 255;

/* The BAM table and the matrix word layout are generated from the pinned
 * kin-engines tree (src/generated/pins.generated.ts), so rotate() cannot keep a second
 * copy of a sine word or of the 36-byte wire layout. */

/* textP5's RGB565 word reaches the C door for RGB; its separate alpha scalar
 * is composed here and carried alongside, because the C emitter's style op
 * comes AFTER ours and would otherwise force 255. Each RGB channel is widened
 * BEFORE masking/shifting: AssemblyScript's u8 bitwise result would otherwise
 * truncate the shifted r and g bits, so a white caller colour would cross the
 * door as 0x00FF (blue) and hide KIN. */
function colour565(c: Colour): Colour565 {
  const r: i32 = c.r;
  const g: i32 = c.g;
  const b: i32 = c.b;
  return <Colour565>(((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3));
}

/* The byte width of one UTF-8 scalar from its leading byte. A stray
 * continuation byte or an F5..FF lead advances ONE byte, the same recovery
 * the pinned native decoder uses: the walk keeps its place without copying.
 */
@inline
function scalarBytes(first: u8): i32 {
  if ((first & 0x80) == 0) return 1;
  if ((first & 0xe0) == 0xc0) return 2;
  if ((first & 0xf0) == 0xe0) return 3;
  if ((first & 0xf8) == 0xf0) return 4;
  return 1;
}

/* Packed RGBA word: r in bits 0..7, g 8..15, b 16..23, a 24..31 — the same
 * order as the one style door's four byte fields. */
@inline
function rgbaRed(word: i32): i32 { return word & 0xff; }
@inline
function rgbaGreen(word: i32): i32 { return (word >> 8) & 0xff; }
@inline
function rgbaBlue(word: i32): i32 { return (word >> 16) & 0xff; }
@inline
function rgbaAlpha(word: i32): i32 { return (word >>> 24) & 0xff; }

export const CORNER = sk.CORNER;
export const CORNERS = sk.CORNERS;
export const RADIUS = sk.RADIUS;
export const CENTER = sk.CENTER;
export const LEFT = sk.LEFT;
export const CENTRE = sk.CENTRE;
export const RIGHT = sk.RIGHT;

/** Baseline offset that centres a run on a caller-supplied y.
 * RADIAL_OS.md §9 pins the cap band at `92/256 em`; the wire centres
 * horizontally only, so every vertical centring uses THAT one rule instead of
 * a local `-size/2` or a re-derived face metric. */
@inline
export function textCentreBaseline(em: I32): I32 {
  return em * 92 / 256;
}
export const RGB = sk.RGB;
export const HSB = sk.HSB;
export const HSL = sk.HSL;

/* Named domains from the pinned v6 style record: 0 SRC and 2 SRC_IN are
 * RESERVED, and bits 3..7 of the mask are reserved. */
export const BLEND_INHERIT: i32 = 0;
export const BLEND_SRC_OVER: i32 = 1;
export const BLEND_MULTIPLY: i32 = 3;
export const BLEND_SCREEN: i32 = 4;
export const BLEND_LIGHTER: i32 = 14;
export const CAP_BUTT: i32 = 0;
export const CAP_ROUND: i32 = 1;
export const CAP_SQUARE: i32 = 2;
export const JOIN_MITER: i32 = 0;
export const JOIN_ROUND: i32 = 1;
export const JOIN_BEVEL: i32 = 2;
export const PEN_FILL: i32 = 0;
export const PEN_STROKE: i32 = 1;

const MASK_FILL: i32 = 1;
const MASK_STROKE: i32 = 2;
const MASK_TEXT_STROKE: i32 = 4;
const MASK_KNOWN: i32 = 7;
const BLEND_MAX: i32 = 16;
const STYLE_DEPTH: i32 = 8;
const STYLE_SLOTS: i32 = 18;
/* One scoped draw-opacity word sits AFTER the matrix words, so the matrix
 * loop keeps its generated indices and the scope row grows by one. */
const OPACITY_SLOT: i32 = STYLE_SLOTS + MATRIX_WORDS;
const SCOPE_SLOTS: i32 = OPACITY_SLOT + 1;
/* Coefficients outside +/- 2^30 are refused before composition: two i32 Q16
 * words multiplied and added stay inside i64 there, so no silent wrap can
 * turn a transform into a different picture. */
const Q16_LIMIT: i32 = 1 << 30;

export class StyleRecord {
  mask: i32 = MASK_FILL;
  fill_r: i32 = 0; fill_g: i32 = 0; fill_b: i32 = 0; fill_a: i32 = 255;
  stroke_r: i32 = 0; stroke_g: i32 = 0; stroke_b: i32 = 0; stroke_a: i32 = 255;
  text_r: i32 = 0; text_g: i32 = 0; text_b: i32 = 0; text_a: i32 = 255;
  stroke_weight: i32 = 0; text_stroke_weight: i32 = 0;
  cap: i32 = CAP_BUTT; join: i32 = JOIN_MITER; blend: i32 = BLEND_SRC_OVER;

  /** Copy every ink field into a preallocated record; no array or allocation. */
  snapshotInto(dst: StyleRecord): void {
    dst.mask = this.mask;
    dst.fill_r = this.fill_r; dst.fill_g = this.fill_g;
    dst.fill_b = this.fill_b; dst.fill_a = this.fill_a;
    dst.stroke_r = this.stroke_r; dst.stroke_g = this.stroke_g;
    dst.stroke_b = this.stroke_b; dst.stroke_a = this.stroke_a;
    dst.text_r = this.text_r; dst.text_g = this.text_g;
    dst.text_b = this.text_b; dst.text_a = this.text_a;
    dst.stroke_weight = this.stroke_weight;
    dst.text_stroke_weight = this.text_stroke_weight;
    dst.cap = this.cap; dst.join = this.join; dst.blend = this.blend;
  }

  /** The inverse walk: a whole-record restore, never a half-restored ink. */
  restoreFrom(src: StyleRecord): void { src.snapshotInto(this); }
}

/** The one p5-shaped drawing surface. Every ink method mutates the single
 * style record and re-emits it; geometry methods read that record.
 * `push()`/`pop()` scope it through the core, not a second canvas. */
export class Graphics {
  private readonly scratch: Colour = new sk.Colour();
  readonly style: StyleRecord = new StyleRecord();
  /* One record reused by scope save/restore and by textLetters. restore()
   * refills it from the scope stack first, so a letter's snapshot cannot
   * replace the style a later pop must restore. */
  private readonly scratchStyle: StyleRecord = new StyleRecord();
  private readonly stack: StaticArray<i32> =
    new StaticArray<i32>(STYLE_DEPTH * SCOPE_SLOTS);
  /* The row-major matrix, allocated once. Its word count, indices and
   * constant row are the generated view of the pinned xform layout; no draw
   * allocates or copies a matrix. */
  private readonly matrix: StaticArray<i32> = new StaticArray<i32>(MATRIX_WORDS);
  private depth: i32 = 0;
  private textAlignMode: i32 = 0;
  /* The penAlpha() multiplier, never an already-composited face alpha. */
  private scopedOpacity: i32 = 255;

  constructor() { this.identityMatrix(); }

  private identityMatrix(): void {
    const m = this.matrix;
    m[MATRIX_IDX_A] = Q16_ONE; m[MATRIX_IDX_B] = 0; m[MATRIX_IDX_E] = 0;
    m[MATRIX_IDX_C] = 0; m[MATRIX_IDX_D] = Q16_ONE; m[MATRIX_IDX_F] = 0;
    const thirdAt: i32 = MATRIX_WORDS - MATRIX_THIRD_ROW.length;
    for (let i = 0; i < MATRIX_THIRD_ROW.length; i++) m[thirdAt + i] = MATRIX_THIRD_ROW[i];
  }

  /* Post-multiply the current matrix by one operation: points are row
   * vectors, so p5's call order is M = M * N. Each i64 product is widened
   * BEFORE the multiply and divided once by ONE; the translation column adds
   * the old translation after that one shift. The scratch is overwritten
   * only after every old word has been read. */
  private compose(n0: i32, n1: i32, n2: i32,
                  n3: i32, n4: i32, n5: i32): i32 {
    const m = this.matrix;
    const a = m[0], b = m[1], tx = m[2];
    const c = m[3], d = m[4], ty = m[5];
    m[0] = <i32>((<i64>a * <i64>n0 + <i64>b * <i64>n3) >> 16);
    m[1] = <i32>((<i64>a * <i64>n1 + <i64>b * <i64>n4) >> 16);
    m[2] = <i32>((<i64>a * <i64>n2 + <i64>b * <i64>n5) >> 16) + tx;
    m[3] = <i32>((<i64>c * <i64>n0 + <i64>d * <i64>n3) >> 16);
    m[4] = <i32>((<i64>c * <i64>n1 + <i64>d * <i64>n4) >> 16);
    m[5] = <i32>((<i64>c * <i64>n2 + <i64>d * <i64>n5) >> 16) + ty;
    return sk.transformMatrix(m);
  }

  private apply(): i32 {
    const s = this.style;
    if (s.mask < 0 || s.mask > MASK_KNOWN ||
        s.blend == BLEND_INHERIT || s.blend == 2 || s.blend > BLEND_MAX ||
        s.cap < CAP_BUTT || s.cap > CAP_SQUARE ||
        s.join < JOIN_MITER || s.join > JOIN_BEVEL)
      return -1; /* named refusal: the whole record is rejected */
    return sk.style(s.mask, s.fill_r, s.fill_g, s.fill_b, s.fill_a,
                    s.stroke_r, s.stroke_g, s.stroke_b, s.stroke_a,
                    s.text_r, s.text_g, s.text_b, s.text_a,
                    s.stroke_weight, s.text_stroke_weight,
                    s.cap, s.join, s.blend);
  }

  private save(): void {
    this.style.snapshotInto(this.scratchStyle);
    const s = this.scratchStyle;
    const at = this.depth * SCOPE_SLOTS;
    this.stack[at] = s.mask;
    this.stack[at + 1] = s.fill_r; this.stack[at + 2] = s.fill_g;
    this.stack[at + 3] = s.fill_b; this.stack[at + 4] = s.fill_a;
    this.stack[at + 5] = s.stroke_r; this.stack[at + 6] = s.stroke_g;
    this.stack[at + 7] = s.stroke_b; this.stack[at + 8] = s.stroke_a;
    this.stack[at + 9] = s.text_r; this.stack[at + 10] = s.text_g;
    this.stack[at + 11] = s.text_b; this.stack[at + 12] = s.text_a;
    this.stack[at + 13] = s.stroke_weight;
    this.stack[at + 14] = s.text_stroke_weight;
    this.stack[at + 15] = s.cap; this.stack[at + 16] = s.join;
    this.stack[at + 17] = s.blend;
    const m = this.matrix;
    for (let i = 0; i < MATRIX_WORDS; i++) this.stack[at + STYLE_SLOTS + i] = m[i];
    this.stack[at + OPACITY_SLOT] = this.scopedOpacity;
  }

  private restore(): void {
    const at = this.depth * SCOPE_SLOTS;
    const s = this.scratchStyle;
    /* Refill the scratch from this scope BEFORE restoring: textLetters uses
     * the same preallocated record between push and pop. */
    s.mask = this.stack[at];
    s.fill_r = this.stack[at + 1]; s.fill_g = this.stack[at + 2];
    s.fill_b = this.stack[at + 3]; s.fill_a = this.stack[at + 4];
    s.stroke_r = this.stack[at + 5]; s.stroke_g = this.stack[at + 6];
    s.stroke_b = this.stack[at + 7]; s.stroke_a = this.stack[at + 8];
    s.text_r = this.stack[at + 9]; s.text_g = this.stack[at + 10];
    s.text_b = this.stack[at + 11]; s.text_a = this.stack[at + 12];
    s.stroke_weight = this.stack[at + 13];
    s.text_stroke_weight = this.stack[at + 14];
    s.cap = this.stack[at + 15]; s.join = this.stack[at + 16];
    s.blend = this.stack[at + 17];
    this.style.restoreFrom(s);
    const m = this.matrix;
    for (let i = 0; i < MATRIX_WORDS; i++) m[i] = this.stack[at + STYLE_SLOTS + i];
    this.scopedOpacity = this.stack[at + OPACITY_SLOT];
  }

  /** Resolve RGBA through the C colour door into the reused scratch Colour. */
  color(r: I32, g: I32, b: I32, a: I32 = 255): Colour {
    sk.colorInto(this.scratch, r, g, b, a);
    return this.scratch;
  }
  /** Set RGB/HSB/HSL interpretation for subsequent color() calls. */
  colorMode(mode: sk.SketchColourMode): void { sk.colourMode(mode); }
  rectMode(mode: sk.SketchRectMode): void { sk.rectMode(mode); }
  ellipseMode(mode: sk.SketchRectMode): void { sk.ellipseMode(mode); }
  imageMode(mode: sk.SketchRectMode): void { sk.imageMode(mode); }
  /** Select the MSDF font slot used by text() and textRaw(). */
  textFont(font: FontId): void { sk.textFont(font); }
  /** Set the default em size in pixels; text() takes an explicit size. */
  textSize(size: EmPx): void { sk.textSize(size); }
  /** Set text anchor: LEFT, CENTRE or RIGHT. */
  textAlign(align: sk.SketchAlignMode): void {
    if (align < 0 || align > 2) return;
    this.textAlignMode = align;
    sk.textAlign(align);
  }
  textSlot(slot: Slot): void { sk.textSlot(slot); }
  tint(c: Colour): void { sk.tint(c.r, c.g, c.b, c.a); }

  /** Set the style record's blend domain; reserved values are refused. */
  blendMode(mode: i32): void {
    const old = this.style.blend;
    this.style.blend = mode;
    if (this.apply() != 0) this.style.blend = old;
  }
  /** Set stroke cap and join in the one style record. */
  capJoin(cap: i32, join: i32): void {
    const s = this.style;
    const oldCap = s.cap, oldJoin = s.join;
    s.cap = cap; s.join = join;
    if (this.apply() != 0) { s.cap = oldCap; s.join = oldJoin; }
  }
  /** Set fill, stroke and text alpha together, and scope the text multiplier. */
  penAlpha(alpha: i32): void {
    const s = this.style;
    const a = s.fill_a, b = s.stroke_a, c = s.text_a;
    const oldOpacity = this.scopedOpacity;
    s.fill_a = alpha; s.stroke_a = alpha; s.text_a = alpha;
    this.scopedOpacity = alpha < 0 ? 0 : (alpha > 255 ? 255 : alpha);
    if (this.apply() != 0) {
      s.fill_a = a; s.stroke_a = b; s.text_a = c;
      this.scopedOpacity = oldOpacity;
    }
  }
  /* Round once, saturate once: colour alpha and the scoped multiplier are
   * 8-bit words, so their product fits i32 and never drifts across runs. */
  private textAlpha(alpha: i32): i32 {
    const composed: i32 = (alpha * this.scopedOpacity + 127) / 255;
    if (composed < 0) return 0;
    if (composed > 255) return 255;
    return composed;
  }
  /** Write one exact 8-bit pen channel set (PEN_FILL or PEN_STROKE). */
  penRgb888(which: i32, r: i32, g: i32, b: i32): void {
    const s = this.style;
    const old = [s.fill_r, s.fill_g, s.fill_b,
                 s.stroke_r, s.stroke_g, s.stroke_b];
    if (which == PEN_FILL) {
      s.fill_r = r; s.fill_g = g; s.fill_b = b;
    } else if (which == PEN_STROKE) {
      s.stroke_r = r; s.stroke_g = g; s.stroke_b = b;
    } else return;
    if (this.apply() != 0) {
      s.fill_r = old[0]; s.fill_g = old[1]; s.fill_b = old[2];
      s.stroke_r = old[3]; s.stroke_g = old[4]; s.stroke_b = old[5];
    }
  }

  /** Enable the fill pen with this ink. */
  fill(c: Colour): void {
    const s = this.style;
    s.fill_r = c.r; s.fill_g = c.g; s.fill_b = c.b; s.fill_a = c.a;
    s.mask = s.mask | MASK_FILL;
    if (this.apply() != 0) s.mask = s.mask & ~MASK_FILL;
  }
  /** Disable the fill pen; geometry then reads stroke only. */
  noFill(): void {
    const s = this.style;
    s.mask = s.mask & ~MASK_FILL;
    if (this.apply() != 0) s.mask = s.mask | MASK_FILL;
  }
  /** Enable the stroke pen with this ink. */
  stroke(c: Colour): void {
    const s = this.style;
    s.stroke_r = c.r; s.stroke_g = c.g; s.stroke_b = c.b; s.stroke_a = c.a;
    s.mask = s.mask | MASK_STROKE;
    if (this.apply() != 0) s.mask = s.mask & ~MASK_STROKE;
  }
  /** Disable the stroke pen; geometry then reads fill only. */
  noStroke(): void {
    const s = this.style;
    s.mask = s.mask & ~MASK_STROKE;
    if (this.apply() != 0) s.mask = s.mask | MASK_STROKE;
  }
  /** Set the line/outline weight in pixels. */
  strokeWeight(weight: I32): void {
    const old = this.style.stroke_weight;
    this.style.stroke_weight = weight & 0xff;
    if (this.apply() != 0) this.style.stroke_weight = old;
  }
  /** Set the MSDF text band width in pixels; 0 disables the band. */
  textStrokeWeight(weight: I32): void {
    const old = this.style.text_stroke_weight;
    this.style.text_stroke_weight = weight & 0xff;
    if (this.apply() != 0) this.style.text_stroke_weight = old;
  }
  /* The band's third ink lives in text_*; it is NOT a geometry op and NOT a
   * second colour door. A refusal rejects the whole record, so restore every
   * channel and the bit together — a half-restored mask would leak the bit. */
  /** Set the third ink: the band around glyph edges, not the glyph face. */
  textStroke(c: Colour): void {
    const s = this.style;
    const oldMask = s.mask;
    const r = s.text_r, g = s.text_g, b = s.text_b, a = s.text_a;
    /* Compose the band's raw colour alpha with the scoped multiplier exactly
     * as text() does for the face; the colour door still carries face-only alpha. */
    s.text_r = c.r; s.text_g = c.g; s.text_b = c.b;
    s.text_a = this.textAlpha(c.a);
    s.mask = s.mask | MASK_TEXT_STROKE;
    if (this.apply() != 0) {
      s.mask = oldMask;
      s.text_r = r; s.text_g = g; s.text_b = b; s.text_a = a;
    }
  }
  /** Remove the text band ink without changing the glyph face. */
  noTextStroke(): void {
    const s = this.style;
    const oldMask = s.mask;
    s.mask = s.mask & ~MASK_TEXT_STROKE;
    if (this.apply() != 0) s.mask = oldMask;
  }

  /* ── THE CANVAS TRANSFORM (KDP v8) ────────────────────────────────────
   * p5 composes in call order: translate then rotate means rotate about the
   * NEW origin. Points are row vectors, so each call post-multiplies the one
   * matrix in this façade; the C core only transports the composed 36 bytes.
   * A refused coefficient emits no op and leaves both matrices untouched.
   */
  /** Set the exact 3x2 affine part; e/f are Q16 pixel translations. */
  transform(a: I32, b: I32, c: I32, d: I32, e_q16: I32, f_q16: I32): I32 {
    if (a < -Q16_LIMIT || a > Q16_LIMIT || b < -Q16_LIMIT || b > Q16_LIMIT ||
        c < -Q16_LIMIT || c > Q16_LIMIT || d < -Q16_LIMIT || d > Q16_LIMIT ||
        e_q16 < -Q16_LIMIT || e_q16 > Q16_LIMIT ||
        f_q16 < -Q16_LIMIT || f_q16 > Q16_LIMIT) return -1;
    return this.compose(a, b, e_q16, c, d, f_q16);
  }
  /** Move the origin by Q16 pixels (p5's translate, here fixed point).
   * Out-of-domain pixels are refused, never wrapped into another position. */
  translate(x_q16: I32, y_q16: I32): I32 {
    if (x_q16 < -Q16_LIMIT || x_q16 > Q16_LIMIT ||
        y_q16 < -Q16_LIMIT || y_q16 > Q16_LIMIT) return -1;
    return this.compose(Q16_ONE, 0, x_q16, 0, Q16_ONE, y_q16);
  }
  /** Rotate about the current origin by BAM16, CLOCKWISE in screen coordinates
   * (the same convention as bamCos/bamSin, ring clock angles and Sepia's glyph
   * rotation). Q16 trig comes from the pin's 256-entry table, so the engine's
   * recovered matrix angle is the same 256-step value the caller asked for. */
  rotate(angle_bam16: BAM16): I32 {
    /* BAM16 wraps a turn (types.ts), and the pin's table indexes the wrapped
     * step: a half-turn flip past 65535 is the same direction, not a coercion
     * into a different angle. Column coefficients are checked in compose. */
    const s = bamSinQ16(angle_bam16);
    const c = bamCosQ16(angle_bam16);
    return this.compose(c, -s, 0, s, c, 0);
  }
  /** Skew the axes: x' = x + x_q16*y, y' = y + y_q16*x, both Q16.
   * Sepia names shear as a refusal for text and extent draws, but the matrix
   * is still state — a vertex run must see exactly the same skew as the C
   * door's (the word order is the pin's [a,c,e,b,d,f]). */
  shear(x_q16: I32, y_q16: I32): I32 {
    if (x_q16 < -Q16_LIMIT || x_q16 > Q16_LIMIT ||
        y_q16 < -Q16_LIMIT || y_q16 > Q16_LIMIT) return -1;
    return this.compose(Q16_ONE, x_q16, 0, y_q16, Q16_ONE, 0);
  }
  /** Uniform scale, Q8 input (256 = 1:1). A non-positive factor is a mirror
   * or a collapse; the v8 text path names those refusals, so we refuse here.
   * 32767/256 is the largest factor whose Q16 word stays inside Q16_LIMIT. */
  scale(scale_q8: I32): I32 {
    if (scale_q8 < 1 || scale_q8 > 32767) return -1;
    const q: I32 = scale_q8 << 8;
    return this.compose(q, 0, 0, 0, q, 0);
  }
  /** Identity again, in the façade AND the core. */
  resetTransform(): I32 {
    this.identityMatrix();
    return sk.transformReset();
  }
  /** p5's name for the same identity door; no second matrix and no second op. */
  resetMatrix(): I32 { return this.resetTransform(); }
  /** Is the AS-side matrix the identity? Used at the frame seam so a page that
   * left a transform active cannot leak it into the next frame's core state. */
  transformIsIdentity(): bool {
    const m = this.matrix;
    const thirdAt: i32 = MATRIX_WORDS - MATRIX_THIRD_ROW.length;
    if (m[MATRIX_IDX_A] != Q16_ONE || m[MATRIX_IDX_B] != 0 || m[MATRIX_IDX_E] != 0 ||
        m[MATRIX_IDX_C] != 0 || m[MATRIX_IDX_D] != Q16_ONE || m[MATRIX_IDX_F] != 0)
      return false;
    for (let i = 0; i < MATRIX_THIRD_ROW.length; i++) {
      if (m[thirdAt + i] != MATRIX_THIRD_ROW[i]) return false;
    }
    return true;
  }
  /** Read one scratch word for a host probe; no copy and no allocation. */
  matrixWord(index: i32): i32 { return this.matrix[index]; }

  /** Save the style record AND the matrix in the core and in this façade's
   * mirror. The core's push op snapshots both; the save below must therefore
   * take both at the same point or pop would restore a different picture. */
  push(): void {
    if (this.depth >= STYLE_DEPTH || sk.push() != 0) return;
    this.save();
    this.depth += 1;
  }
  /** Restore the saved style record and matrix, re-emitting the full style. */
  pop(): void {
    if (this.depth <= 0 || sk.pop() != 0) return;
    this.depth -= 1;
    this.restore();
    /* The executor restored the core record and matrix; re-emit the FULL saved
     * style so the façade and executor cannot disagree about a later draw. The
     * matrix needs no door here: pop restored it in both places together. */
    this.apply();
  }
  /** Present the accumulated op stream to the core. */
  flush(): void { sk.flush(); }

  /** Clear the panel to this colour. */
  background(c: Colour): void { sk.background(c.r, c.g, c.b, c.a); }
  /** Draw a rectangle; radius>0 selects the rounded path. */
  rect(x: I32, y: I32, w: I32, h: I32, radius: I32 = 0): void {
    /* Style-aware: the core's rect verb reads the FILL/STROKE mask in the one
     * style record. FILL emits the fill path (round when radius > 0), STROKE
     * emits the geometry-only outline with ink from style, both emits both,
     * and neither emits nothing. No inline colour or alpha crosses here. */
    if ((this.style.mask & (MASK_FILL | MASK_STROKE)) == 0) return;
    sk.rect(x, y, w, h, radius);
  }
  /** Draw a filled disc, or a ring when only the stroke pen is enabled. */
  circle(cx: I32, cy: I32, d: I32): void {
    /* p5: a fill-only circle is the v6 filled circle; a stroke-only circle is
     * the same outline the ring verb draws, since v6 circle reads style.fill. */
    const m = this.style.mask;
    if ((m & MASK_FILL) == 0 && (m & MASK_STROKE) != 0)
      sk.ring(cx, cy, d / 2);
    else
      sk.circleD(cx, cy, d);
  }
  /** Draw an ellipse from centre and radii in pixels. */
  ellipse(cx: I32, cy: I32, rx: I32, ry: I32): void { sk.ellipseRaw(cx, cy, rx, ry); }
  /** Draw a stroked arc between two angles in BAM16 units. */
  arc(cx: I32, cy: I32, w: I32, h: I32,
      startAngle: Angle, stopAngle: Angle): void {
    sk.arc(cx, cy, w, h, startAngle, stopAngle);
  }
  /** Draw a stroke-only circle from centre and diameter. */
  ring(cx: I32, cy: I32, d: I32): void {
    sk.ring(cx, cy, d < 0 ? -d / 2 : d / 2);
  }
  /** Draw one stroked segment using the current style record. */
  line(x0: I32, y0: I32, x1: I32, y1: I32): void { sk.line(x0, y0, x1, y1); }
  /** Draw a segment with an explicit RGBA ink without changing the pen. */
  lineRgba(x0: I32, y0: I32, x1: I32, y1: I32, c: Colour): void {
    sk.lineRgba(x0, y0, x1, y1, c.r, c.g, c.b, c.a);
  }
  point(x: I32, y: I32): void {
    sk.point(x, y, this.scratch.r, this.scratch.g, this.scratch.b, this.scratch.a);
  }
  /** Draw a triangle from three vertices in pixels. */
  triangle(x0: I32, y0: I32, x1: I32, y1: I32, x2: I32, y2: I32): void {
    sk.triangle(x0, y0, x1, y1, x2, y2);
  }
  quad(x0: I32, y0: I32, x1: I32, y1: I32, x2: I32, y2: I32,
       x3: I32, y3: I32): void {
    this.beginShape();
    this.vertex(x0, y0); this.vertex(x1, y1);
    this.vertex(x2, y2); this.vertex(x3, y3);
    this.endShape();
  }
  beginShape(): void { sk.shapeBegin(); }
  vertex(x: I32, y: I32): void { sk.shapeVertex(x, y); }
  endShape(kind: I32 = 0): void { sk.shapeEnd(kind); }

  /** Draw UTF-8 glyphs at (x,y) with em `size` in pixels. `n` is byte count,
   * `angle` is BAM16, `colour` is the face ink, `from` offsets into `utf8`. */
  text(utf8: Uint8Array, x: I32, y: I32, size: I32, n: I32 = -1,
       angle: Angle = 0, colour: Colour = WHITE, from: I32 = 0,
       tracking_q8: I32 = 0, word_q8: I32 = 0, flags: I32 = 0): void {
    if (size < 1 || size > 255) return; /* em_q8 is a true Q8 u16 */
    const s = this.style;
    /* Two inks, one op: the face is ALWAYS style.fill_*, including this
     * colour's alpha composed with the scoped pen multiplier. style.text_*
     * is the band ink owned by textStroke() and is never a face substitute. */
    const faceAlpha: i32 = this.textAlpha(colour.a);
    s.fill_r = colour.r; s.fill_g = colour.g;
    s.fill_b = colour.b; s.fill_a = faceAlpha;
    s.mask = s.mask | MASK_FILL;
    this.apply();
    const len: I32 = n < 0 ? utf8.length - from : n;
    sk.textP5(utf8, x, y, size << 8, len, angle, this.textAlignMode,
              tracking_q8, word_q8, flags, colour565(colour), faceAlpha, from);
  }
  /** DECORATIVE lettering, not typography: one independent run PER SCALAR,
   * with its own em, face, band, band weight and pixel offset. There is no
   * kerning, shaping, bidi or advance sharing between letters — use g.text()
   * for the typographic path. The six-word stride is
   * [em, faceRGBA, bandRGBA, bandWeight, dx, dy], packed RGBA in r/g/b/a byte
   * order and dx/dy in whole pixels. `styles.length / 6` letters are drawn,
   * stepping UTF-8 by leading byte and passing `from`/byte width to textP5 so
   * NO substring or String.UTF8.encode copy is made. Style fields are snapshotted
   * once, each letter's ink is applied once before its run, and the record is
   * restored once after the last run. No closure, no subarray, no draw heap.
   */
  textLetters(utf8: Uint8Array, x: I32, y: I32, styles: StaticArray<i32>): void {
    const s = this.style;
    s.snapshotInto(this.scratchStyle);
    const letters: i32 = styles.length / 6;
    let from: i32 = 0;

    for (let i = 0; i < letters && from < utf8.length; i++) {
      const at: i32 = i * 6;
      const width: i32 = scalarBytes(utf8[from]);
      const em: i32 = styles[at];
      const bandWeight: i32 = styles[at + 3];
      /* An out-of-domain em/band is a named refusal from the C door. Advance
       * the scalar anyway so the NEXT style row still names the NEXT letter. */
      if (em < 1 || em > 255 || bandWeight < 0 || bandWeight > 16 ||
          from + width > utf8.length) {
        from += width;
        continue;
      }
      const face: i32 = styles[at + 1];
      const band: i32 = styles[at + 2];
      const faceAlpha: i32 = this.textAlpha(rgbaAlpha(face));
      const bandAlpha: i32 = this.textAlpha(rgbaAlpha(band));
      s.fill_r = rgbaRed(face); s.fill_g = rgbaGreen(face);
      s.fill_b = rgbaBlue(face); s.fill_a = faceAlpha;
      s.text_r = rgbaRed(band); s.text_g = rgbaGreen(band);
      s.text_b = rgbaBlue(band); s.text_a = bandAlpha;
      s.text_stroke_weight = bandWeight;
      s.mask = (s.mask | MASK_FILL) & ~MASK_TEXT_STROKE;
      if (bandWeight > 0) s.mask = s.mask | MASK_TEXT_STROKE;
      if (this.apply() != 0) {
        s.restoreFrom(this.scratchStyle);
        from += width;
        continue;
      }
      this.scratch.r = <u8>rgbaRed(face);
      this.scratch.g = <u8>rgbaGreen(face);
      this.scratch.b = <u8>rgbaBlue(face);
      this.scratch.a = <u8>faceAlpha;
      sk.textP5(utf8, x + styles[at + 4], y + styles[at + 5], em << 8,
                width, 0, this.textAlignMode, 0, 0, 0,
                colour565(this.scratch), faceAlpha, from);
      from += width;
    }

    s.restoreFrom(this.scratchStyle);
    this.apply();
  }
  /** Draw glyphs with a pre-packed RGB565 face word, bypassing the façade.
   * RGB565 has no alpha channel: the door's explicit scalar is 255, so raw
   * runs keep the historical opaque face unless a caller composes one. */
  textRaw(utf8: Uint8Array, x: I32, y: I32, size: I32, n: I32 = -1,
          angleBam16: BAM16 = 0, colour: Colour565 = 0xffff,
          from: I32 = 0): void {
    if (size < 1 || size > 255) return;
    const len: I32 = n < 0 ? utf8.length - from : n;
    sk.textP5(utf8, x, y, size << 8, len, angleBam16, this.textAlignMode,
              0, 0, 0, colour, 255, from);
  }
  /** Set the 12-byte text-shadow state; returns the core's status code. */
  textShadow(enable: I32, angleBam16: BAM16 = 0, distance_q8: I32 = 0,
             blur_q8: I32 = 0, grow_q8: I32 = 0, opacity: I32 = 255,
             colour: I32 = 0): I32 {
    return sk.textShadowSet(enable, angleBam16, distance_q8, blur_q8,
                            grow_q8, opacity, colour);
  }
  textShadowGet(field: I32): I32 { return sk.textShadowGet(field); }
  fontFace(font: I32, flags: I32, weight: I32, fallback: I32,
           name: Uint8Array, n: I32, from: I32 = 0): void {
    sk.fontFace(font, flags, weight, fallback, name, n, from);
  }
  /** Blit one coverage row from a MSDF/atlas resource through the door. */
  coverageRow(x: I32, y: I32, w: I32, h: I32, stride: I32, c: Colour,
              cov: Uint8Array, n: I32, from: I32 = 0): void {
    sk.coverage(x, y, w, h, stride, c.r, c.g, c.b, c.a, cov, n, from);
  }
  /** Draw a pinned image resource at (x,y) with explicit alpha. */
  image(res: I32, x: I32, y: I32, w: I32, h: I32, alpha: I32 = 255): void {
    sk.imageScaled(res, x, y, w, h, 0, 0, 0, alpha);
  }
  imageScaled(res: I32, x: I32, y: I32, w: I32, h: I32, flags: I32,
              dither: I32, alpha: I32): void {
    sk.imageScaled(res, x, y, w, h, 0, flags, dither, alpha);
  }
}
