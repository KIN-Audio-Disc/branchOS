/* hit.ts — the HitRegion records written by layout, and the one lookup.
 *
 * Geometry is written ONCE during layout into the node's hit fields from the
 * same Q16 rect/band the painter reads. hitTest answers from those records:
 *   ring sector — angle in [start, stop) AND radius inside [inner, outer]
 *   row band    — |y - cy| <= r
 *   tile        — point inside the tile rect AND inside the panel circle
 *   rect/circle — the plain shape
 * No second geometry pass recomputes a sector or a band at tap time.
 */
import { I32, U8 } from "../types";
import { ViewNode, NodePool, NF_DISABLED } from "./node";
import { MOD_ON_TAP } from "./modifiers";
import { CENTER_X, CENTER_Y, RADIUS, circleContainsQ16 } from "./env";
import {
  PolarPoint, polarToXYInto, regionContainsValues, isPolarRegionKind,
  pointInBoxValues
} from "./polar";

export const HIT_NONE: U8 = 0;
export const HIT_RING_SECTOR: U8 = 1;
export const HIT_ROW: U8 = 2;
export const HIT_TILE: U8 = 3;
export const HIT_RECT: U8 = 4;
export const HIT_CIRCLE: U8 = 5;

/* One readable copy of a node's hit record (used by tests and host probes;
 * the node itself stores the same words flat so a draw allocates nothing). */
export class HitRegion {
  kind: U8 = HIT_NONE;
  a: I32 = 0;
  b: I32 = 0;
  c: I32 = 0;
  d: I32 = 0;
  e: I32 = 0;
  f: I32 = 0;
  sector: i16 = -1;
  action: I32 = 0;
  nodeId: i16 = -1;
}

export class HitMatch {
  nodeId: i16 = -1;
  actionId: I32 = 0;
  sector: I32 = -1;
  kind: I32 = 0;
  hit: bool = false;

  clear(): void {
    this.nodeId = -1;
    this.actionId = 0;
    this.sector = -1;
    this.kind = 0;
    this.hit = false;
  }
}

/* ── writers used by layout ───────────────────────────────────────────── */

export function hitClear(n: ViewNode): void {
  n.hitKind = HIT_NONE;
  n.ha = 0; n.hb = 0; n.hc = 0; n.hd = 0; n.he = 0; n.hf = 0;
  n.hitSector = -1;
  n.hitAction = 0;
}

export function hitRingSector(n: ViewNode, cxQ16: I32, cyQ16: I32,
                              innerQ16: I32, outerQ16: I32,
                              startBam: I32, stopBam: I32,
                              sector: i16, action: I32 = 0): void {
  n.hitKind = HIT_RING_SECTOR;
  n.ha = cxQ16; n.hb = cyQ16;
  n.hc = innerQ16; n.hd = outerQ16;
  n.he = startBam & 0xffff;
  n.hf = stopBam & 0xffff;
  n.hitSector = sector;
  n.hitAction = action;
}

export function hitRow(n: ViewNode, cyQ16: I32, rQ16: I32,
                       xQ16: I32, wQ16: I32, sector: i16, action: I32 = 0): void {
  n.hitKind = HIT_ROW;
  n.ha = cyQ16; n.hb = rQ16;
  n.hc = xQ16; n.hd = wQ16;
  n.he = 0; n.hf = 0;
  n.hitSector = sector;
  n.hitAction = action;
}

export function hitTile(n: ViewNode, xQ16: I32, yQ16: I32,
                        wQ16: I32, hQ16: I32, action: I32 = 0): void {
  n.hitKind = HIT_TILE;
  n.ha = xQ16; n.hb = yQ16;
  n.hc = wQ16; n.hd = hQ16;
  n.he = 0; n.hf = 0;
  n.hitSector = -1;
  n.hitAction = action;
}

export function hitRect(n: ViewNode, xQ16: I32, yQ16: I32,
                        wQ16: I32, hQ16: I32, action: I32 = 0): void {
  n.hitKind = HIT_RECT;
  n.ha = xQ16; n.hb = yQ16;
  n.hc = wQ16; n.hd = hQ16;
  n.he = 0; n.hf = 0;
  n.hitSector = -1;
  n.hitAction = action;
}

export function hitCircle(n: ViewNode, cxQ16: I32, cyQ16: I32,
                          rQ16: I32, action: I32 = 0): void {
  n.hitKind = HIT_CIRCLE;
  n.ha = cxQ16; n.hb = cyQ16;
  n.hc = rQ16; n.hd = 0;
  n.he = 0; n.hf = 0;
  n.hitSector = -1;
  n.hitAction = action;
}

/* Layout writes the default shape from the content rect; container layouts
 * call the explicit sector/row/tile writers above instead. */
export function writeDefaultHit(n: ViewNode, xQ16: I32, yQ16: I32,
                                wQ16: I32, hQ16: I32): void {
  if (n.hitKind != HIT_NONE) return;
  hitRect(n, xQ16, yQ16, wQ16, hQ16, 0);
}

/** Copy a node's hit record out into a caller-supplied HitRegion. */
export function readHitRegion(n: ViewNode, out: HitRegion): void {
  out.kind = n.hitKind;
  out.a = n.ha; out.b = n.hb; out.c = n.hc;
  out.d = n.hd; out.e = n.he; out.f = n.hf;
  out.sector = n.hitSector;
  out.action = n.hitAction;
  out.nodeId = <i16>n.id;
}

/* ── lookup ───────────────────────────────────────────────────────────── */

function tapActionOf(n: ViewNode): I32 {
  for (let i = <i32>n.modCount - 1; i >= 0; i--) {
    const m = n.mods[i];
    if (m.kind == MOD_ON_TAP) return m.a;
  }
  return n.hitAction;
}

function disabled(n: ViewNode): bool {
  return (n.flags & NF_DISABLED) != 0;
}

function angleInSector(angle: I32, start: I32, stop: I32): bool {
  const a = angle & 0xffff;
  const s = start & 0xffff;
  const e = stop & 0xffff;
  if (s == e) return true;
  if (s < e) return a >= s && a < e;
  return a >= s || a < e;
}

function fillMatch(out: HitMatch, n: ViewNode): void {
  out.hit = true;
  out.nodeId = <i16>n.id;
  out.actionId = tapActionOf(n);
  out.sector = <i32>n.hitSector;
  out.kind = <i32>n.hitKind;
}

/* Free-function forms reuse one module scratch match, so a lookup never
 * allocates; read the result before the next lookup. */
const HIT_SCRATCH: HitMatch = new HitMatch();

/** Ring-sector lookup: angle + radial band, read from the recorded sectors. */
export function hitTest(pool: NodePool, angleBam16: I32, radiusQ16: I32): HitMatch {
  hitTestInto(pool, angleBam16, radiusQ16, HIT_SCRATCH);
  return HIT_SCRATCH;
}

const HIT_POINT_SCRATCH: PolarPoint = new PolarPoint();
let HIT_FALLBACK_NODE: i16 = -1;

export function hitTestInto(pool: NodePool, angleBam16: I32,
                            radiusQ16: I32, out: HitMatch): void {
  out.clear();
  HIT_FALLBACK_NODE = -1;
  polarToXYInto(radiusQ16, angleBam16, HIT_POINT_SCRATCH);
  const px: I32 = HIT_POINT_SCRATCH.x;
  const py: I32 = HIT_POINT_SCRATCH.y;
  /* Deepest node first: children are allocated after their containers in
   * the static tree. Prefer a matching node that carries an action id; a
   * narrower node with no action remains the fallback. */
  for (let i = pool.count - 1; i >= 0; i--) {
    const n = pool.nodes[i];
    if (disabled(n) || n.hitKind == HIT_NONE) continue;
    let matched = false;
    const kind: I32 = <i32>n.hitKind;
    if (isPolarRegionKind(kind)) {
      matched = regionContainsValues(kind, n.ha, n.hb, n.hc, n.hd,
                                     angleBam16, radiusQ16);
    } else if (kind == HIT_RING_SECTOR) {
      matched = radiusQ16 >= n.hc && radiusQ16 <= n.hd &&
                angleInSector(angleBam16, n.he, n.hf);
    } else if (kind == HIT_TILE) {
      matched = px >= n.ha && px < n.ha + n.hc &&
                py >= n.hb && py < n.hb + n.hd;
    } else if (kind == HIT_RECT) {
      matched = px >= n.ha && px < n.ha + n.hc &&
                py >= n.hb && py < n.hb + n.hd;
    } else if (kind == HIT_CIRCLE) {
      matched = circleContainsQ16(px, py, n.ha, n.hb, n.hc);
    } else if (kind == HIT_ROW) {
      const dy: I32 = py >= n.ha ? py - n.ha : n.ha - py;
      matched = dy <= n.hb;
    }
    if (!matched) continue;
    const act = tapActionOf(n);
    if (act != 0) { fillMatch(out, n); return; }
    if (HIT_FALLBACK_NODE < 0) HIT_FALLBACK_NODE = <i16>n.id;
  }
  if (HIT_FALLBACK_NODE >= 0) fillMatch(out, pool.nodes[<i32>HIT_FALLBACK_NODE]);
}

/** Row-band lookup: |y - cy| <= r, read from the recorded row bands. */
export function hitTestRow(pool: NodePool, yQ16: I32): HitMatch {
  hitTestRowInto(pool, yQ16, HIT_SCRATCH);
  return HIT_SCRATCH;
}

export function hitTestRowInto(pool: NodePool, yQ16: I32, out: HitMatch): void {
  out.clear();
  for (let i = 0; i < pool.count; i++) {
    const n = pool.nodes[i];
    if (n.hitKind != HIT_ROW || disabled(n)) continue;
    const dy: I32 = yQ16 >= n.ha ? yQ16 - n.ha : n.ha - yQ16;
    if (dy > n.hb) continue;
    fillMatch(out, n);
    return;
  }
}

/** Tile lookup: the recorded rect AND the panel aperture circle. */
export function hitTestTile(pool: NodePool, xQ16: I32, yQ16: I32): HitMatch {
  hitTestTileInto(pool, xQ16, yQ16, HIT_SCRATCH);
  return HIT_SCRATCH;
}

export function hitTestTileInto(pool: NodePool, xQ16: I32, yQ16: I32,
                                out: HitMatch): void {
  out.clear();
  const rQ16: I32 = RADIUS << 16;
  const cxQ16: I32 = CENTER_X << 16;
  const cyQ16: I32 = CENTER_Y << 16;
  if (!circleContainsQ16(xQ16, yQ16, cxQ16, cyQ16, rQ16)) return;
  for (let i = 0; i < pool.count; i++) {
    const n = pool.nodes[i];
    if (n.hitKind != HIT_TILE || disabled(n)) continue;
    if (xQ16 < n.ha || xQ16 >= n.ha + n.hc) continue;
    if (yQ16 < n.hb || yQ16 >= n.hb + n.hd) continue;
    fillMatch(out, n);
    return;
  }
}

/** Generic point lookup for RECT/CIRCLE/TILE/ROW records (first match in
 * tree allocation order). Used by component geometry/hit tests. */
export function hitTestPoint(pool: NodePool, xQ16: I32, yQ16: I32): HitMatch {
  hitTestPointInto(pool, xQ16, yQ16, HIT_SCRATCH);
  return HIT_SCRATCH;
}

export function hitTestPointInto(pool: NodePool, xQ16: I32, yQ16: I32,
                                 out: HitMatch): void {
  out.clear();
  for (let i = 0; i < pool.count; i++) {
    const n = pool.nodes[i];
    if (disabled(n) || n.hitKind == HIT_NONE) continue;
    const kind = n.hitKind;
    if (kind == HIT_RECT) {
      if (xQ16 >= n.ha && xQ16 < n.ha + n.hc &&
          yQ16 >= n.hb && yQ16 < n.hb + n.hd) {
        fillMatch(out, n);
        return;
      }
    } else if (kind == HIT_CIRCLE) {
      if (circleContainsQ16(xQ16, yQ16, n.ha, n.hb, n.hc)) {
        fillMatch(out, n);
        return;
      }
    } else if (kind == HIT_TILE) {
      if (xQ16 >= n.ha && xQ16 < n.ha + n.hc &&
          yQ16 >= n.hb && yQ16 < n.hb + n.hd) {
        fillMatch(out, n);
        return;
      }
    } else if (kind == HIT_ROW) {
      const dy: I32 = yQ16 >= n.ha ? yQ16 - n.ha : n.ha - yQ16;
      if (dy <= n.hb) { fillMatch(out, n); return; }
    } else if (kind == HIT_RING_SECTOR) {
      /* point -> polar angle relative to panel centre is not needed here */
      continue;
    }
  }
}

/* A reusable lookup for a view: one match object, no per-tap allocation. */
export class HitTester {
  readonly match: HitMatch = new HitMatch();

  hitTest(pool: NodePool, angleBam16: I32, radiusQ16: I32): HitMatch {
    hitTestInto(pool, angleBam16, radiusQ16, this.match);
    return this.match;
  }
  hitTestRow(pool: NodePool, yQ16: I32): HitMatch {
    hitTestRowInto(pool, yQ16, this.match);
    return this.match;
  }
  hitTestTile(pool: NodePool, xQ16: I32, yQ16: I32): HitMatch {
    hitTestTileInto(pool, xQ16, yQ16, this.match);
    return this.match;
  }
  hitTestPoint(pool: NodePool, xQ16: I32, yQ16: I32): HitMatch {
    hitTestPointInto(pool, xQ16, yQ16, this.match);
    return this.match;
  }
}
