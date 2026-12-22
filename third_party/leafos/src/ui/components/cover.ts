/* cover.ts — Cover, the image blit with one dither policy.
 *
 * Owns: one state_host.cover resource handle blit at the laid-out bounds,
 *       with the Environment's dither policy applied ONCE at final size.
 * Does not own: the pixels or where the handle came from (the shell binds
 *       state_host.cover; the source is always >= COVER_MIN_BITS bits), the
 *       tile/row chrome, or a second quantiser. A missing handle (0) or a
 *       hidden TEXT gate draws nothing.
 * States: none.
 * Hit region: the laid-out rect (tile/row containers may override).
 * Layer slot: page.
 * Environment keys: dither (0 exact / 1 ordered), ditherPolicy; node p0..p3
 *       may override radius/alpha? Cover uses bounds for placement and
 *       MOD_DITHER for a per-view dither override; alpha is 255.
 */
import { Graphics } from "../../graphics";
import { World } from "../../world";
import { I32 } from "../../types";
import { ViewNode, NodePool, NF_VISIBLE } from "../node";
import { Environment } from "../env";
import { MOD_DITHER } from "../modifiers";

/* The host image resource is an >= 8-bit source (RGB888/RGBA8888); the panel
 * quantisation is the Environment dither policy, never a pre-truncated
 * source. */
export const COVER_MIN_BITS: I32 = 8;

export function coverDither(node: ViewNode, env: Environment): I32 {
  for (let i = <i32>node.modCount - 1; i >= 0; i--) {
    const m = node.mods[i];
    if (m.kind == MOD_DITHER) return m.a == 0 ? 0 : 1;
  }
  return env.dither == 0 ? 0 : 1;
}

export function paintCover(g: Graphics, world: World, tick: I32,
                           pool: NodePool, node: ViewNode,
                           env: Environment): void {
  if ((node.flags & NF_VISIBLE) == 0) return;
  if (world.cover == 0 || world.layer(1 /* LAYER_TEXT gate */) == 0) return;
  const x = node.bx >> 16;
  const y = node.by >> 16;
  const w = node.bw >> 16;
  const h = node.bh >> 16;
  if (w <= 0 || h <= 0) return;
  g.imageScaled(world.cover, x, y, w, h, 0, coverDither(node, env), 255);
}
