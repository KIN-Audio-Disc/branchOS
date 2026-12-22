/* layout-parts.ts — Spacer and Divider, the layout-only components.
 *
 * Spacer
 *   Owns: nothing visual; it occupies layout space and its rect is its only
 *   fact. Hit region: none. Layer: caller's slot (usually the container).
 *   Environment keys: none.
 *
 * Divider
 *   Owns: one stroked line between two points (BROWSE/HISTORY rule, settings
 *   separators). Node p0 = stroke weight px (0 = env.strokeWeight), p1..p4 =
 *   x0, y0, x1, y1. Does not own: the container's row spacing.
 *   States: none; Hit region: none; Layer: the divider's own slot.
 *   Environment keys: fg (ink), strokeWeight.
 */
import { Graphics } from "../../graphics";
import { World, TOKEN_TEXT } from "../../world";
import { I32 } from "../../types";
import { ViewNode, NodePool, NF_VISIBLE } from "../node";
import { Environment, envR, envG, envB } from "../env";

export function paintSpacer(g: Graphics, world: World, tick: I32,
                            pool: NodePool, node: ViewNode,
                            env: Environment): void {
  /* layout-only: no ops */
}

export function paintDivider(g: Graphics, world: World, tick: I32,
                             pool: NodePool, node: ViewNode,
                             env: Environment): void {
  if ((node.flags & NF_VISIBLE) == 0) return;
  const weight: I32 = node.p0 > 0 ? node.p0 : env.strokeWeight;
  const x0: I32 = node.p1;
  const y0: I32 = node.p2;
  const x1: I32 = node.p3;
  const y1: I32 = node.p4;
  const fg = env.fg;
  g.strokeWeight(weight);
  g.stroke(g.color(envR(fg), envG(fg), envB(fg), 255));
  g.line(x0, y0, x1, y1);
}
