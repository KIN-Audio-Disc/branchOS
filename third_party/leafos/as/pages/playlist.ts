/* pages/playlist.ts — PLAYLIST: six bounded rows from live selection facts.
 *
 * The retired port unpacked a capture record for every row. This sketch reads
 * the same selection/sector facts straight from the World block.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { TextLabel } from "../components";
import { SketchPage, pageWash } from "./interface";
import { I32, i32FromU16 } from "../types";

const ROWS: i32 = 6;

export class PlaylistPage implements SketchPage {
  private label: TextLabel = new TextLabel();

  draw(g: Graphics, world: World, tick: i32): void {
    pageWash(g, world);
    const sectors: I32 = i32FromU16(world.sectorCount);
    const rows: i32 = sectors < ROWS ? sectors : ROWS;
    for (let i: i32 = 0; i < rows; i++) {
      const y: i32 = 44 + i * 24;
      if (i == i32FromU16(world.selection)) {
        g.fill(g.color(world.token(2, 0), world.token(2, 1), world.token(2, 2), 255));
      } else {
        g.fill(g.color(world.token(0, 0), world.token(0, 1), world.token(0, 2), 255));
      }
      g.rect(18, y, 204, 18, 3);
    }
    this.label.draw(g, world, tick);
  }
}
