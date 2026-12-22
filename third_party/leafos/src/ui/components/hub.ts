/* hub.ts — Hub / Medallion and the hub label (HOME's "KIN").
 *
 * Hub / Medallion
 *   Owns: the centred disc inside HUB_RADIUS and the optional hub text.
 *   Does not own: the cover bytes (Cover does), the selection value, or a
 *         second medallion under a cover (PLAYING uses Cover alone).
 *   States: none.
 *   Hit region: circle from the laid-out bounds; the medallion is a tap
 *         target only when a view attaches an event modifier.
 *   Layer slot: page.
 *   Environment keys: accent, fg, bg, hubRadius, strokeWeight, em.
 *
 * Hub label
 *   Owns: one centred upright run with a text band, scoped in its own push/pop
 *         so the band ink never leaks into the following motion rect.
 *   Does not own: which word is the brand (page/text bytes), or the clock.
 *   States: none.
 *   Hit region: none (labels are not tap surfaces).
 *   Layer slot: text.
 *   Environment keys: fg (face), em, strokeWeight; node p0..p3 override
 *         band packed RGBA, band weight, em, face (0 = environment fg).
 */
import { Graphics, CENTRE, LEFT, textCentreBaseline } from "../../graphics";
import { World, LAYER_GFX } from "../../world";
import { I32 } from "../../types";
import { ViewNode, NodePool, NF_VISIBLE } from "../node";
import { Environment, envR, envG, envB, envA } from "../env";

export function paintHub(g: Graphics, world: World, tick: I32,
                         pool: NodePool, node: ViewNode,
                         env: Environment): void {
  if ((node.flags & NF_VISIBLE) == 0) return;
  const cx = (node.bx + (node.bw >> 1)) >> 16;
  const cy = (node.by + (node.bh >> 1)) >> 16;
  let d = node.p0 > 0 ? node.p0 : env.hubRadius * 2;
  if ((node.flags & 4) != 0) d += (<i32>world.selection & 7); /* NF_SELECTED */
  const accent = env.accent;
  g.fill(g.color(envR(accent), envG(accent), envB(accent), envA(accent)));
  g.circle(cx, cy, d);
}

/* Medallion keeps the shipped component's gate read (LAYER_GFX): a hidden
 * graphics pass draws no disc and no selection jitter. */
export function paintMedallion(g: Graphics, world: World, tick: I32,
                               pool: NodePool, node: ViewNode,
                               env: Environment): void {
  if ((node.flags & NF_VISIBLE) == 0 || world.layer(LAYER_GFX) == 0) return;
  const cx = (node.bx + (node.bw >> 1)) >> 16;
  const cy = (node.by + (node.bh >> 1)) >> 16;
  const base: I32 = node.p0 > 0 ? node.p0 : 48;
  const d: I32 = base + (<i32>world.selection & 7);
  const accent = env.accent;
  g.fill(g.color(envR(accent), envG(accent), envB(accent), envA(accent)));
  g.circle(cx, cy, d);
}

export function paintHubLabel(g: Graphics, world: World, tick: I32,
                              pool: NodePool, node: ViewNode,
                              env: Environment): void {
  if ((node.flags & NF_VISIBLE) == 0 || node.text.length == 0) return;
  const band: I32 = node.p0 != 0 ? node.p0 : 0;
  const weight: I32 = node.p1 > 0 ? node.p1 : env.strokeWeight;
  const em: I32 = node.p2 > 0 ? node.p2 : env.em;
  const face: I32 = node.p3 != 0 ? node.p3 : env.fg;
  const cx = (node.bx + (node.bw >> 1)) >> 16;
  const cy = (node.by + (node.bh >> 1)) >> 16;
  g.flush();
  g.push();
  g.textStroke(g.color(envR(band), envG(band), envB(band), envA(band)));
  g.textStrokeWeight(weight);
  g.textAlign(CENTRE);
  g.text(node.text, cx, cy + textCentreBaseline(em), em,
         node.text.length, 0, g.color(envR(face), envG(face), envB(face), envA(face)));
  g.textAlign(LEFT);
  g.pop();
}
