/* pages/playing.ts — PLAYING: transport, progress and the centre as one sketch.
 *
 * Selection, playing and mediaPos/Dur come from the core's own state record;
 * the page emits p5 verbs and gyrfalcon still owns every pixel. The cover blit
 * names the resource the SHELL bound (state_host.cover, id 69) and nothing
 * else: which image that handle refers to is a shell fact, so the page repeats
 * the binding and never chooses one.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { Medallion, Coverflow, TextLabel } from "../components";
import { SketchPage, pageWash } from "./interface";
import { I32 } from "../types";
import { RingSector } from "./ring";

/* Page-owned ring: angles in degrees (0 at 12 o'clock, clockwise) and links.
 * `id` names the hit sector; `target` is where a tap leads (empty = stay);
 * `gestures` names the behaviours this sector can bind. Change here, then run
 * node tools/sync-page-rings.mjs and regenerate Kestrel. */
export const RING: RingSector[] = [
  { id: "back", degrees: 0, target: "pop", gestures: ["tap"] },
  { id: "browse", degrees: 60, target: "browse", gestures: ["tap"] },
  { id: "play", degrees: 120, target: "play", gestures: ["tap"] },
  { id: "playlist", degrees: 180, target: "playlist", gestures: ["tap"] },
  { id: "history", degrees: 240, target: "history", gestures: ["tap"] },
  { id: "settings", degrees: 300, target: "settings", gestures: ["tap"] }
];


export class PlayingPage implements SketchPage {
  private medallion: Medallion = new Medallion();
  private cover: Coverflow = new Coverflow();
  private label: TextLabel = new TextLabel();

  draw(g: Graphics, world: World, tick: i32): void {
    pageWash(g, world);
    this.medallion.draw(g, world, tick);
    this.cover.draw(g, world, tick);

    if (world.playing != 0) {
      const accent = world.ink(2);
      const fg = world.fg;
      g.strokeWeight(2);
      g.stroke(g.color(accent.r, accent.g, accent.b, 255));
      g.line(40, 196, 200, 196);
      const dur: I32 = <i32>world.mediaDur;
      const at: I32 = dur > 0 ? 40 + (160 * <i32>world.mediaPos) / dur : 40;
      g.fill(g.color(fg.r, fg.g, fg.b, 255));
      g.circle(at, 196, 10);
    }
    this.label.draw(g, world, tick);
  }

  // PLAYING reads its transport facts from the record; nav hooks emit no ops.
  onHit(kind: i32, sector: i32, action: i32, target: i32): void {}
  onHold(sector: i32): void {}
  onScroll(steps: i32): void {}
}
