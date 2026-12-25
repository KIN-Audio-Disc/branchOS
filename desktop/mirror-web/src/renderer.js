/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN Connect Mirror — KDP v8 software rasteriser.
 *
 * Port of desktop/kdp_client.c (render state, resources, clip, 16.16 geometry
 * transform, fixed-point gradients, 5x7 substitute face, RGB565 compositing).
 * Ground truth: the committed golden PPMs in tests/fixtures/kdp_v4/golden/.
 * The round mask is applied by the caller (compositor's concern, not here).
 */

import {
  BLEND_SRC, CANVAS_HEIGHT, CANVAS_PIXELS, CANVAS_WIDTH, FONT_FLAG_SYNC_MASK,
  OP, RES_FMT_RGB565, RES_FMT_RGB565A, RES_KIND_IMAGE, STYLE_FILL_ON,
  STYLE_STROKE_ON, STYLE_TEXT_STROKE_ON, SYNC_FONT_ID, TEXT_EM_Q8_MIN, crc32,
  rgb565, u16,
} from './wire.js';

const FX_ONE = 1 << 16;
const FX_HALF = 1n << 15n;
const IDENTITY = [FX_ONE, 0, 0, 0, FX_ONE, 0, 0, 0, FX_ONE];
const MAX_RESOURCES = 256;
const MAX_LODS = 4;
const MAX_FONTS = 16;
const MAX_RESOURCE_BYTES = 256 * 1024;

/* Public-domain font8x5: column-major, bit 0 = top row (desktop/kdp_client.c). */
const FONT5X7 = [
  [0x00, 0x00, 0x00, 0x00, 0x00], [0x00, 0x00, 0x5f, 0x00, 0x00], [0x00, 0x07, 0x00, 0x07, 0x00],
  [0x14, 0x7f, 0x14, 0x7f, 0x14], [0x24, 0x2a, 0x7f, 0x2a, 0x12], [0x23, 0x13, 0x08, 0x64, 0x62],
  [0x36, 0x49, 0x55, 0x22, 0x50], [0x00, 0x05, 0x03, 0x00, 0x00], [0x00, 0x1c, 0x22, 0x41, 0x00],
  [0x00, 0x41, 0x22, 0x1c, 0x00], [0x08, 0x2a, 0x1c, 0x2a, 0x08], [0x08, 0x08, 0x3e, 0x08, 0x08],
  [0x00, 0x50, 0x30, 0x00, 0x00], [0x00, 0x08, 0x08, 0x08, 0x08], [0x00, 0x60, 0x60, 0x00, 0x00],
  [0x20, 0x10, 0x08, 0x04, 0x02], [0x3e, 0x51, 0x49, 0x45, 0x3e], [0x00, 0x42, 0x7f, 0x40, 0x00],
  [0x42, 0x61, 0x51, 0x49, 0x46], [0x21, 0x41, 0x45, 0x4b, 0x31], [0x18, 0x14, 0x12, 0x7f, 0x10],
  [0x27, 0x45, 0x45, 0x45, 0x39], [0x3c, 0x4a, 0x49, 0x49, 0x30], [0x01, 0x71, 0x09, 0x05, 0x03],
  [0x36, 0x49, 0x49, 0x49, 0x36], [0x06, 0x49, 0x49, 0x29, 0x1e], [0x00, 0x36, 0x36, 0x00, 0x00],
  [0x00, 0x56, 0x36, 0x00, 0x00], [0x00, 0x08, 0x14, 0x22, 0x41], [0x14, 0x14, 0x14, 0x14, 0x14],
  [0x41, 0x22, 0x14, 0x08, 0x00], [0x02, 0x01, 0x51, 0x09, 0x06], [0x32, 0x49, 0x79, 0x41, 0x3e],
  [0x7e, 0x11, 0x11, 0x11, 0x7e], [0x7f, 0x49, 0x49, 0x49, 0x36], [0x3e, 0x41, 0x41, 0x41, 0x22],
  [0x7f, 0x41, 0x41, 0x22, 0x1c], [0x7f, 0x49, 0x49, 0x49, 0x41], [0x7f, 0x09, 0x09, 0x01, 0x01],
  [0x3e, 0x41, 0x41, 0x51, 0x32], [0x7f, 0x08, 0x08, 0x08, 0x7f], [0x00, 0x41, 0x7f, 0x41, 0x00],
  [0x20, 0x40, 0x41, 0x3f, 0x01], [0x7f, 0x08, 0x14, 0x22, 0x41], [0x7f, 0x40, 0x40, 0x40, 0x40],
  [0x7f, 0x02, 0x0c, 0x02, 0x7f], [0x7f, 0x04, 0x08, 0x10, 0x7f], [0x3e, 0x41, 0x41, 0x41, 0x3e],
  [0x7f, 0x09, 0x09, 0x09, 0x06], [0x3e, 0x41, 0x41, 0x41, 0x22], [0x7f, 0x09, 0x19, 0x29, 0x46],
  [0x46, 0x49, 0x49, 0x49, 0x31], [0x01, 0x01, 0x7f, 0x01, 0x01], [0x3f, 0x40, 0x40, 0x40, 0x3f],
  [0x1f, 0x20, 0x40, 0x20, 0x1f], [0x3f, 0x40, 0x38, 0x40, 0x3f], [0x63, 0x14, 0x08, 0x14, 0x63],
  [0x07, 0x08, 0x70, 0x08, 0x07], [0x61, 0x51, 0x49, 0x45, 0x43], [0x00, 0x7f, 0x41, 0x41, 0x00],
  [0x02, 0x04, 0x08, 0x10, 0x20], [0x04, 0x02, 0x01, 0x02, 0x04], [0x40, 0x40, 0x40, 0x40, 0x40],
  [0x00, 0x01, 0x02, 0x04, 0x00], [0x20, 0x54, 0x54, 0x54, 0x78], [0x7f, 0x48, 0x44, 0x44, 0x38],
  [0x38, 0x44, 0x44, 0x44, 0x20], [0x38, 0x44, 0x44, 0x48, 0x7f], [0x38, 0x54, 0x54, 0x54, 0x18],
  [0x08, 0x7e, 0x09, 0x01, 0x02], [0x0c, 0x52, 0x52, 0x52, 0x3e], [0x7f, 0x08, 0x04, 0x04, 0x78],
  [0x00, 0x44, 0x7d, 0x40, 0x00], [0x20, 0x40, 0x44, 0x3d, 0x00], [0x7f, 0x10, 0x28, 0x44, 0x00],
  [0x00, 0x41, 0x7f, 0x40, 0x00], [0x7c, 0x04, 0x18, 0x04, 0x78], [0x7c, 0x08, 0x04, 0x04, 0x78],
  [0x38, 0x44, 0x44, 0x44, 0x38], [0x7c, 0x14, 0x14, 0x14, 0x08], [0x08, 0x14, 0x14, 0x18, 0x7c],
  [0x7c, 0x08, 0x04, 0x04, 0x08], [0x48, 0x54, 0x54, 0x54, 0x20], [0x04, 0x3f, 0x44, 0x40, 0x20],
  [0x3c, 0x40, 0x40, 0x20, 0x7c], [0x1c, 0x20, 0x40, 0x20, 0x1c], [0x3c, 0x40, 0x30, 0x40, 0x3c],
  [0x44, 0x28, 0x10, 0x28, 0x44], [0x0c, 0x50, 0x50, 0x50, 0x3c], [0x44, 0x64, 0x54, 0x4c, 0x44],
  [0x00, 0x08, 0x36, 0x41, 0x00], [0x00, 0x00, 0x7f, 0x00, 0x00], [0x00, 0x41, 0x36, 0x08, 0x00],
  [0x08, 0x04, 0x08, 0x10, 0x08],
];

function isqrt64(n) {
  let r = 0n;
  let b = 1n << 62n;
  let v = BigInt.asUintN(64, BigInt(n));
  while (b > v) b >>= 2n;
  while (b !== 0n) {
    if (v >= r + b) {
      v -= r + b;
      r = (r >> 1n) + b;
    } else {
      r >>= 1n;
    }
    b >>= 2n;
  }
  return Number(r);
}

function gcd(a, b) {
  a = Math.abs(a);
  b = Math.abs(b);
  while (b !== 0) {
    const t = a % b;
    a = b;
    b = t;
  }
  return a;
}

function blendRgb565(src, dst, alpha) {
  const inv = 255 - alpha;
  const sr = (src >> 11) & 0x1f, sg = (src >> 5) & 0x3f, sb = src & 0x1f;
  const dr = (dst >> 11) & 0x1f, dg = (dst >> 5) & 0x3f, db = dst & 0x1f;
  const r = Math.trunc((sr * alpha + dr * inv) / 255);
  const g = Math.trunc((sg * alpha + dg * inv) / 255);
  const b = Math.trunc((sb * alpha + db * inv) / 255);
  return (r << 11) | (g << 5) | b;
}

function interpChannel(ca, cb, maxv, frac16) {
  let v = Math.trunc((ca * 65536 + (cb - ca) * frac16 + 32768) / 65536);
  if (v < 0) v = 0;
  else if (v > maxv) v = maxv;
  return v;
}

function stopColour(stops, value) {
  if (stops.length === 0) return 0;
  if (value <= stops[0].pos) return stops[0].colour;
  if (value >= stops[stops.length - 1].pos) return stops[stops.length - 1].colour;
  for (let i = 0; i + 1 < stops.length; i++) {
    const p0 = stops[i].pos, p1 = stops[i + 1].pos;
    if (p0 <= value && value <= p1) {
      if (p1 === p0) return stops[i].colour;
      const frac16 = Math.trunc((value - p0) * 65536 / (p1 - p0));
      const c0 = stops[i].colour, c1 = stops[i + 1].colour;
      const r = interpChannel((c0 >> 11) & 0x1f, (c1 >> 11) & 0x1f, 31, frac16);
      const g = interpChannel((c0 >> 5) & 0x3f, (c1 >> 5) & 0x3f, 63, frac16);
      const b = interpChannel(c0 & 0x1f, c1 & 0x1f, 31, frac16);
      return (r << 11) | (g << 5) | b;
    }
  }
  return stops[stops.length - 1].colour;
}

export class KdpRenderer {
  constructor() {
    this.working = new Uint16Array(CANVAS_PIXELS);
    this.presented = new Uint16Array(CANVAS_PIXELS);
    this.resources = new Array(MAX_RESOURCES).fill(null);
    this.fonts = new Array(MAX_FONTS).fill(null);
    this.stats = {
      text_runs: 0, text_size_skipped: 0, blits_drawn: 0, blits_missed: 0,
      blits_rotated: 0, blits_undecoded: 0, resource_crc_mismatches: 0,
      resources_committed: 0, resources_overflow: 0, font_faces: 0,
      ops_skipped_extension: 0,
    };
    this.resetState();
  }

  resetState() {
    this.clip = { x: 0, y: 0, w: CANVAS_WIDTH, h: CANVAS_HEIGHT };
    this.style = {
      mask: STYLE_FILL_ON,
      fill_r: 0, fill_g: 0, fill_b: 0, fill_a: 255,
      stroke_r: 0, stroke_g: 0, stroke_b: 0, stroke_a: 255,
      text_r: 0, text_g: 0, text_b: 0, text_a: 255,
      stroke_weight: 1, text_stroke_weight: 0, cap: 0, join: 0, blend: BLEND_SRC,
    };
    this.shadow = {
      enable: 0, colour: 0, opacity: 0, reserved: 0,
      angle_bam16: 0, distance_q8: 0, blur_q8: 0, grow_q8: 0,
    };
    this.blendMode = BLEND_SRC;
    this.transform = IDENTITY.slice();
    this.isIdentity = true;
  }

  xfX(x, y) {
    if (this.isIdentity) return x;
    const m = this.transform;
    const v = BigInt(m[0]) * BigInt(x) + BigInt(m[1]) * BigInt(y) + BigInt(m[2]) + FX_HALF;
    return Number(v >> 16n);
  }

  xfY(x, y) {
    if (this.isIdentity) return y;
    const m = this.transform;
    const v = BigInt(m[3]) * BigInt(x) + BigInt(m[4]) * BigInt(y) + BigInt(m[5]) + FX_HALF;
    return Number(v >> 16n);
  }

  scaleX() {
    return Math.trunc((this.transform[0] + 32768) / 65536);
  }

  scaleY() {
    return Math.trunc((this.transform[4] + 32768) / 65536);
  }

  styleFillColour() {
    return rgb565(this.style.fill_r, this.style.fill_g, this.style.fill_b);
  }

  styleStrokeColour() {
    return rgb565(this.style.stroke_r, this.style.stroke_g, this.style.stroke_b);
  }

  styleTextColour() {
    return rgb565(this.style.text_r, this.style.text_g, this.style.text_b);
  }

  putPx(x, y, colour, alpha) {
    if (x < 0 || x >= CANVAS_WIDTH || y < 0 || y >= CANVAS_HEIGHT) return;
    const c = this.clip;
    if (x < c.x || x >= c.x + c.w || y < c.y || y >= c.y + c.h) return;
    const at = y * CANVAS_WIDTH + x;
    if (this.blendMode === BLEND_SRC) {
      this.working[at] = colour;
      return;
    }
    if (alpha <= 0) return;
    if (alpha >= 255) {
      this.working[at] = colour;
      return;
    }
    this.working[at] = blendRgb565(colour, this.working[at], alpha);
  }

  inArc(px, py, cx, cy, r) {
    const dx2 = 2 * px + 1 - 2 * cx;
    const dy2 = 2 * py + 1 - 2 * cy;
    return dx2 * dx2 + dy2 * dy2 <= 4 * r * r;
  }

  inEllipse(px, py, cx, cy, rx, ry) {
    if (rx === ry) return this.inArc(px, py, cx, cy, rx);
    const dx2 = BigInt(2 * px + 1 - 2 * cx);
    const dy2 = BigInt(2 * py + 1 - 2 * cy);
    const rxs = BigInt(rx), rys = BigInt(ry);
    return dx2 * dx2 * rys * rys + dy2 * dy2 * rxs * rxs <= 4n * rxs * rxs * rys * rys;
  }

  drawRect(cmd) {
    let x0 = this.xfX(cmd.x0, cmd.y0);
    let y0 = this.xfY(cmd.x0, cmd.y0);
    let x1 = this.xfX(cmd.x0 + cmd.w, cmd.y0 + cmd.h);
    let y1 = this.xfY(cmd.x0 + cmd.w, cmd.y0 + cmd.h);
    if (x1 < x0) [x0, x1] = [x1, x0];
    if (y1 < y0) [y0, y1] = [y1, y0];
    const colour = this.styleFillColour();
    for (let py = y0; py < y1; py++) {
      for (let px = x0; px < x1; px++) this.putPx(px, py, colour, this.style.fill_a);
    }
  }

  drawRectRound(cmd) {
    let x0 = this.xfX(cmd.x0, cmd.y0);
    let y0 = this.xfY(cmd.x0, cmd.y0);
    let x1 = this.xfX(cmd.x0 + cmd.w, cmd.y0 + cmd.h);
    let y1 = this.xfY(cmd.x0 + cmd.w, cmd.y0 + cmd.h);
    if (x1 < x0) [x0, x1] = [x1, x0];
    if (y1 < y0) [y0, y1] = [y1, y0];
    const sx = this.scaleX(), sy = this.scaleY();
    let r = cmd.radius;
    if (sx === sy) r *= sx;
    if (r < 0) r = 0;
    const cx0 = x0 + r, cy0 = y0 + r, cx1 = x1 - 1 - r, cy1 = y1 - 1 - r;
    const colour = this.styleFillColour();
    for (let py = y0; py < y1; py++) {
      for (let px = x0; px < x1; px++) {
        let inside;
        if (px < cx0 && py < cy0) inside = this.inArc(px, py, cx0, cy0, r);
        else if (px > cx1 && py < cy0) inside = this.inArc(px, py, cx1, cy0, r);
        else if (px < cx0 && py > cy1) inside = this.inArc(px, py, cx0, cy1, r);
        else if (px > cx1 && py > cy1) inside = this.inArc(px, py, cx1, cy1, r);
        else inside = true;
        if (inside) this.putPx(px, py, colour, this.style.fill_a);
      }
    }
  }

  drawEllipse(cmd) {
    const cx = this.xfX(cmd.cx, cmd.cy);
    const cy = this.xfY(cmd.cx, cmd.cy);
    const sx = this.scaleX(), sy = this.scaleY();
    let rx = cmd.rx, ry = cmd.ry;
    if (sx === sy) { rx *= sx; ry *= sy; }
    if (rx < 0) rx = 0;
    if (ry < 0) ry = 0;
    const y0 = Math.max(0, cy - ry), y1 = Math.min(CANVAS_HEIGHT, cy + ry + 1);
    const x0 = Math.max(0, cx - rx), x1 = Math.min(CANVAS_WIDTH, cx + rx + 1);
    const colour = this.styleFillColour();
    for (let py = y0; py < y1; py++) {
      for (let px = x0; px < x1; px++) {
        if (this.inEllipse(px, py, cx, cy, rx, ry)) {
          this.putPx(px, py, colour, this.style.fill_a);
        }
      }
    }
  }

  bresenhamPut(x0, y0, x1, y1, colour) {
    const dx = Math.abs(x1 - x0);
    const sx = x0 < x1 ? 1 : -1;
    const dy = -Math.abs(y1 - y0);
    const sy = y0 < y1 ? 1 : -1;
    let err = dx + dy;
    let x = x0, y = y0;
    for (;;) {
      this.putPx(x, y, colour, this.style.stroke_a);
      if (x === x1 && y === y1) break;
      const e2 = 2 * err;
      if (e2 >= dy) { err += dy; x += sx; }
      if (e2 <= dx) { err += dx; y += sy; }
    }
  }

  drawLine(cmd) {
    const x0 = this.xfX(cmd.x0, cmd.y0);
    const y0 = this.xfY(cmd.x0, cmd.y0);
    const x1 = this.xfX(cmd.x1, cmd.y1);
    const y1 = this.xfY(cmd.x1, cmd.y1);
    const dx = x1 - x0, dy = y1 - y0;
    const g = gcd(dx, dy);
    const colour = this.styleStrokeColour();
    if (g === 0) {
      this.putPx(x0, y0, colour, this.style.stroke_a);
      return;
    }
    const pxs = -(dy / g), pys = dx / g;
    const width = this.style.stroke_weight < 1 ? 1 : this.style.stroke_weight;
    for (let k = -Math.trunc((width - 1) / 2); k <= Math.trunc(width / 2); k++) {
      this.bresenhamPut(x0 + k * pxs, y0 + k * pys, x1 + k * pxs, y1 + k * pys, colour);
    }
  }

  drawTriangle(cmd) {
    let x0 = this.xfX(cmd.x0, cmd.y0), y0 = this.xfY(cmd.x0, cmd.y0);
    let x1 = this.xfX(cmd.x1, cmd.y1), y1 = this.xfY(cmd.x1, cmd.y1);
    let x2 = this.xfX(cmd.x2, cmd.y2), y2 = this.xfY(cmd.x2, cmd.y2);
    const area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (area === 0) return;
    if (area < 0) {
      [x1, x2] = [x2, x1];
      [y1, y2] = [y2, y1];
    }
    const minx = Math.max(0, Math.min(x0, x1, x2));
    const maxx = Math.min(CANVAS_WIDTH - 1, Math.max(x0, x1, x2));
    const miny = Math.max(0, Math.min(y0, y1, y2));
    const maxy = Math.min(CANVAS_HEIGHT - 1, Math.max(y0, y1, y2));
    const colour = this.styleFillColour();
    for (let py = miny; py <= maxy; py++) {
      for (let px = minx; px <= maxx; px++) {
        const e0 = (x1 - x0) * (2 * py + 1 - 2 * y0) - (y1 - y0) * (2 * px + 1 - 2 * x0);
        const e1 = (x2 - x1) * (2 * py + 1 - 2 * y1) - (y2 - y1) * (2 * px + 1 - 2 * x1);
        const e2 = (x0 - x2) * (2 * py + 1 - 2 * y2) - (y0 - y2) * (2 * px + 1 - 2 * x2);
        if (e0 >= 0 && e1 >= 0 && e2 >= 0) this.putPx(px, py, colour, this.style.fill_a);
      }
    }
  }

  drawGradientLinear(cmd) {
    const x0 = this.xfX(cmd.x0, cmd.y0), y0 = this.xfY(cmd.x0, cmd.y0);
    const x1 = this.xfX(cmd.x1, cmd.y1), y1 = this.xfY(cmd.x1, cmd.y1);
    const vx = x1 - x0, vy = y1 - y0;
    const den = BigInt(vx) * BigInt(vx) + BigInt(vy) * BigInt(vy);
    const c = this.clip;
    for (let py = c.y; py < c.y + c.h; py++) {
      for (let px = c.x; px < c.x + c.w; px++) {
        let value;
        if (den === 0n) value = 255;
        else {
          const num = BigInt(px - x0) * BigInt(vx) + BigInt(py - y0) * BigInt(vy);
          if (num < 0n) value = 0;
          else if (num > den) value = 255;
          else value = Number((num * 255n) / den);
        }
        this.putPx(px, py, stopColour(cmd.stops, value), this.style.fill_a);
      }
    }
  }

  drawGradientRadial(cmd) {
    const cx = this.xfX(cmd.cx, cmd.cy), cy = this.xfY(cmd.cx, cmd.cy);
    const r = Math.max(0, cmd.r);
    const r2 = BigInt(2 * r) * BigInt(2 * r);
    const c = this.clip;
    for (let py = c.y; py < c.y + c.h; py++) {
      for (let px = c.x; px < c.x + c.w; px++) {
        const dx2 = BigInt(2 * px + 1 - 2 * cx);
        const dy2 = BigInt(2 * py + 1 - 2 * cy);
        const d2 = dx2 * dx2 + dy2 * dy2;
        let value;
        if (r === 0 || d2 >= r2) value = 255;
        else value = isqrt64((d2 * 65025n) / r2);
        this.putPx(px, py, stopColour(cmd.stops, value), this.style.fill_a);
      }
    }
  }

  findResource(res) {
    if (res >= MAX_RESOURCES) return null;
    if (!this.resources[res]) this.resources[res] = { inUse: true, streamingLod: 0, lods: new Array(MAX_LODS).fill(null) };
    return this.resources[res];
  }

  findAtlas(font) {
    if (font >= MAX_RESOURCES || !this.resources[font]) return null;
    for (let lod = MAX_LODS - 1; lod >= 0; lod--) {
      const e = this.resources[font].lods[lod];
      if (e && e.inUse && e.committed) return e;
    }
    return null;
  }

  putGlyphPx(x, y, face, alpha) {
    if ((this.style.mask & STYLE_TEXT_STROKE_ON) !== 0 && this.style.text_stroke_weight > 0) {
      for (let dy = -1; dy <= 1; dy++) {
        for (let dx = -1; dx <= 1; dx++) {
          if (dx !== 0 || dy !== 0) {
            this.putPx(x + dx, y + dy, this.styleTextColour(), this.style.text_a);
          }
        }
      }
    }
    if ((this.style.mask & STYLE_FILL_ON) !== 0) this.putPx(x, y, face, alpha);
  }

  drawTextAtlas(cmd, atlas) {
    if (atlas.format !== RES_FMT_RGB565A) return;
    const sx = this.scaleX(), sy = this.scaleY();
    const gx = this.xfX(cmd.x0, cmd.y0), gy = this.xfY(cmd.x0, cmd.y0);
    const sw = atlas.width, sh = atlas.height;
    const alphaPlane = atlas.data.subarray(sw * sh * 2);
    const gw = 5 * sx, gh = 7 * sy;
    for (let ci = 0; ci < cmd.data_len; ci++) {
      const ch = cmd.data[ci];
      if (ch < 0x20) continue;
      const idx = ch - 0x20;
      const col0 = (idx * 5) % sw;
      const row0 = Math.floor((idx * 5) / sw) * 7;
      const ox = gx + ci * 6 * sx;
      for (let py = 0; py < gh; py++) {
        const dyp = sy !== 0 ? Math.floor(py / sy) : 0;
        if (dyp >= 7) continue;
        for (let px = 0; px < gw; px++) {
          const dxp = sx !== 0 ? Math.floor(px / sx) : 0;
          if (dxp >= 5) continue;
          const ax = col0 + dxp, ay = row0 + dyp;
          if (ax >= sw || ay >= sh) continue;
          const a = alphaPlane[ay * sw + ax];
          if (a === 0) continue;
          this.putGlyphPx(ox + px, gy + py, this.styleFillColour(), a);
        }
      }
    }
  }

  drawTextSubstitute(cmd) {
    if (cmd.em_q8 < TEXT_EM_Q8_MIN) {
      this.stats.text_size_skipped++;
      return;
    }
    const sx = this.scaleX(), sy = this.scaleY();
    if (sx <= 0 || sy <= 0) return;
    for (let i = 0; i < cmd.data_len; i++) {
      const byte = cmd.data[i];
      const gx = this.xfX(cmd.x0 + i * 6, cmd.y0);
      const gy = this.xfY(cmd.x0 + i * 6, cmd.y0);
      if (byte < 0x20 || byte > 0x7e) {
        for (let py = 0; py < 7 * sy; py++) {
          for (let px = 0; px < 3 * sx; px++) {
            this.putGlyphPx(gx + px, gy + py, this.styleFillColour(), this.style.fill_a);
          }
        }
        continue;
      }
      const glyph = FONT5X7[byte - 0x20];
      for (let col = 0; col < 5; col++) {
        for (let row = 0; row < 7; row++) {
          if (((glyph[col] >> row) & 1) !== 0) {
            for (let dy = 0; dy < sy; dy++) {
              for (let dx = 0; dx < sx; dx++) {
                this.putGlyphPx(gx + col * sx + dx, gy + row * sy + dy,
                                this.styleFillColour(), this.style.fill_a);
              }
            }
          }
        }
      }
    }
  }

  drawBlit(cmd) {
    if (cmd.img_angle_bam16 !== 0 || cmd.img_flags !== 0 || cmd.dither !== 0) {
      this.stats.blits_rotated++;
      return;
    }
    let best = null;
    if (cmd.res < MAX_RESOURCES && this.resources[cmd.res]) {
      for (let lod = MAX_LODS - 1; lod >= 0; lod--) {
        const e = this.resources[cmd.res].lods[lod];
        if (e && e.inUse && e.committed) { best = e; break; }
      }
    }
    if (best == null) { this.stats.blits_missed++; return; }
    if (best.kind !== RES_KIND_IMAGE) return;
    if (best.format !== RES_FMT_RGB565 && best.format !== RES_FMT_RGB565A) {
      this.stats.blits_undecoded++;
      return;
    }
    this.stats.blits_drawn++;
    const x0 = this.xfX(cmd.x0, cmd.y0), y0 = this.xfY(cmd.x0, cmd.y0);
    const x1 = this.xfX(cmd.x0 + cmd.w, cmd.y0 + cmd.h);
    const y1 = this.xfY(cmd.x0 + cmd.w, cmd.y0 + cmd.h);
    const dw = x1 - x0, dh = y1 - y0;
    if (dw <= 0 || dh <= 0) return;
    const sw = best.width, sh = best.height;
    const src = best.data;
    const alphaPlane = src.subarray(sw * sh * 2);
    const py0 = Math.max(0, y0), py1 = Math.min(CANVAS_HEIGHT, y1);
    for (let py = py0; py < py1; py++) {
      const sy = Math.floor(((py - y0) * sh) / dh);
      if (sy >= sh) continue;
      for (let px = Math.max(0, x0); px < x1 && px < CANVAS_WIDTH; px++) {
        const sx = Math.floor(((px - x0) * sw) / dw);
        if (sx >= sw) continue;
        const i = sy * sw + sx;
        const pixel = u16(src, i * 2);
        const effective = best.format === RES_FMT_RGB565A
          ? Math.floor((alphaPlane[i] * cmd.alpha) / 255) : cmd.alpha;
        if (effective === 0) continue;
        this.putPx(px, py, pixel, effective);
      }
    }
  }

  handleResourceDeclare(cmd) {
    if (cmd.lod >= MAX_LODS || cmd.byte_length > MAX_RESOURCE_BYTES) {
      this.stats.resources_overflow++;
      return;
    }
    const resource = this.findResource(cmd.res);
    if (!resource) return;
    resource.lods[cmd.lod] = {
      inUse: true, data: new Uint8Array(Math.max(0, cmd.byte_length)),
      byte_length: cmd.byte_length, kind: cmd.kind, format: cmd.fmt,
      width: cmd.w, height: cmd.h, lod: cmd.lod, data_filled: 0,
      crc32: 0, committed: false,
    };
    resource.streamingLod = cmd.lod;
  }

  handleResourceChunk(cmd) {
    const resource = this.resources[cmd.res];
    if (!resource) return;
    const entry = resource.lods[resource.streamingLod];
    if (!entry || cmd.offset >= entry.byte_length) return;
    const copy = Math.min(cmd.data_len, entry.byte_length - cmd.offset);
    entry.data.set(cmd.data.subarray(0, copy), cmd.offset);
    entry.data_filled = Math.max(entry.data_filled, cmd.offset + copy);
  }

  handleResourceCommit(cmd) {
    const resource = this.resources[cmd.res];
    if (!resource) return;
    const entry = resource.lods[resource.streamingLod];
    if (!entry || entry.data_filled !== entry.byte_length) return;
    if (crc32(entry.data) !== cmd.crc32) {
      this.stats.resource_crc_mismatches++;
      return;
    }
    entry.crc32 = cmd.crc32;
    entry.committed = true;
    this.stats.resources_committed++;
  }

  handleResourceEvict(cmd) {
    if (this.resources[cmd.res]) {
      this.resources[cmd.res] = null;
    }
  }

  handleFontFace(cmd) {
    for (let i = 0; i < MAX_FONTS; i++) {
      if (this.fonts[i] && this.fonts[i].font_id === cmd.font) this.fonts[i] = null;
    }
    for (let i = 0; i < MAX_FONTS; i++) {
      if (!this.fonts[i]) {
        this.fonts[i] = {
          font_id: cmd.font, flags: cmd.flags, weight: cmd.weight,
          fallback: cmd.fallback,
          family: cmd.data ? new TextDecoder().decode(cmd.data) : '',
        };
        break;
      }
    }
    this.stats.font_faces++;
  }

  isSyncFontFace(cmd) {
    return cmd.opcode === OP.FONT_FACE && cmd.font === SYNC_FONT_ID &&
      (cmd.flags & FONT_FLAG_SYNC_MASK) !== 0;
  }

  renderCmds(commands) {
    for (const cmd of commands) {
      switch (cmd.opcode) {
        case OP.CLEAR:
          this.working.fill(cmd.colour);
          break;
        case OP.CLIP: {
          let nx0 = cmd.x0, ny0 = cmd.y0;
          let nx1 = cmd.x0 + cmd.w, ny1 = cmd.y0 + cmd.h;
          const c = this.clip;
          nx0 = Math.max(nx0, c.x);
          ny0 = Math.max(ny0, c.y);
          nx1 = Math.min(nx1, c.x + c.w);
          ny1 = Math.min(ny1, c.y + c.h);
          if (nx1 < nx0 || ny1 < ny0) this.clip = { x: nx0, y: ny0, w: 0, h: 0 };
          else this.clip = { x: nx0, y: ny0, w: nx1 - nx0, h: ny1 - ny0 };
          break;
        }
        case OP.CLIP_RESET:
          this.clip = { x: 0, y: 0, w: CANVAS_WIDTH, h: CANVAS_HEIGHT };
          break;
        case OP.STYLE:
          this.style = cmd.style;
          this.blendMode = cmd.style.blend;
          break;
        case OP.TEXT_SHADOW:
          this.shadow = cmd.shadow;
          break;
        case OP.TRANSFORM:
          this.transform = cmd.matrix.slice();
          this.isIdentity = this.transform.every((v, i) => v === IDENTITY[i]);
          break;
        case OP.TRANSFORM_RESET:
          this.transform = IDENTITY.slice();
          this.isIdentity = true;
          break;
        case OP.RECT:
          if ((this.style.mask & STYLE_FILL_ON) !== 0) {
            if (cmd.radius !== 0) this.drawRectRound(cmd);
            else this.drawRect(cmd);
          }
          break;
        case OP.ELLIPSE:
          if ((this.style.mask & STYLE_FILL_ON) !== 0) this.drawEllipse(cmd);
          break;
        case OP.LINE:
          if ((this.style.mask & STYLE_STROKE_ON) !== 0) this.drawLine(cmd);
          break;
        case OP.TRIANGLE:
          if ((this.style.mask & STYLE_FILL_ON) !== 0) this.drawTriangle(cmd);
          break;
        case OP.GRADIENT_LINEAR:
          if ((this.style.mask & STYLE_FILL_ON) !== 0) this.drawGradientLinear(cmd);
          break;
        case OP.GRADIENT_RADIAL:
          if ((this.style.mask & STYLE_FILL_ON) !== 0) this.drawGradientRadial(cmd);
          break;
        case OP.TEXT: {
          this.stats.text_runs++;
          const atlas = this.findAtlas(cmd.font);
          if (atlas) this.drawTextAtlas(cmd, atlas);
          else this.drawTextSubstitute(cmd);
          break;
        }
        case OP.IMAGE:
          this.drawBlit(cmd);
          break;
        case OP.RES_DECLARE:
          this.handleResourceDeclare(cmd);
          break;
        case OP.RES_CHUNK:
          this.handleResourceChunk(cmd);
          break;
        case OP.RES_COMMIT:
          this.handleResourceCommit(cmd);
          break;
        case OP.RES_EVICT:
          this.handleResourceEvict(cmd);
          break;
        case OP.FONT_FACE:
          if (!this.isSyncFontFace(cmd)) this.handleFontFace(cmd);
          break;
        case OP.INPUT_DESC:
          this.input_encoders = cmd.input_encoders;
          this.input_buttons = cmd.input_buttons;
          this.input_flags = cmd.input_flags;
          this.input_resolution = cmd.input_resolution;
          break;
        case OP.INPUT_STATE:
          this.echo_enc = cmd.input_encoders;
          this.echo_position = cmd.input_position;
          this.echo_pressed = cmd.input_pressed;
          this.echo_last_seq = cmd.input_last_seq;
          break;
        case OP.END_FRAME:
          break;
        default:
          this.stats.ops_skipped_extension++;
          break;
      }
    }
  }

  present(commands, checkpoint = false) {
    if (checkpoint) this.working.fill(0);
    else this.working.set(this.presented);
    this.resetState();
    this.renderCmds(commands);
    this.presented.set(this.working);
  }
}

/* RGB565 canvas -> P6 PPM RGB888 via 5/6/5 -> 8/8/8 bit replication. */
export function canvasToRgb888(pixels) {
  const out = new Uint8Array(CANVAS_PIXELS * 3);
  for (let i = 0; i < CANVAS_PIXELS; i++) {
    const r5 = (pixels[i] >> 11) & 0x1f;
    const g6 = (pixels[i] >> 5) & 0x3f;
    const b5 = pixels[i] & 0x1f;
    out[i * 3] = (r5 << 3) | (r5 >> 2);
    out[i * 3 + 1] = (g6 << 2) | (g6 >> 4);
    out[i * 3 + 2] = (b5 << 3) | (b5 >> 2);
  }
  return out;
}

/* Compositor's inscribed-circle mask (docs/KDP.md §3.2, tools/kdp_parity.py):
 * dx = 2*x - 238, dy = 2*y - 238; inside iff dx*dx + dy*dy <= 240*240. */
export function insideRoundMask(x, y) {
  const dx = 2 * x - 238;
  const dy = 2 * y - 238;
  return dx * dx + dy * dy <= 240 * 240;
}

export function applyRoundMaskRgb888(rgb) {
  for (let y = 0; y < CANVAS_HEIGHT; y++) {
    for (let x = 0; x < CANVAS_WIDTH; x++) {
      if (!insideRoundMask(x, y)) {
        const i = (y * CANVAS_WIDTH + x) * 3;
        rgb[i] = rgb[i + 1] = rgb[i + 2] = 0;
      }
    }
  }
  return rgb;
}

/* Convenience for the browser canvas: RGB565 -> ImageData (opaque, round mask). */
export function canvasToImageData(pixels) {
  const rgb = applyRoundMaskRgb888(canvasToRgb888(pixels));
  const out = new Uint8ClampedArray(CANVAS_PIXELS * 4);
  for (let i = 0; i < CANVAS_PIXELS; i++) {
    out[i * 4] = rgb[i * 3];
    out[i * 4 + 1] = rgb[i * 3 + 1];
    out[i * 4 + 2] = rgb[i * 3 + 2];
    out[i * 4 + 3] = 255;
  }
  return out;
}
