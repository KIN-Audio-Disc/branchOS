/* ring.ts — Ring and Bezel components.
 *
 * Ring
 *   Owns: the sector arcs (fixed declared angles by default; carousel is an
 *         explicit ENV_RING_STYLE opt-in) and the rotated sector labels at
 *         labelRadius. Reads its cell geometry from the sector child nodes
 *         (child.p0 = declared degrees, child.text = label bytes).
 *   Does not own: which sector a tap resolves to (nav.ts/core), the click
 *         wheel, the shell label, or a second geometry table.
 *   States: none (stateless paint over the static node tree).
 *   Hit region: one HIT_RING_SECTOR per sector child, written by RingLayout
 *         from the same centre/band/angles.
 *   Layer slot: its node's layer (ring on HOME/PLAYING; hit-only rings are
 *         never painted).
 *   Environment keys: ringInner, ringOuter, strokeWeight, fg (ink default),
 *         ringStyle. Per-view node p0..p7 override inner/outer/labelRadius/
 *         labelSize/labelWeight/arcWeight/band/face.
 *
 * Bezel
 *   Owns: tick marks on the outer band. No hit region. Reads radius/ringOuter/
 *   strokeWeight from the Environment.
 */
import { Graphics, CENTRE, LEFT, bamCosQ16, bamSinQ16, textCentreBaseline } from "../../graphics";
import { World } from "../../world";
import { I32, Angle, deg } from "../../types";
import { ViewNode, NodePool, NO_NODE, NF_VISIBLE, NF_RING_ARCS } from "../node";
import { Environment, envR, envG, envB, envA, CENTER_X, CENTER_Y } from "../env";
import { ringMidpointBam } from "../layout";
import { MOD_PREFERRED_RING, MOD_ENVIRONMENT } from "../modifiers";
import { REGION_SECTOR, REGION_CELL } from "../polar";

const LEFTWARD_FROM: Angle = deg(90);
const LEFTWARD_TO: Angle = deg(270);
const HALF_TURN: Angle = deg(180);

function labelDirection(degrees: I32): Angle {
  const tangent: Angle = deg(degrees);
  return tangent > LEFTWARD_FROM && tangent < LEFTWARD_TO
    ? (tangent + HALF_TURN) & 0xffff : tangent;
}

export function paintRing(g: Graphics, world: World, tick: I32,
                          pool: NodePool, node: ViewNode,
                          env: Environment): void {
  if ((node.flags & NF_VISIBLE) == 0) return;
  let prefer = false;
  for (let i = 0; i < <i32>node.modCount; i++) {
    if (node.mods[i].kind == MOD_PREFERRED_RING) prefer = true;
  }
  const outer: I32 = prefer ? env.ringOuter : (node.p1 > 0 ? node.p1 : env.ringOuter);
  const labelRadius: I32 = prefer ? env.labelRadius : (node.p2 > 0 ? node.p2 : env.labelRadius);
  const labelSize: I32 = node.p3 > 0 ? node.p3 : env.em * 2;
  const labelWeight: I32 = node.p4 > 0 ? node.p4 : env.strokeWeight;
  const arcWeight: I32 = node.p5 > 0 ? node.p5 : env.strokeWeight;
  const band: I32 = node.p6 != 0 ? node.p6 : env.fg;
  const face: I32 = node.p7 != 0 ? node.p7 : env.fg;
  const cx: I32 = (node.bx + (node.bw >> 1)) >> 16;
  const cy: I32 = (node.by + (node.bh >> 1)) >> 16;

  g.noFill();
  g.stroke(g.color(envR(env.fg), envG(env.fg), envB(env.fg), envA(env.fg)));
  g.strokeWeight(arcWeight);
  const diameter: I32 = outer * 2;
  const count: I32 = <i32>node.childCount;

  if ((node.flags & NF_RING_ARCS) != 0) {
    let childId = node.firstChild;
    for (let i = 0; i < count && childId != NO_NODE; i++) {
      const child = pool.nodeAt(childId);
      let start: I32, stop: I32;
      if (child.hitKind == REGION_SECTOR || child.hitKind == REGION_CELL) {
        /* paint and hit read the SAME PolarRegion on the node */
        start = child.hc & 0xffff;
        const span = child.hd - child.hc;
        stop = span >= 65536 ? start : (child.hd & 0xffff);
      } else {
        const prevId = i == 0 ? node.lastChild : previousSiblingId(pool, node, childId);
        const nextId = child.nextSibling != NO_NODE ? child.nextSibling : node.firstChild;
        const prevDeg = prevId != NO_NODE ? pool.nodeAt(prevId).p0 : child.p0;
        const nextDeg = nextId != NO_NODE ? pool.nodeAt(nextId).p0 : child.p0;
        start = ringMidpointBam(prevDeg, child.p0);
        stop = ringMidpointBam(child.p0, nextDeg);
      }
      g.arc(cx, cy, diameter, diameter, start, stop);
      childId = child.nextSibling;
    }
  }

  g.textAlign(CENTRE);
  let childId = node.firstChild;
  for (let i = 0; i < count && childId != NO_NODE; i++) {
    const child = pool.nodeAt(childId);
    g.flush();
    const radial: Angle = deg(child.p0 - 90);
    const ux: I32 = bamCosQ16(radial);
    const uy: I32 = bamSinQ16(radial);
    const anchorX: I32 = (cx + ((ux * labelRadius) >> 16)) << 16;
    const anchorY: I32 = (cy + ((uy * labelRadius) >> 16)) << 16;
    g.push();
    g.translate(anchorX, anchorY);
    g.rotate(labelDirection(child.p0));
    g.textStroke(g.color(envR(band), envG(band), envB(band), envA(band)));
    g.textStrokeWeight(labelWeight);
    g.text(child.text, 0, textCentreBaseline(labelSize), labelSize,
           child.text.length, 0, g.color(envR(face), envG(face), envB(face), envA(face)));
    g.pop();
    childId = child.nextSibling;
  }
  g.textAlign(LEFT);
}

function previousSiblingId(pool: NodePool, parent: ViewNode, childId: i16): i16 {
  let at = parent.firstChild;
  let prev: i16 = NO_NODE;
  while (at != NO_NODE && at != childId) {
    prev = at;
    at = pool.nodeAt(at).nextSibling;
  }
  return prev;
}

/* Bezel: tick marks on the outer band. No hit region; a tick is decoration.
 * node.p0 = tick count (default 12), p1 = tick length px (default 4). */
export function paintBezel(g: Graphics, world: World, tick: I32,
                           pool: NodePool, node: ViewNode,
                           env: Environment): void {
  if ((node.flags & NF_VISIBLE) == 0) return;
  const ticks: I32 = node.p0 > 0 ? node.p0 : 12;
  const len: I32 = node.p1 > 0 ? node.p1 : 4;
  const outer: I32 = env.ringOuter;
  const inner: I32 = outer - len;
  const cx: I32 = CENTER_X;
  const cy: I32 = CENTER_Y;
  g.strokeWeight(env.strokeWeight > 2 ? 2 : env.strokeWeight);
  const ink = env.fg;
  g.stroke(g.color(envR(ink), envG(ink), envB(ink), envA(ink)));
  for (let i = 0; i < ticks; i++) {
    const a: I32 = (i * 65536) / ticks;
    const ux = bamCosQ16(a);
    const uy = bamSinQ16(a);
    const x0 = cx + ((ux * inner) >> 16);
    const y0 = cy + ((uy * inner) >> 16);
    const x1 = cx + ((ux * outer) >> 16);
    const y1 = cy + ((uy * outer) >> 16);
    g.line(x0, y0, x1, y1);
  }
}
