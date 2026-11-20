/* wire.ts — the leafOS operations layer's only byte writer.
 *
 * This is a DIRECT port of the frozen KDP v2 framing and of the emitters
 * generated from kin-engines/gyrfalcon/ops/ops.json. It emits ONLY the opcodes
 * named in the operations contract; there is no second rasteriser, no float,
 * no DOM and no allocator in this file. Every multi-byte field is little
 * endian, written a byte at a time, exactly as gfxi_put_u16/i16/u32 do.
 *
 * A frame is [version, seq, chunk index, chunk count, flags, reserved] then
 * ops, then END_FRAME (0x00) with the frame checksum the ops table defines.
 * The output buffer mirrors the native capture door: each CLOSED segment is stored
 * as u16 length + its bytes, so a host can replay the segments in order.
 */
export const WIRE_VERSION: u8 = 2;
export const HEADER_BYTES: i32 = 6;
/* A text page flushes one segment per coverage row, so the segment ceiling is
 * the page's, not a playlist-sized assumption. The output cap still bounds
 * the bytes; this only bounds the record count. */
export const MAX_SEGMENTS: i32 = 256;

/* The vocabulary this layer is allowed to write. Opcode names and numbers are
 * the generated ops_wire.h constants; nothing here invents an opcode. */
export const OP_END_FRAME: u8 = 0x00;
export const OP_CLEAR: u8 = 0x01;
export const OP_FILL_RECT: u8 = 0x02;
export const OP_ROUND_RECT: u8 = 0x03;
export const OP_CIRCLE: u8 = 0x04;
export const OP_LINE: u8 = 0x05;
export const OP_TEXT: u8 = 0x06;
export const OP_BLIT: u8 = 0x07;
export const OP_TRIANGLE: u8 = 0x08;
export const OP_PUSH: u8 = 0x45;
export const OP_POP: u8 = 0x46;
export const OP_FILL: u8 = 0x47;
export const OP_NO_FILL: u8 = 0x48;
export const OP_STROKE: u8 = 0x49;
export const OP_NO_STROKE: u8 = 0x4a;
export const OP_RING: u8 = 0x4b;
export const OP_ARC: u8 = 0x4c;
export const OP_ELLIPSE: u8 = 0x4d;
export const OP_POLYGON: u8 = 0x4e;
export const OP_CURVE: u8 = 0x4f;
export const OP_PEN_ALPHA: u8 = 0x50;
export const OP_PEN_RECT: u8 = 0x51;
export const OP_PEN_DISC: u8 = 0x52;
export const OP_PEN_RGB888: u8 = 0x53;
export const OP_FONT_FACE: u8 = 0x84;
export const OP_TEXT_ANGLE: u8 = 0xc2;
export const OP_TEXT_STYLED: u8 = 0xc3;
export const OP_PALETTE_SET: u8 = 0xc4;
export const OP_LINE_RGBA: u8 = 0xc5;
export const OP_RECT_OUTLINE_RGBA: u8 = 0xc6;
export const OP_POINT_RGBA: u8 = 0xc7;
export const OP_COVERAGE_BLIT: u8 = 0xc8;

/* The pin is gyrfalcon 0.12.0: the resource rows, sprite (0xC9) and the
 * generic image (0xCA) are emitted from ops.json field order below. */
export const OP_RES_DECLARE: u8 = 0x80;
export const OP_RES_CHUNK: u8 = 0x81;
export const OP_RES_COMMIT: u8 = 0x82;
export const OP_RES_EVICT: u8 = 0x83;
export const OP_SPRITE: u8 = 0xc9;
export const OP_IMAGE: u8 = 0xca;
export const RES_KIND_IMAGE: u8 = 0;
export const RES_FMT_RGB444: u8 = 4;
export const SPRITE_FLAG_MIRROR_Y: u8 = 0x01;
export const SPRITE_FLAG_ROW_FADE: u8 = 0x02;
export const SPRITE_DITHER_EXACT: u8 = 0;
export const SPRITE_DITHER_ORDERED: u8 = 1;
export const IMAGE_FLAG_REVERSE_Y: u8 = 0x01;
export const IMAGE_FLAG_ROW_FADE: u8 = 0x02;
export const IMAGE_FLAG_CLIP_MEDALLION: u8 = 0x04;
export const IMAGE_FLAG_CLIP_REFLECT: u8 = 0x08;
export const IMAGE_DITHER_EXACT: u8 = 0;
export const IMAGE_DITHER_ORDERED: u8 = 1;

export const PEN_FILL: u8 = 0;
export const PEN_STROKE: u8 = 1;

/* The frame checksum, computed byte-wise exactly as gyrfalcon's
 * src/ops_wire.c does for the ops table's frozen wire encoding. The table owns
 * the parameters; this function only replays them over a frame's payload. */
export function frameChecksum(bytes: Uint8Array, start: i32, count: i32): u16 {
  let sum: u32 = 0xffff;
  for (let i: i32 = 0; i < count; i++) {
    sum ^= (<u32>bytes[start + i]) << 8;
    for (let bit: i32 = 0; bit < 8; bit++) {
      sum = (sum & <u32>0x8000) != 0
        ? ((sum << 1) ^ <u32>0x1021) & <u32>0xffff
        : (sum << 1) & <u32>0xffff;
    }
  }
  return <u16>sum;
}

/* RGB565 is the frozen `fill`/`stroke`/`clear`/`*_rgba` colour field. The
 * operations layer widens the exact 8-bit ink with pen_rgb888 immediately
 * after the enable, as the C pen kit does. */
export function rgb565(r: u8, g: u8, b: u8): u16 {
  return <u16>(((<u16>r >> 3) << 11) | ((<u16>g >> 2) << 5) | (<u16>b >> 3));
}

export class OpWriter {
  readonly frame: Uint8Array;
  readonly out: Uint8Array;
  len: i32 = 0;       /* bytes in the open frame */
  outLen: i32 = 0;    /* bytes in the captured segment stream */
  seq: u8 = 0;        /* frame_seq of the open frame; starts at zero */
  open: bool = false;
  segments: i32 = 0;
  overflow: bool = false;

  constructor(frame: Uint8Array, out: Uint8Array) {
    this.frame = frame;
    this.out = out;
    this.begin();
  }

  private reserve(n: i32): i32 {
    /* The C sketch reopens a fresh segment on the next verb after a flush;
     * do the same here so a page never has to call begin() itself. */
    if (!this.open) this.begin();
    if (this.len + n > this.frame.length) {
      this.overflow = true;
      return -1;
    }
    const at: i32 = this.len;
    this.len += n;
    return at;
  }

  private u8(at: i32, v: i32): void {
    this.frame[at] = <u8>v;
  }

  private u16(at: i32, v: i32): void {
    this.frame[at] = <u8>v;
    this.frame[at + 1] = <u8>(<u32>v >> 8);
  }

  private u32(at: i32, v: u32): void {
    this.frame[at] = <u8>v;
    this.frame[at + 1] = <u8>(v >> 8);
    this.frame[at + 2] = <u8>(v >> 16);
    this.frame[at + 3] = <u8>(v >> 24);
  }

  private blob(at: i32, bytes: Uint8Array, n: i32, from: i32 = 0): bool {
    if (!this.blobFits(bytes, n, from)) return false;
    for (let i: i32 = 0; i < n; i++) this.frame[at + i] = bytes[from + i];
    return true;
  }

  /* A blob emitter must ask BEFORE reserve(): reserve commits the op's length
   * and every byte it leaves behind is covered by the next CRC. A short caller
   * buffer refused afterwards reads as a valid frame with stale bytes. The
   * optional `from` lets a packed page hand over one field without allocating
   * a subarray view; it never changes the emitted payload. */
  private blobFits(bytes: Uint8Array, n: i32, from: i32 = 0): bool {
    return n >= 0 && from >= 0 && from + n <= bytes.length;
  }

  begin(): void {
    this.len = HEADER_BYTES;
    this.open = true;
    const f = this.frame;
    f[0] = WIRE_VERSION;
    f[1] = this.seq;
    f[2] = 0; /* chunk index */
    f[3] = 1; /* chunk count */
    f[4] = 0; /* flags */
    f[5] = 0; /* reserved */
  }

  /* Close a non-empty segment: END_FRAME + checksum, then record the frame.
   * The next segment owns seq+1 — the C sketch advances the counter on its
   * reopen, which is the same sequence of header bytes. */
  flush(): void {
    if (!this.open) return;
    if (this.len <= HEADER_BYTES) {
      this.open = false;
      this.seq = <u8>(this.seq + 1); /* an empty close still costs a seq */
      return;
    }
    const at: i32 = this.reserve(3);
    if (at < 0) return;
    const sum: u16 = frameChecksum(this.frame, HEADER_BYTES, at - HEADER_BYTES);
    this.frame[at] = OP_END_FRAME;
    this.u16(at + 1, <i32>sum);
    this.open = false;
    this.record(at + 3);
    this.seq = <u8>(this.seq + 1);
  }

  private record(size: i32): void {
    if (this.segments >= MAX_SEGMENTS || size > 0xffff ||
        this.outLen + 2 + size > this.out.length) {
      this.overflow = true;
      return;
    }
    this.out[this.outLen] = <u8>size;
    this.out[this.outLen + 1] = <u8>(size >> 8);
    for (let i: i32 = 0; i < size; i++) this.out[this.outLen + 2 + i] = this.frame[i];
    this.outLen += 2 + size;
    this.segments += 1;
  }

  /* ── control and colour-bearing legacy ops ─────────────────────────── */
  clear(colour: u16): void {
    const a = this.reserve(3);
    if (a < 0) return;
    this.u8(a, OP_CLEAR);
    this.u16(a + 1, <i32>colour);
  }

  fillRect(x: i32, y: i32, w: i32, h: i32, colour: u16): void {
    const a = this.reserve(11);
    if (a < 0) return;
    this.u8(a, OP_FILL_RECT);
    this.u16(a + 1, x); this.u16(a + 3, y);
    this.u16(a + 5, w); this.u16(a + 7, h);
    this.u16(a + 9, <i32>colour);
  }

  roundRect(x: i32, y: i32, w: i32, h: i32, colour: u16, radius: i32): void {
    const a = this.reserve(12);
    if (a < 0) return;
    this.u8(a, OP_ROUND_RECT);
    this.u16(a + 1, x); this.u16(a + 3, y);
    this.u16(a + 5, w); this.u16(a + 7, h);
    this.u16(a + 9, <i32>colour);
    this.u8(a + 11, radius);
  }

  circle(cx: i32, cy: i32, r: i32, colour: u16): void {
    const a = this.reserve(9);
    if (a < 0) return;
    this.u8(a, OP_CIRCLE);
    this.u16(a + 1, cx); this.u16(a + 3, cy);
    this.u16(a + 5, r); this.u16(a + 7, <i32>colour);
  }

  line(x0: i32, y0: i32, x1: i32, y1: i32, width: i32, colour: u16): void {
    const a = this.reserve(12);
    if (a < 0) return;
    this.u8(a, OP_LINE);
    this.u16(a + 1, x0); this.u16(a + 3, y0);
    this.u16(a + 5, x1); this.u16(a + 7, y1);
    this.u8(a + 9, width); this.u16(a + 10, <i32>colour);
  }

  text(x: i32, y: i32, font: i32, size: i32, colour: u16, utf8: Uint8Array, n: i32, from: i32 = 0): void {
    if (n < 0 || n > 255 || !this.blobFits(utf8, n, from)) return;
    const a = this.reserve(10 + n);
    if (a < 0) return;
    this.blob(a + 10, utf8, n, from);
    this.u8(a, OP_TEXT);
    this.u16(a + 1, x); this.u16(a + 3, y);
    this.u8(a + 5, font); this.u8(a + 6, size);
    this.u16(a + 7, <i32>colour); this.u8(a + 9, n);
  }

  blit(x: i32, y: i32, w: i32, h: i32, res: i32, alpha: i32): void {
    const a = this.reserve(12);
    if (a < 0) return;
    this.u8(a, OP_BLIT);
    this.u16(a + 1, x); this.u16(a + 3, y);
    this.u16(a + 5, w); this.u16(a + 7, h);
    this.u16(a + 9, res); this.u8(a + 11, alpha);
  }

  triangle(x0: i32, y0: i32, x1: i32, y1: i32, x2: i32, y2: i32, colour: u16): void {
    const a = this.reserve(15);
    if (a < 0) return;
    this.u8(a, OP_TRIANGLE);
    this.u16(a + 1, x0); this.u16(a + 3, y0);
    this.u16(a + 5, x1); this.u16(a + 7, y1);
    this.u16(a + 9, x2); this.u16(a + 11, y2);
    this.u16(a + 13, <i32>colour);
  }

  /* ── p5-style state ops ─────────────────────────────────────────────── */
  push(): void { const a = this.reserve(1); if (a >= 0) this.u8(a, OP_PUSH); }
  pop(): void { const a = this.reserve(1); if (a >= 0) this.u8(a, OP_POP); }
  fill(colour: u16): void {
    const a = this.reserve(3);
    if (a < 0) return;
    this.u8(a, OP_FILL); this.u16(a + 1, <i32>colour);
  }
  noFill(): void { const a = this.reserve(1); if (a >= 0) this.u8(a, OP_NO_FILL); }
  stroke(colour: u16, weight: i32): void {
    const a = this.reserve(4);
    if (a < 0) return;
    this.u8(a, OP_STROKE); this.u16(a + 1, <i32>colour); this.u8(a + 3, weight);
  }
  noStroke(): void { const a = this.reserve(1); if (a >= 0) this.u8(a, OP_NO_STROKE); }
  penAlpha(alpha: i32): void {
    const a = this.reserve(2);
    if (a < 0) return;
    this.u8(a, OP_PEN_ALPHA); this.u8(a + 1, alpha);
  }
  penRgb888(which: i32, r: i32, g: i32, b: i32): void {
    const a = this.reserve(5);
    if (a < 0) return;
    this.u8(a, OP_PEN_RGB888);
    this.u8(a + 1, which); this.u8(a + 2, r); this.u8(a + 3, g); this.u8(a + 4, b);
  }

  /* ── pen-driven draws ───────────────────────────────────────────────── */
  ring(cx: i32, cy: i32, r: i32): void {
    const a = this.reserve(7);
    if (a < 0) return;
    this.u8(a, OP_RING); this.u16(a + 1, cx); this.u16(a + 3, cy); this.u16(a + 5, r);
  }
  arc(cx: i32, cy: i32, r: i32, ang0: i32, ang1: i32): void {
    const a = this.reserve(11);
    if (a < 0) return;
    this.u8(a, OP_ARC);
    this.u16(a + 1, cx); this.u16(a + 3, cy); this.u16(a + 5, r);
    this.u16(a + 7, ang0); this.u16(a + 9, ang1);
  }
  ellipse(cx: i32, cy: i32, rx: i32, ry: i32): void {
    const a = this.reserve(9);
    if (a < 0) return;
    this.u8(a, OP_ELLIPSE);
    this.u16(a + 1, cx); this.u16(a + 3, cy); this.u16(a + 5, rx); this.u16(a + 7, ry);
  }
  penRect(x: i32, y: i32, w: i32, h: i32): void {
    const a = this.reserve(9);
    if (a < 0) return;
    this.u8(a, OP_PEN_RECT);
    this.u16(a + 1, x); this.u16(a + 3, y); this.u16(a + 5, w); this.u16(a + 7, h);
  }
  penDisc(cx: i32, cy: i32, r: i32): void {
    const a = this.reserve(7);
    if (a < 0) return;
    this.u8(a, OP_PEN_DISC);
    this.u16(a + 1, cx); this.u16(a + 3, cy); this.u16(a + 5, r);
  }

  /* A vertex blob is i16 x + i16 y = four LE bytes per vertex, count first. */
  private vertices(a: i32, xy: Uint8Array, count: i32): bool {
    for (let i: i32 = 0; i < count * 4; i++) this.frame[a + i] = xy[i];
    return true;
  }

  polygon(xy: Uint8Array, count: i32): void {
    if (count < 0 || count > 255 || xy.length < count * 4) return;
    const a = this.reserve(2 + count * 4);
    if (a < 0) return;
    this.u8(a, OP_POLYGON); this.u8(a + 1, count);
    this.vertices(a + 2, xy, count);
  }

  curve(kind: i32, closed: i32, tol: i32, pts: Uint8Array, count: i32): void {
    if (count < 0 || count > 255 || pts.length < count * 4) return;
    const a = this.reserve(5 + count * 4);
    if (a < 0) return;
    this.u8(a, OP_CURVE);
    this.u8(a + 1, kind); this.u8(a + 2, closed); this.u8(a + 3, tol);
    this.u8(a + 4, count);
    this.vertices(a + 5, pts, count);
  }

  /* ── extension ops ──────────────────────────────────────────────────── */
  /* Table order, ops.json `font_face`: u8 font, u8 flags, u16 weight,
   * u8 fallback, u8 n, blob name. One declaration per segment is the
   * caller's decision; this emitter only writes the fields it is given. */
  fontFace(font: i32, flags: i32, weight: i32, fallback: i32,
           name: Uint8Array, n: i32, from: i32 = 0): void {
    if (n < 0 || n > 255 || !this.blobFits(name, n, from)) return;
    const a = this.reserve(7 + n);
    if (a < 0) return;
    this.u8(a, OP_FONT_FACE);
    this.u8(a + 1, font); this.u8(a + 2, flags);
    this.u16(a + 3, weight); this.u8(a + 5, fallback);
    this.u8(a + 6, n);
    this.blob(a + 7, name, n, from);
  }

  /* Table order, ops.json `text_angle`: i16 x, i16 y, u8 font, u8 size,
   * u16 colour, i16 angle_bam16, u8 n, blob utf8. `text` (0x06) keeps its
   * exact payload; this is the additive rotated-intent op. */
  textAngle(x: i32, y: i32, font: i32, size: i32, colour: u16, angle: i32,
            utf8: Uint8Array, n: i32, from: i32 = 0): void {
    if (n < 0 || n > 255 || !this.blobFits(utf8, n, from)) return;
    const a = this.reserve(12 + n);
    if (a < 0) return;
    this.u8(a, OP_TEXT_ANGLE);
    this.u16(a + 1, x); this.u16(a + 3, y);
    this.u8(a + 5, font); this.u8(a + 6, size);
    this.u16(a + 7, <i32>colour); this.u16(a + 9, angle);
    this.u8(a + 11, n);
    this.blob(a + 12, utf8, n, from);
  }

  textStyled(x: i32, y: i32, font: i32, size: i32, align: i32, slot: i32,
             colour: u16, utf8: Uint8Array, n: i32, from: i32 = 0): void {
    if (n < 0 || n > 255 || !this.blobFits(utf8, n, from)) return;
    const a = this.reserve(12 + n);
    if (a < 0) return;
    this.blob(a + 12, utf8, n, from);
    this.u8(a, OP_TEXT_STYLED);
    this.u16(a + 1, x); this.u16(a + 3, y);
    this.u8(a + 5, font); this.u8(a + 6, size);
    this.u8(a + 7, align); this.u8(a + 8, slot);
    this.u16(a + 9, <i32>colour);
    this.u8(a + 11, n);
  }

  paletteSet(r0: i32, g0: i32, b0: i32, r1: i32, g1: i32, b1: i32,
             r2: i32, g2: i32, b2: i32): void {
    const a = this.reserve(10);
    if (a < 0) return;
    this.u8(a, OP_PALETTE_SET);
    this.u8(a + 1, r0); this.u8(a + 2, g0); this.u8(a + 3, b0);
    this.u8(a + 4, r1); this.u8(a + 5, g1); this.u8(a + 6, b1);
    this.u8(a + 7, r2); this.u8(a + 8, g2); this.u8(a + 9, b2);
  }

  lineRgba(x0: i32, y0: i32, x1: i32, y1: i32, c: Color): void {
    const a = this.reserve(13);
    if (a < 0) return;
    this.u8(a, OP_LINE_RGBA);
    this.u16(a + 1, x0); this.u16(a + 3, y0);
    this.u16(a + 5, x1); this.u16(a + 7, y1);
    this.u8(a + 9, c.r); this.u8(a + 10, c.g); this.u8(a + 11, c.b); this.u8(a + 12, c.a);
  }

  rectOutlineRgba(x: i32, y: i32, w: i32, h: i32, t: i32, c: Color): void {
    const a = this.reserve(14);
    if (a < 0) return;
    this.u8(a, OP_RECT_OUTLINE_RGBA);
    this.u16(a + 1, x); this.u16(a + 3, y);
    this.u16(a + 5, w); this.u16(a + 7, h);
    this.u8(a + 9, t);
    this.u8(a + 10, c.r); this.u8(a + 11, c.g); this.u8(a + 12, c.b); this.u8(a + 13, c.a);
  }

  pointRgba(x: i32, y: i32, c: Color): void {
    const a = this.reserve(9);
    if (a < 0) return;
    this.u8(a, OP_POINT_RGBA);
    this.u16(a + 1, x); this.u16(a + 3, y);
    this.u8(a + 5, c.r); this.u8(a + 6, c.g); this.u8(a + 7, c.b); this.u8(a + 8, c.a);
  }

  coverageBlit(x: i32, y: i32, w: i32, h: i32, stride: i32, n: i32,
               c: Color, cov: Uint8Array, from: i32 = 0): void {
    if (n < 0 || !this.blobFits(cov, n, from)) return;
    const a = this.reserve(17 + n);
    if (a < 0) return;
    this.u8(a, OP_COVERAGE_BLIT);
    this.u16(a + 1, x); this.u16(a + 3, y);
    this.u16(a + 5, w); this.u16(a + 7, h);
    this.u16(a + 9, stride); this.u16(a + 11, n);
    this.u8(a + 13, c.r); this.u8(a + 14, c.g); this.u8(a + 15, c.b); this.u8(a + 16, c.a);
    this.blob(a + 17, cov, n, from);
  }

  /* ── resource streaming and image draws (gyrfalcon 0.12.0) ────────────
   * The LOD payload is NOT on the wire as a blob of art: a caller streams it
   * into its own gfx_res_store and these ops name the id. A chunk's blob is
   * the one exception (0x81), and its length is checked BEFORE reserve().
   */
  resourceDeclare(res: i32, kind: i32, lod: i32, w: i32, h: i32,
                  fmt: i32, bytes: u32): void {
    const a = this.reserve(14);
    if (a < 0) return;
    this.u8(a, OP_RES_DECLARE);
    this.u16(a + 1, res); this.u8(a + 3, kind); this.u8(a + 4, lod);
    this.u16(a + 5, w); this.u16(a + 7, h); this.u8(a + 9, fmt);
    this.u32(a + 10, bytes);
  }

  resourceChunk(res: i32, offset: u32, data: Uint8Array, n: i32,
                from: i32 = 0): void {
    if (n < 0 || n > 0xffff || !this.blobFits(data, n, from)) return;
    const a = this.reserve(9 + n);
    if (a < 0) return;
    this.u8(a, OP_RES_CHUNK);
    this.u16(a + 1, res); this.u32(a + 3, offset); this.u16(a + 7, n);
    this.blob(a + 9, data, n, from);
  }

  resourceCommit(res: i32, crc32: u32): void {
    const a = this.reserve(7);
    if (a < 0) return;
    this.u8(a, OP_RES_COMMIT);
    this.u16(a + 1, res); this.u32(a + 3, crc32);
  }

  /* ops.json's `res_evict`: one u16 res. No existing emitter's bytes move; a
   * page that owns a caller store can drop an id before restreaming it. */
  resourceEvict(res: i32): void {
    const a = this.reserve(3);
    if (a < 0) return;
    this.u8(a, OP_RES_EVICT);
    this.u16(a + 1, res);
  }

  /* Field order is ops.json's: res, x, y, w, h then angle/flags for sprite,
   * flags/dither/alpha for both. Earlier pages emit no new byte. */
  sprite(res: i32, x: i32, y: i32, w: i32, h: i32, angle: i32, flags: i32,
         dither: i32, alpha: i32): void {
    const a = this.reserve(16);
    if (a < 0) return;
    this.u8(a, OP_SPRITE);
    this.u16(a + 1, res);
    this.u16(a + 3, x); this.u16(a + 5, y);
    this.u16(a + 7, w); this.u16(a + 9, h); this.u16(a + 11, angle);
    this.u8(a + 13, flags); this.u8(a + 14, dither); this.u8(a + 15, alpha);
  }

  imageDraw(res: i32, x: i32, y: i32, w: i32, h: i32, flags: i32,
            dither: i32, alpha: i32): void {
    const a = this.reserve(14);
    if (a < 0) return;
    this.u8(a, OP_IMAGE);
    this.u16(a + 1, res);
    this.u16(a + 3, x); this.u16(a + 5, y);
    this.u16(a + 7, w); this.u16(a + 9, h);
    this.u8(a + 11, flags); this.u8(a + 12, dither); this.u8(a + 13, alpha);
  }
}

/* The wire's pixels-independent colour record; never allocated per call in
 * this module (the Graphics record owns one of each). */
export class Color {
  r: u8;
  g: u8;
  b: u8;
  a: u8;

  constructor(r: i32 = 0, g: i32 = 0, b: i32 = 0, a: i32 = 255) {
    this.r = <u8>r;
    this.g = <u8>g;
    this.b = <u8>b;
    this.a = <u8>a;
  }
}
