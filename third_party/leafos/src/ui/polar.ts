/* polar.ts — the polar-native coordinate system and region geometry (UI §10).
 *
 * The panel is a disc: native coordinates are (r, angle) with r in Q16.16
 * pixels from the panel centre (120,120) and angle in BAM16 (0 at 12 o'clock,
 * clockwise — the same units as state_core.nav_angle_bam16 and Ring).
 *
 * A PolarRegion is the layout unit: Disc(r), Annulus(r_in,r_out),
 * Sector(r_in,r_out,a0,a1), Cell(ring,sector) or Box(x,y,w,h) — the Cartesian
 * projection used only for rectangular sub-content inside SafeCircle or for
 * the frozen gyrfalcon op edge. All helpers are integer, bounded and reuse
 * scratch result records so a draw never allocates.
 */
import { I32, Angle, BAM16, deg } from "../types";
import { Q16_ONE, bamSinQ16, bamCosQ16 } from "../generated/pins.generated";
import { CENTER_X, CENTER_Y, PANEL, RADIUS, SAFE_RADIUS, safeSquareSide } from "./env";

export const BAM_TURN: I32 = 65536;
export const BAM_HALF: I32 = 32768;

/* Region kinds. Values 10..13 are also stored in ViewNode.hitKind so the
 * node's own geometry record is the painted/hit PolarRegion. */
export const REGION_NONE: I32 = 0;
export const REGION_DISC: I32 = 10;
export const REGION_ANNULUS: I32 = 11;
export const REGION_SECTOR: I32 = 12;
export const REGION_CELL: I32 = 13;
export const REGION_BOX: I32 = 14;

export function isPolarRegionKind(kind: I32): bool {
  return kind >= REGION_DISC && kind <= REGION_CELL;
}

export class PolarPoint {
  x: I32 = 0; /* absolute panel x, Q16.16 */
  y: I32 = 0;
  set(x: I32, y: I32): void { this.x = x; this.y = y; }
}

export class PolarCoord {
  r: I32 = 0;    /* Q16.16 px from panel centre */
  angle: I32 = 0; /* BAM16, 0 at 12 o'clock clockwise */
  set(r: I32, angle: I32): void { this.r = r; this.angle = angle; }
}

export class PolarProposal {
  r_in: I32 = 0;
  r_out: I32 = PANEL << 16;
  a0: I32 = 0;
  a1: I32 = BAM_TURN;
  safeRadius: I32 = SAFE_RADIUS;

  constructor(r_in: I32 = 0, r_out: I32 = PANEL << 16,
              a0: I32 = 0, a1: I32 = BAM_TURN,
              safeRadius: I32 = SAFE_RADIUS) {
    this.r_in = r_in; this.r_out = r_out;
    this.a0 = a0; this.a1 = a1; this.safeRadius = safeRadius;
  }
  set(r_in: I32, r_out: I32, a0: I32, a1: I32, safeRadius: I32): void {
    this.r_in = r_in; this.r_out = r_out;
    this.a0 = a0; this.a1 = a1; this.safeRadius = safeRadius;
  }
}

export class PolarSize {
  radial: I32 = 0; /* radial extent, Q16.16 px */
  span: I32 = 0;   /* angular extent, BAM16 (65536 = full turn) */
  set(radial: I32, span: I32): void { this.radial = radial; this.span = span; }
}

export class PolarRegion {
  kind: I32 = REGION_NONE;
  r_in: I32 = 0;
  r_out: I32 = 0;
  a0: I32 = 0;
  a1: I32 = 0;
  x: I32 = 0;
  y: I32 = 0;
  w: I32 = 0;
  h: I32 = 0;
  ring: I32 = -1;
  sector: I32 = -1;

  setDisc(r: I32): PolarRegion {
    this.kind = REGION_DISC; this.r_in = 0; this.r_out = r;
    this.a0 = 0; this.a1 = BAM_TURN; return this;
  }
  setAnnulus(r_in: I32, r_out: I32): PolarRegion {
    this.kind = REGION_ANNULUS; this.r_in = r_in; this.r_out = r_out;
    this.a0 = 0; this.a1 = BAM_TURN; return this;
  }
  setSector(r_in: I32, r_out: I32, a0: I32, span: I32): PolarRegion {
    this.kind = REGION_SECTOR;
    this.r_in = r_in; this.r_out = r_out;
    this.a0 = angleNormalize(a0);
    this.a1 = this.a0 + (span > BAM_TURN ? BAM_TURN : span);
    return this;
  }
  setCell(r_in: I32, r_out: I32, a0: I32, span: I32,
          ring: I32, sector: I32): PolarRegion {
    this.setSector(r_in, r_out, a0, span);
    this.kind = REGION_CELL;
    this.ring = ring; this.sector = sector;
    return this;
  }
  setBox(x: I32, y: I32, w: I32, h: I32): PolarRegion {
    this.kind = REGION_BOX;
    this.x = x; this.y = y; this.w = w; this.h = h;
    return this;
  }
  copyFrom(src: PolarRegion): void {
    this.kind = src.kind; this.r_in = src.r_in; this.r_out = src.r_out;
    this.a0 = src.a0; this.a1 = src.a1;
    this.x = src.x; this.y = src.y; this.w = src.w; this.h = src.h;
    this.ring = src.ring; this.sector = src.sector;
  }
}

export class PolarCell {
  ring: I32 = 0;
  sector: I32 = 0;
  r_in: I32 = 0;
  r_out: I32 = 0;
  a0: I32 = 0;
  a1: I32 = 0;
  set(ring: I32, sector: I32, r_in: I32, r_out: I32,
      a0: I32, span: I32): void {
    this.ring = ring; this.sector = sector;
    this.r_in = r_in; this.r_out = r_out;
    this.a0 = angleNormalize(a0);
    this.a1 = this.a0 + (span > BAM_TURN ? BAM_TURN : span);
  }
}

export class Box {
  x: I32 = 0; y: I32 = 0; w: I32 = 0; h: I32 = 0;
  set(x: I32, y: I32, w: I32, h: I32): void {
    this.x = x; this.y = y; this.w = w; this.h = h;
  }
}

/* Scratch result records for the value-returning helpers; read before the
 * next helper call (the *Into forms write to caller-owned storage). */
const POINT_SCRATCH: PolarPoint = new PolarPoint();
const COORD_SCRATCH: PolarCoord = new PolarCoord();
const BOX_SCRATCH: Box = new Box();

export function angleNormalize(a: I32): I32 { return a & 0xffff; }

/* Clock angle 0 at 12 o'clock -> standard screen trig angle 0 at 3 o'clock. */
const CLOCK_TO_TRIG: I32 = deg(90);

export function polarToXYInto(rQ16: I32, angleBam16: I32, out: PolarPoint): void {
  const trig: I32 = (angleBam16 - CLOCK_TO_TRIG) & 0xffff;
  const ux: I32 = bamCosQ16(trig);
  const uy: I32 = bamSinQ16(trig);
  out.x = (CENTER_X << 16) + <i32>((<i64>rQ16 * <i64>ux) >> 16);
  out.y = (CENTER_Y << 16) + <i32>((<i64>rQ16 * <i64>uy) >> 16);
}

export function polarToXY(rQ16: I32, angleBam16: I32): PolarPoint {
  polarToXYInto(rQ16, angleBam16, POINT_SCRATCH);
  return POINT_SCRATCH;
}

function isqrt64(v: i64): i64 {
  if (v <= 0) return 0;
  let res: i64 = 0;
  let bit: i64 = <i64>1 << 62;
  while (bit > v) bit >>= 2;
  let rem: i64 = v;
  while (bit != 0) {
    if (rem >= res + bit) {
      rem -= res + bit;
      res = (res >> 1) + bit;
    } else {
      res >>= 1;
    }
    bit >>= 2;
  }
  return res;
}

export function xyToPolarInto(xQ16: I32, yQ16: I32, out: PolarCoord): void {
  const dx: i64 = <i64>xQ16 - <i64>(CENTER_X << 16);
  const dy: i64 = <i64>yQ16 - <i64>(CENTER_Y << 16);
  out.r = <i32>isqrt64(dx * dx + dy * dy);
  if (dx == 0 && dy == 0) { out.angle = 0; return; }
  /* Nearest 256-step BAM table direction (the pin's own table). */
  let best: i64 = -0x7fffffffffffffff - 1;
  let bestIndex: I32 = 0;
  for (let k = 0; k < 256; k++) {
    const t: I32 = k << 8;
    const dot: i64 = dx * <i64>bamCosQ16(t) + dy * <i64>bamSinQ16(t);
    if (dot > best) { best = dot; bestIndex = k; }
  }
  out.angle = ((bestIndex << 8) + CLOCK_TO_TRIG) & 0xffff;
}

export function xyToPolar(xQ16: I32, yQ16: I32): PolarCoord {
  xyToPolarInto(xQ16, yQ16, COORD_SCRATCH);
  return COORD_SCRATCH;
}

/* Length in Q16.16 px along an arc of radius r (Q16) spanning span BAM16. */
const TWO_PI_Q16: i32 = 411775;
export function arcLength(rQ16: I32, spanBam16: I32): I32 {
  const v: i64 = (<i64>rQ16 * <i64>spanBam16 * <i64>TWO_PI_Q16) / <i64>4294967296;
  return <i32>v;
}

/* Straight chord length in Q16.16 px for a radius and angular span. */
export function chord(rQ16: I32, spanBam16: I32): I32 {
  const s: i32 = bamSinQ16(spanBam16 >> 1);
  return <i32>((<i64>2 * <i64>rQ16 * <i64>s) >> 16);
}

function angleInArc(angle: I32, a0: I32, span: I32): bool {
  if (span >= BAM_TURN) return true;
  if (span <= 0) return false;
  const delta: I32 = (angle - a0) & 0xffff;
  return delta < span;
}

export function cellCentreInto(cell: PolarCell, out: PolarPoint): void {
  const span: I32 = cell.a1 - cell.a0;
  const midR: I32 = (cell.r_in + cell.r_out) >> 1;
  polarToXYInto(midR, cell.a0 + (span >> 1), out);
}

export function cellCentre(cell: PolarCell): PolarPoint {
  cellCentreInto(cell, POINT_SCRATCH);
  return POINT_SCRATCH;
}

export function cellContains(cell: PolarCell, angleBam16: I32, radiusQ16: I32): bool {
  if (radiusQ16 < cell.r_in || radiusQ16 > cell.r_out) return false;
  return angleInArc(angleBam16, cell.a0, cell.a1 - cell.a0);
}

export function regionContainsValues(kind: I32, r_in: I32, r_out: I32,
                                    a0: I32, a1: I32,
                                    angleBam16: I32, radiusQ16: I32): bool {
  if (kind == REGION_DISC) {
    return radiusQ16 >= 0 && radiusQ16 <= r_out;
  }
  if (kind == REGION_ANNULUS) {
    return radiusQ16 >= r_in && radiusQ16 <= r_out;
  }
  if (kind == REGION_SECTOR || kind == REGION_CELL) {
    if (radiusQ16 < r_in || radiusQ16 > r_out) return false;
    return angleInArc(angleBam16, a0, a1 - a0);
  }
  return false;
}

export function regionContains(region: PolarRegion, angleBam16: I32,
                               radiusQ16: I32): bool {
  if (region.kind == REGION_BOX) {
    polarToXYInto(radiusQ16, angleBam16, POINT_SCRATCH);
    return pointInBoxValues(region.x, region.y, region.w, region.h,
                            POINT_SCRATCH.x, POINT_SCRATCH.y);
  }
  return regionContainsValues(region.kind, region.r_in, region.r_out,
                              region.a0, region.a1, angleBam16, radiusQ16);
}

export function pointInBoxValues(x: I32, y: I32, w: I32, h: I32,
                                 px: I32, py: I32): bool {
  return px >= x && px < x + w && py >= y && py < y + h;
}
export function pointInBox(box: Box, px: I32, py: I32): bool {
  return pointInBoxValues(box.x, box.y, box.w, box.h, px, py);
}

/** Nearest equally spaced sector (centres at i*BAM/n, 0 at 12 o'clock). */
export function nearestSector(angleBam16: I32, n: I32): I32 {
  if (n <= 0) return 0;
  const step: I32 = BAM_TURN / n;
  const a: I32 = angleBam16 & 0xffff;
  return ((a + (step >> 1)) / step) % n;
}

/** Largest centred square inside radius r, absolute panel Q16 box. */
export function safeBoxInto(radiusPx: I32, out: Box): void {
  const side: I32 = safeSquareSide(radiusPx) << 16;
  const x: I32 = (CENTER_X << 16) - (side >> 1);
  const y: I32 = (CENTER_Y << 16) - (side >> 1);
  out.set(x, y, side, side);
}
export function safeBox(radiusPx: I32): Box {
  safeBoxInto(radiusPx, BOX_SCRATCH);
  return BOX_SCRATCH;
}

/* Project a region to its Cartesian bounding box. */
export function regionToBoxInto(region: PolarRegion, out: Box): void {
  if (region.kind == REGION_BOX) {
    out.set(region.x, region.y, region.w, region.h);
    return;
  }
  if (region.kind == REGION_DISC || region.kind == REGION_ANNULUS) {
    const r: I32 = region.r_out;
    out.set((CENTER_X << 16) - r, (CENTER_Y << 16) - r, r * 2, r * 2);
    return;
  }
  /* Sector/Cell: bounding box of both arc radii at endpoints and the
   * cardinal angles inside the span. */
  const span: I32 = region.a1 - region.a0;
  let minX: I32 = 0x7fffffff;
  let minY: I32 = 0x7fffffff;
  let maxX: I32 = -0x7fffffff - 1;
  let maxY: I32 = -0x7fffffff - 1;
  const pt: PolarPoint = POINT_SCRATCH;
  /* endpoints plus cardinals */
  for (let si = 0; si < 6; si++) {
    let a: I32 = region.a0;
    if (si == 1) a = region.a0 + span;
    else if (si == 2) a = 0;
    else if (si == 3) a = 16384;
    else if (si == 4) a = 32768;
    else if (si == 5) a = 49152;
    if (si >= 2 && !angleInArc(a, region.a0, span)) continue;
    polarToXYInto(region.r_out, a, pt);
    if (pt.x < minX) minX = pt.x; if (pt.x > maxX) maxX = pt.x;
    if (pt.y < minY) minY = pt.y; if (pt.y > maxY) maxY = pt.y;
    if (region.r_in > 0) {
      polarToXYInto(region.r_in, a, pt);
      if (pt.x < minX) minX = pt.x; if (pt.x > maxX) maxX = pt.x;
      if (pt.y < minY) minY = pt.y; if (pt.y > maxY) maxY = pt.y;
    } else {
      const cx = CENTER_X << 16, cy = CENTER_Y << 16;
      if (cx < minX) minX = cx; if (cx > maxX) maxX = cx;
      if (cy < minY) minY = cy; if (cy > maxY) maxY = cy;
    }
  }
  if (minX > maxX) { minX = CENTER_X << 16; maxX = minX; }
  if (minY > maxY) { minY = CENTER_Y << 16; maxY = minY; }
  out.set(minX, minY, maxX - minX, maxY - minY);
}

export function regionToBox(region: PolarRegion): Box {
  regionToBoxInto(region, BOX_SCRATCH);
  return BOX_SCRATCH;
}

/* Factory forms for view construction and tests (calm: call at init). */
export function Disc(r: I32): PolarRegion { return new PolarRegion().setDisc(r); }
export function Annulus(rIn: I32, rOut: I32): PolarRegion {
  return new PolarRegion().setAnnulus(rIn, rOut);
}
export function Sector(rIn: I32, rOut: I32, a0: I32, a1: I32): PolarRegion {
  return new PolarRegion().setSector(rIn, rOut, a0, a1 - a0);
}
export function Cell(rIn: I32, rOut: I32, a0: I32, span: I32,
                     ring: I32, sector: I32): PolarRegion {
  return new PolarRegion().setCell(rIn, rOut, a0, span, ring, sector);
}
export function BoxRegion(x: I32, y: I32, w: I32, h: I32): PolarRegion {
  return new PolarRegion().setBox(x, y, w, h);
}

/* ── PolarGrid ring table + registry (ENV_GRID_RINGS / node.aux) ─────── */

export const POLAR_GRID_RING_MAX: I32 = 4;
export const POLAR_GRID_SPEC_MAX: I32 = 4;

export class PolarGridRing {
  r_in: I32 = 0;  /* Q16.16 */
  r_out: I32 = 0; /* Q16.16 */
  sectors: I32 = 1;
  offset: I32 = 0; /* BAM16 centre of sector 0 */
  set(r_in: I32, r_out: I32, sectors: I32, offset: I32): void {
    this.r_in = r_in; this.r_out = r_out;
    this.sectors = sectors < 1 ? 1 : sectors;
    this.offset = offset & 0xffff;
  }
}

export class PolarGridSpec {
  count: I32 = 0;
  readonly rings: StaticArray<PolarGridRing>;
  constructor() {
    this.rings = new StaticArray<PolarGridRing>(POLAR_GRID_RING_MAX);
    for (let i = 0; i < POLAR_GRID_RING_MAX; i++) this.rings[i] = new PolarGridRing();
  }
  addRing(r_in: I32, r_out: I32, sectors: I32, offset: I32 = 0): i32 {
    if (this.count >= POLAR_GRID_RING_MAX) return -1;
    this.rings[this.count].set(r_in, r_out, sectors, offset);
    this.count += 1;
    return 0;
  }
  ringAt(i: I32): PolarGridRing { return this.rings[i]; }
}

let GRID_SPEC_1: PolarGridSpec | null = null;
let GRID_SPEC_2: PolarGridSpec | null = null;
let GRID_SPEC_3: PolarGridSpec | null = null;
let GRID_SPEC_4: PolarGridSpec | null = null;

export function registerPolarGrid(spec: PolarGridSpec): i32 {
  if (GRID_SPEC_1 == null) { GRID_SPEC_1 = spec; return 1; }
  if (GRID_SPEC_2 == null) { GRID_SPEC_2 = spec; return 2; }
  if (GRID_SPEC_3 == null) { GRID_SPEC_3 = spec; return 3; }
  if (GRID_SPEC_4 == null) { GRID_SPEC_4 = spec; return 4; }
  return 0;
}
export function polarGridById(id: I32): PolarGridSpec | null {
  switch (id) {
    case 1: return GRID_SPEC_1;
    case 2: return GRID_SPEC_2;
    case 3: return GRID_SPEC_3;
    case 4: return GRID_SPEC_4;
    default: return null;
  }
}
