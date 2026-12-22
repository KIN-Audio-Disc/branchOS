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
 *
 * ArcList
 *   Owns: painting the row sectors of an ArcList band (rows are angular
 *   slices; the selected row is the accent one). Same arc projection.
 *   States: none beyond reading world.selection; Hit region: child sector
 *   PolarRegions; Layer: page; Environment keys: accent, fg.
 */
import { Graphics } from "../../graphics";
import { World } from "../../world";
import { I32 } from "../../types";
import { ViewNode, NodePool, NO_NODE } from "../node";
import { Environment, envR, envG, envB, CENTER_X, CENTER_Y } from "../env";
import { MOD_FILL } from "../modifiers";
import {
  REGION_SECTOR, REGION_CELL, REGION_ANNULUS
} from "../polar";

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

export function paintPolarGrid(g: Graphics, world: World, tick: I32,
                               pool: NodePool, node: ViewNode,
                               env: Environment): void {
  let id = node.firstChild;
  while (id != NO_NODE) {
    const child = pool.nodeAt(id);
    paintSectorChild(g, child, inkOf(child, env.accent));
    id = child.nextSibling;
  }
}

export function paintArcList(g: Graphics, world: World, tick: I32,
                             pool: NodePool, node: ViewNode,
                             env: Environment): void {
  let id = node.firstChild;
  let i = 0;
  while (id != NO_NODE) {
    const child = pool.nodeAt(id);
    const selected = i == <i32>world.selection;
    paintSectorChild(g, child, inkOf(child, selected ? env.accent : env.fg));
    id = child.nextSibling;
    i += 1;
  }
}
