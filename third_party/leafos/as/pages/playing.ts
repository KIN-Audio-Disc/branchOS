/* pages/playing.ts — PLAYING: transport, progress and cover as one sketch.
 *
 * Selection is the live cursor, mediaPos/Dur are host facts. The page emits
 * p5 verbs; gyrfalcon still owns every pixel.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { Medallion, Coverflow, TextLabel } from "../components";
import { SketchPage, pageWash } from "./interface";
import { I32, i32FromU32 } from "../types";

export class PlayingPage implements SketchPage {
  private medallion: Medallion = new Medallion();
  private cover: Coverflow = new Coverflow();
  private label: TextLabel = new TextLabel();

  draw(g: Graphics, world: World, tick: i32): void {
    pageWash(g, world);
    this.medallion.draw(g, world, tick);
    this.cover.draw(g, world, tick);

    if (world.playing != 0) {
      g.strokeWeight(2);
      g.stroke(g.color(world.token(2, 0), world.token(2, 1), world.token(2, 2), 255));
      g.line(40, 196, 200, 196);
      const dur: I32 = i32FromU32(world.mediaDur);
      const at: I32 = dur > 0 ? 40 + (160 * i32FromU32(world.mediaPos)) / dur : 40;
      g.fill(g.color(world.token(0, 0), world.token(0, 1), world.token(0, 2), 255));
      g.circle(at, 196, 10);
    }
    this.label.draw(g, world, tick);
  }
}
