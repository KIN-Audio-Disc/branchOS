/* polar.ts components — PolarGrid and ArcList paint via polar projection.
 *
 * PolarGrid
 *   Owns: painting the cells of a PolarGrid ring table (cells assigned by
 *   PolarGridLayout as Sector/Cell PolarRegions). Each cell projects to the
 *   frozen op set as a thick stroked arc: arc at the band mid radius with
 *   stroke weight = r_out - r_in (§10.5). No new wire opcode.
 *   Does not own: the ring table (viewport/spec owner), child hit records
 *   (layout writes the same PolarRegion), or selection state.
 *   States: none. Hit region: each child's PolarRegion. Layer: page.
 *   Environment keys: accent (default ink), radius/ring metrics; MOD_FILL on
 *   a cell overrides the ink.
 *   Node p0 != 0 blits the shell's cover handle on alternating cells (the
 *   region's box projection); p1 != 0 draws a thin fg indicator arc.
 *
 * ArcList
 *   Owns: painting the row sectors of an ArcList band (rows are angular
 *   slices; the highlighted row depends on the mode). Same arc projection.
 *   Node p0 selects the mode: 0 = selected row from world.selection,
 *   1 = first world.packCount rows, 2 = one layer-gate Toggle per row
 *   (child p0 = gate slot, child p1 = on-pip diameter), 3 = derived chart
 *   rows (page Painter sets child MOD_FILL ink and child p1 pip diameter).
 *   A child's MOD_FILL overrides the computed ink.
 *   States: none beyond reading World; Hit region: child sector PolarRegions;
 *   Layer: page; Environment keys: accent, bg, fg.
 */
import { Graphics } from "../../graphics";
import { World } from "../../world";
import { I32, Slot } from "../../types";
import { ViewNode, NodePool, NO_NODE } from "../node";
import { Environment, envR, envG, envB, envA, CENTER_X, CENTER_Y, SAFE_RADIUS } from "../env";
import { MOD_FILL } from "../modifiers";
import {
  REGION_SECTOR, REGION_CELL, REGION_ANNULUS,
  PolarPoint, PolarRegion, polarToXYInto, regionToBox
} from "../polar";

export const ARCLIST_MODE_SELECTION: I32 = 0;
export const ARCLIST_MODE_PACK_COUNT: I32 = 1;
export const ARCLIST_MODE_TOGGLE: I32 = 2;
export const ARCLIST_MODE_CHARTS: I32 = 3;

const PIP_POINT: PolarPoint = new PolarPoint();
const COVER_REGION: PolarRegion = new PolarRegion();

function inkOf(n: ViewNode, fallback: I32): I32 {
  for (let i = 0; i < <i32>n.modCount; i++) {
    const m = n.mods[i];
    if (m.kind == MOD_FILL) return m.a;
  }
  return fallback;
}

function paintSectorChild(g: Graphics, child: ViewNode, ink: I32): void {
  const kind: I32 = <i32>child.hitKind;
  if (kind != REGION_SECTOR && kind != REGION_CELL && kind != REGION_ANNULUS) return;
  const rIn: I32 = child.ha;   /* Q16.16 band */
  const rOut: I32 = child.hb;
  const a0: I32 = child.hc;
  const a1: I32 = child.hd;
  const midR: I32 = (rIn + rOut) >> 1;
  const diameter: I32 = midR >> 15; /* 2 * radius px */
  const weight: I32 = (rOut - rIn) >> 16;
  if (diameter <= 0 || weight <= 0) return;
  g.noFill();
  g.stroke(g.color(envR(ink), envG(ink), envB(ink), 255));
  g.strokeWeight(weight);
  g.arc(CENTER_X, CENTER_Y, diameter, diameter, a0 & 0xffff, a1 & 0xffff);
}

function paintSectorPip(g: Graphics, child: ViewNode, ink: I32): void {
  if (child.hitKind != REGION_SECTOR && child.hitKind != REGION_CELL &&
      child.hitKind != REGION_ANNULUS) return;
  const midR: I32 = (child.ha + child.hb) >> 1;
  const midA: I32 = child.hc + ((child.hd - child.hc) >> 1);
  const pt: PolarPoint = PIP_POINT;
  polarToXYInto(midR, midA, pt);
  const d: I32 = child.p1 > 0 ? child.p1 : 14;
  g.fill(g.color(envR(ink), envG(ink), envB(ink), 255));
  g.circle(pt.x >> 16, pt.y >> 16, d);
}

export function paintPolarGrid(g: Graphics, world: World, tick: I32,
                               pool: NodePool, node: ViewNode,
                               env: Environment): void {
  let id = node.firstChild;
  let i = 0;
  while (id != NO_NODE) {
    const child = pool.nodeAt(id);
    paintSectorChild(g, child, inkOf(child, env.accent));
    if (node.p0 != 0 && world.cover != 0 && (i & 1) == 0) {
      COVER_REGION.setCell(child.ha, child.hb, child.hc,
                           child.hd - child.hc, 0, 0);
      const box = regionToBox(COVER_REGION);
      g.image(world.cover, box.x >> 16, box.y >> 16,
              box.w >> 16, box.h >> 16, 200);
    }
    id = child.nextSibling;
    i += 1;
  }
  if (node.p1 != 0) {
    const rOut: I32 = SAFE_RADIUS << 16;
    const rIn: I32 = rOut - (2 << 16);
    const diameter: I32 = ((rIn + rOut) >> 1) >> 15;
    const fg = env.fg;
    g.noFill();
    g.stroke(g.color(envR(fg), envG(fg), envB(fg), 255));
    g.strokeWeight(2);
    g.arc(CENTER_X, CENTER_Y, diameter, diameter, 32768, 36864);
  }
}

export function paintArcList(g: Graphics, world: World, tick: I32,
                             pool: NodePool, node: ViewNode,
                             env: Environment): void {
  const mode: I32 = node.p2;
  let id = node.firstChild;
  let i = 0;
  while (id != NO_NODE) {
    const child = pool.nodeAt(id);
    if (mode == ARCLIST_MODE_PACK_COUNT) {
      const packs: I32 = <i32>world.packCount;
      if (i >= packs) return;
      paintSectorChild(g, child, inkOf(child, env.accent));
    } else if (mode == ARCLIST_MODE_TOGGLE) {
      const gate: Slot = <Slot>child.p0;
      const on: bool = world.layer(gate) != 0;
      paintSectorChild(g, child, inkOf(child, on ? env.accent : env.bg));
      if (on) paintSectorPip(g, child, env.fg);
    } else if (mode == ARCLIST_MODE_CHARTS) {
      /* All six derived rows are painted; the page Painter writes each row's
       * ink (MOD_FILL) and pip diameter (p1) from the chart model. */
      paintSectorChild(g, child, inkOf(child, env.accent));
      if (child.p1 > 0) paintSectorPip(g, child, inkOf(child, env.fg));
    } else {
      const selected = i == <i32>world.selection;
      paintSectorChild(g, child, inkOf(child, selected ? env.accent : env.fg));
    }
    id = child.nextSibling;
    i += 1;
  }
}
