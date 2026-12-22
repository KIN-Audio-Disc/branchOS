/* grid.ts — Grid and Tile.
 *
 * Grid
 *   Owns: tile placement inside the Environment safe square (no tile corner
 *         outside the circular aperture) and the grid indicator line. Tile
 *         width/height derive from the declaration words (columns, rows, gap)
 *         and the safe square — never a page literal.
 *   Does not own: the cover handle (state_host.cover), the tile cover bytes,
 *         or the selected tile (selection is a World fact; BROWSE draws it
 *         as one accent fill before the tiles, as shipped).
 *   States: none.
 *   Hit region: one HIT_TILE per child, rect ∩ panel circle, written by
 *         GridLayout from the same bounds paint uses.
 *   Layer slot: page.
 *   Environment keys: accent, fg, fgSafeRadius, radiusCorner. Node p0 =
 *         columns, p1 = rows, p2 = gap, p3 = line height, p4 = tile radius.
 *
 * Tile
 *   Owns: one tile rect and its optional cover blit (every other tile, alpha
 *   200, as shipped). Child of Grid, NF_NO_PAINT; Grid paints it in order.
 *   Hit region: the tile rect ∩ panel circle; Layer: page.
 */
import { Graphics } from "../../graphics";
import { World } from "../../world";
import { I32 } from "../../types";
import { ViewNode, NodePool, NO_NODE, NF_NO_PAINT } from "../node";
import { Environment, envR, envG, envB, safeSquareSide } from "../env";

export function paintTile(g: Graphics, world: World, env: Environment,
                          tile: ViewNode, index: I32, radius: I32): void {
  const x = tile.bx >> 16;
  const y = tile.by >> 16;
  const w = tile.bw >> 16;
  const h = tile.bh >> 16;
  g.rect(x, y, w, h, radius);
  if (world.cover != 0 && (index & 1) == 0) {
    g.image(world.cover, x, y, w, h, 200);
  }
}

export function paintGrid(g: Graphics, world: World, tick: I32,
                          pool: NodePool, node: ViewNode,
                          env: Environment): void {
  const accent = env.accent;
  g.fill(g.color(envR(accent), envG(accent), envB(accent), 255));
  const radius = node.p4 > 0 ? node.p4 : env.radiusCorner;
  let childId = node.firstChild;
  let i = 0;
  while (childId != NO_NODE) {
    paintTile(g, world, env, pool.nodeAt(childId), i, radius);
    childId = pool.nodeAt(childId).nextSibling;
    i += 1;
  }
  /* Indicator line, inside the safe square after the tile rows. */
  const cols = node.p0 > 0 ? node.p0 : 1;
  const rows = node.p1 > 0 ? node.p1 : 1;
  const gap = node.p2;
  const lineH = node.p3 > 0 ? node.p3 : 2;
  const sidePx = safeSquareSide(env.safeRadius);
  const x0 = (node.bx >> 16) + ((node.bw >> 16) - sidePx) / 2;
  const y0 = (node.by >> 16) + ((node.bh >> 16) - sidePx) / 2;
  const fg = env.fg;
  g.fill(g.color(envR(fg), envG(fg), envB(fg), 255));
  g.rect(x0, y0 + sidePx - lineH, sidePx, lineH);
}
