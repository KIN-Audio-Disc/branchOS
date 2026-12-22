/* wash.ts — the shared page chrome (src/pages/interface.ts pageWash).
 *
 * Owns: the dark field, the rounded border rect and its foreground outline.
 * Does not own: page content, the shell layer gates, any state.
 * States: none.
 * Hit region: none (shared chrome).
 * Layer slot: background.
 * Environment keys: bg, fg (the 160/255 alphas stay the page-chrome constant
 * because pageWash's op shape is pinned).
 */
import { Graphics } from "../../graphics";
import { World } from "../../world";
import { I32 } from "../../types";
import { ViewNode, NodePool } from "../node";
import { Environment, envR, envG, envB } from "../env";

export function paintPageWash(g: Graphics, world: World, tick: I32,
                              pool: NodePool, node: ViewNode,
                              env: Environment): void {
  const bg = env.bg;
  const fg = env.fg;
  g.background(g.color(envR(bg), envG(bg), envB(bg), 255));
  g.fill(g.color(envR(bg), envG(bg), envB(bg), 255));
  g.rect(4, 4, 232, 232, 8);
  g.noFill();
  g.strokeWeight(2);
  g.stroke(g.color(envR(fg), envG(fg), envB(fg), 160));
  g.rect(4, 4, 232, 232);
  g.noStroke();
}

/* HOME's background layer is only the dark clear (no rounded border). */
export function paintPageClear(g: Graphics, world: World, tick: I32,
                               pool: NodePool, node: ViewNode,
                               env: Environment): void {
  const bg = env.bg;
  g.background(g.color(envR(bg), envG(bg), envB(bg), 255));
}
