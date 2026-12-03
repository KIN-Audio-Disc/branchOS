/* graphics.ts — the page-facing p5 façade over the ONE C sketch producer.
 *
 * There is no second renderer here. Style, mode resolution, colour conversion,
 * the push/pop record and the op writer all live in the core behind the
 * generated scalar imports (as/sketch.generated.ts). This file keeps the names
 * the six pages already call and nothing else: every method is one transport
 * call, with no state record, no diff stack, no modeAdjust and no OpWriter.
 *
 * The one pending scalar is the stroke weight: leafos_sketch.h has no
 * weight-only setter, so strokeWeight() records an integer and stroke() hands
 * it to the C verb that owns the wire's stroke state. Pages set it before
 * stroke(), which is the p5 order they already used. */
import * as sk from "./sketch.generated";
import { I32, Angle, BAM16, Colour565, FontId, EmPx, Slot } from "./types";

/* RGB565 is the frozen scalar colour field of the transport's ops. The packer
 * lives here, at the transport edge, because nothing below this line encodes
 * bytes any more: the guest calls doors. */
function rgb565(r: u8, g: u8, b: u8): u16 {
  return <u16>(((<u16>r >> 3) << 11) | ((<u16>g >> 2) << 5) | (<u16>b >> 3));
}

export type Colour = sk.Colour;

/* The text door's default ink: the historical 0xffff RGB565 word. */
const WHITE: Colour = new sk.Colour();
WHITE.r = 255; WHITE.g = 255; WHITE.b = 255; WHITE.a = 255;

export const CORNER = sk.CORNER;
export const CORNERS = sk.CORNERS;
export const RADIUS = sk.RADIUS;
export const CENTER = sk.CENTER;
export const LEFT = sk.LEFT;
export const CENTRE = sk.CENTRE;
export const RIGHT = sk.RIGHT;
export const RGB = sk.RGB;
export const HSB = sk.HSB;
export const HSL = sk.HSL;

export class Graphics {
  /* One reused colour value: pages consume g.color(...) in the same call
   * that draws, so no per-frame object is allocated after module init. */
  private readonly scratch: Colour = new sk.Colour();
  private weight: I32 = 1;

  color(r: I32, g: I32, b: I32, a: I32 = 255): Colour {
    sk.colorInto(this.scratch, r, g, b, a);
    return this.scratch;
  }

  colorMode(mode: sk.SketchColourMode): void { sk.colourMode(mode); }
  rectMode(mode: sk.SketchRectMode): void { sk.rectMode(mode); }
  ellipseMode(mode: sk.SketchRectMode): void { sk.ellipseMode(mode); }
  imageMode(mode: sk.SketchRectMode): void { sk.imageMode(mode); }
  textFont(font: FontId): void { sk.textFont(font); }
  textSize(size: EmPx): void { sk.textSize(size); }
  textAlign(align: sk.SketchAlignMode): void { sk.textAlign(align); }
  textSlot(slot: Slot): void { sk.textSlot(slot); }
  tint(c: Colour): void { sk.tint(c.r, c.g, c.b, c.a); }
  strokeWeight(weight: I32): void { this.weight = weight & 0xff; }

  fill(c: Colour): void { sk.fill(c.r, c.g, c.b, c.a); }
  noFill(): void { sk.noFill(); }
  stroke(c: Colour): void { sk.stroke(c.r, c.g, c.b, c.a, this.weight); }
  noStroke(): void { sk.noStroke(); }
  push(): void { sk.push(); }
  pop(): void { sk.pop(); }
  flush(): void { sk.flush(); }

  background(c: Colour): void { sk.background(c.r, c.g, c.b, c.a); }
  rect(x: I32, y: I32, w: I32, h: I32, radius: I32 = 0): void {
    sk.rect(x, y, w, h, radius);
  }
  circle(cx: I32, cy: I32, d: I32): void { sk.circleD(cx, cy, d); }
  /* The scalar door is the raw centre/radii verb: mode resolution lives in
   * the p5-shaped circle/arc doors, so this one names radii, not extents. */
  ellipse(cx: I32, cy: I32, rx: I32, ry: I32): void { sk.ellipseRaw(cx, cy, rx, ry); }
  arc(cx: I32, cy: I32, w: I32, h: I32,
      startAngle: Angle, stopAngle: Angle): void {
    sk.arc(cx, cy, w, h, startAngle, stopAngle);
  }
  ring(cx: I32, cy: I32, d: I32): void {
    sk.ring(cx, cy, d < 0 ? -d / 2 : d / 2);
  }
  line(x0: I32, y0: I32, x1: I32, y1: I32): void { sk.line(x0, y0, x1, y1); }
  lineRgba(x0: I32, y0: I32, x1: I32, y1: I32, c: Colour): void {
    sk.lineRgba(x0, y0, x1, y1, c.r, c.g, c.b, c.a);
  }
  point(x: I32, y: I32): void {
    /* The core's line/point read the pen state; the explicit colour door is
     * for pages that carry ink as a fact. */
    sk.point(x, y, this.scratch.r, this.scratch.g, this.scratch.b, this.scratch.a);
  }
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

  /* Pages pass a semantic Colour and Angle. RGB565 is packed HERE, at the
   * transport edge; the C p5 door takes the same scalar word and emits the
   * consolidated text_run (0xCC) with LEFT/0 and inline slot 0xFF. The
   * low-level textRun/textRunAngle doors below stay on their old opcodes. */
  text(utf8: Uint8Array, x: I32, y: I32, size: I32, n: I32 = -1,
       angle: Angle = 0, colour: Colour = WHITE, from: I32 = 0): void {
    const len: I32 = n < 0 ? utf8.length - from : n;
    sk.textP5(utf8, x, y, size, len, angle,
              rgb565(colour.r, colour.g, colour.b), from);
  }

  /* The transport-shaped door stays for byte fixtures. It is the old text()
   * signature verbatim, so the wire golden does not move. */
  textRaw(utf8: Uint8Array, x: I32, y: I32, size: I32, n: I32 = -1,
          angleBam16: BAM16 = 0, colour: Colour565 = 0xffff,
          from: I32 = 0): void {
    const len: I32 = n < 0 ? utf8.length - from : n;
    sk.textP5(utf8, x, y, size, len, angleBam16, colour, from);
  }
  textRun(x: I32, y: I32, font: FontId, size: EmPx, colour: Colour565,
          utf8: Uint8Array, n: I32, from: I32 = 0): void {
    sk.textRun(x, y, font, size, colour, utf8, n, from);
  }
  textRunAngle(x: I32, y: I32, font: FontId, size: EmPx, colour: Colour565,
               angleBam16: BAM16, utf8: Uint8Array, n: I32,
               from: I32 = 0): void {
    /* KDP v4: ONE text op. The bridge door keeps its name — a rotated run is
     * this run with a nonzero angle, not a second opcode. */
    sk.textRunAngle(x, y, font, size, colour, angleBam16, utf8, n, from);
  }
  fontFace(font: I32, flags: I32, weight: I32, fallback: I32,
           name: Uint8Array, n: I32, from: I32 = 0): void {
    sk.fontFace(font, flags, weight, fallback, name, n, from);
  }
  coverageRow(x: I32, y: I32, w: I32, h: I32, stride: I32, c: Colour,
              cov: Uint8Array, n: I32, from: I32 = 0): void {
    sk.coverage(x, y, w, h, stride, c.r, c.g, c.b, c.a, cov, n, from);
  }

  /* KDP v4 retired `blit` (0x07) into `image` (0xCA): the LOD's own box at
   * angle 0 IS blit's draw, and the executor routes it through the same
   * compositor, so this door keeps its pixels and gains every committed format.
   */
  image(res: I32, x: I32, y: I32, w: I32, h: I32, alpha: I32 = 255): void {
    sk.imageScaled(res, x, y, w, h, 0, 0, alpha);
  }
  resourceDeclare(res: I32, kind: I32, lod: I32, w: I32, h: I32,
                  fmt: I32, bytes: u32): void {
    sk.resDeclare(res, kind, lod, w, h, fmt, bytes);
  }
  resourceChunk(res: I32, offset: u32, data: Uint8Array, n: I32,
                from: I32 = 0): void {
    sk.resChunk(res, offset, data, n, from);
  }
  resourceCommit(res: I32, crc32: u32): void { sk.resCommit(res, crc32); }
  resourceEvict(res: I32): void { sk.resEvict(res); }
  /* ONE image op on the wire (KDP v3): `sprite` (0xC9) retired and its angle
   * moved into `image` (0xCA). Both page-facing verbs stay, because they mean
   * different things to a caller — rotated at the LOD's own box versus scaled
   * into an arbitrary box — and the bridge doors named here emit image with or
   * without an angle. The names are the C doors' names (`sk` is the bridge
   * surface, not the wire writer), so the merge is invisible in this file. */
  sprite(res: I32, x: I32, y: I32, w: I32, h: I32,
         angle: Angle, flags: I32, dither: I32, alpha: I32): void {
    sk.sprite(res, x, y, w, h, angle, flags, dither, alpha);
  }
  imageScaled(res: I32, x: I32, y: I32, w: I32, h: I32,
              flags: I32, dither: I32, alpha: I32): void {
    sk.imageScaled(res, x, y, w, h, flags, dither, alpha);
  }

  /* The low-level verbs stay reachable for fixtures; they name the C verbs
   * without adding a second producer. */
  box(x: I32, y: I32, w: I32, h: I32): void { sk.box(x, y, w, h); }
  arcRaw(cx: I32, cy: I32, r: I32, a0: I32, a1: I32): void {
    sk.arcRaw(cx, cy, r, a0, a1);
  }
  ellipseRaw(cx: I32, cy: I32, rx: I32, ry: I32): void {
    sk.ellipseRaw(cx, cy, rx, ry);
  }
}
