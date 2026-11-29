/* pages/browse.ts — BROWSE: the cover grid as a p5-shaped sketch.
 *
 * The old page read six capture structs for the same geometry. Here the six
 * slots are bounded by sectorCount (clamped) and every tile name comes from
 * the World's cover id. No art bytes cross the ABI.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { TextLabel } from "../components";
import { SketchPage, pageWash } from "./interface";
import { I32, i32FromU16 } from "../types";

const TILES: i32 = 6;

export class BrowsePage implements SketchPage {
  private label: TextLabel = new TextLabel();

  draw(g: Graphics, world: World, tick: i32): void {
    pageWash(g, world);
    if (world.menuLayer == 0 || world.menuPolar == 0) return;
    const sectors: I32 = i32FromU16(world.sectorCount);
    const shown: i32 = sectors < TILES ? sectors : TILES;
    g.fill(g.color(world.token(2, 0), world.token(2, 1), world.token(2, 2), 255));
    for (let i: i32 = 0; i < shown; i++) {
      const x: i32 = 12 + i * 36;
      g.rect(x, 52, 32, 44, 4);
      if (i32FromU16(world.coverId) != 0 && (i & 1) == 0) {
        g.image(i32FromU16(world.coverId), x, 52, 32, 44, 200);
      }
    }
    g.fill(g.color(world.token(0, 0), world.token(0, 1), world.token(0, 2), 255));
    g.rect(12, 104, shown * 36 - 4, 2);
    this.label.draw(g, world, tick);
  }
}
