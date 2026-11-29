/* pages/history.ts — HISTORY: a bounded plot of live media facts.
 *
 * Six markers stand for the closed sessions the host names in the World's
 * label/count facts. No captured raster rows cross this boundary.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { TextLabel } from "../components";
import { SketchPage, pageWash } from "./interface";
import { I32, i32FromU16 } from "../types";

const MARKERS: i32 = 6;

export class HistoryPage implements SketchPage {
  private label: TextLabel = new TextLabel();

  draw(g: Graphics, world: World, tick: i32): void {
    pageWash(g, world);
    const packs: I32 = i32FromU16(world.packCount);
    const count: i32 = packs < MARKERS ? packs : MARKERS;
    g.strokeWeight(2);
    g.stroke(g.color(world.token(0, 0), world.token(0, 1), world.token(0, 2), 255));
    g.line(24, 188, 216, 188);
    for (let i: i32 = 0; i < count; i++) {
      g.fill(g.color(world.token(2, 0), world.token(2, 1), world.token(2, 2), 255));
      g.circle(32 + i * 32, 188 - ((i + 1) * 12), 8);
    }
    this.label.draw(g, world, tick);
  }
}
