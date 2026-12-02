/* pages/playlist.ts — PLAYLIST: six bounded rows from the live selection fact.
 *
 * The retired port unpacked a capture record for every row. This sketch reads
 * the selection the core's record carries, over the page's own ring rows.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { TextLabel } from "../components";
import { SketchPage, pageWash } from "./interface";
import { I32 } from "../types";
import { RingSector } from "./ring";

const ROWS: i32 = 6;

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


export class PlaylistPage implements SketchPage {
  private label: TextLabel = new TextLabel();

  draw(g: Graphics, world: World, tick: i32): void {
    pageWash(g, world);
    const rows: i32 = ROWS < RING.length ? ROWS : RING.length;
    const accent = world.ink(2);
    const fg = world.fg;
    for (let i: i32 = 0; i < rows; i++) {
      const y: i32 = 44 + i * 24;
      if (i == <i32>world.selection) {
        g.fill(g.color(accent.r, accent.g, accent.b, 255));
      } else {
        g.fill(g.color(fg.r, fg.g, fg.b, 255));
      }
      g.rect(18, y, 204, 18, 3);
    }
    this.label.draw(g, world, tick);
  }

  // PLAYLIST's rows come from its own ring; nav hooks emit no ops.
  onHit(kind: i32, sector: i32, action: i32, target: i32): void {}
  onHold(sector: i32): void {}
  onScroll(steps: i32): void {}
}
