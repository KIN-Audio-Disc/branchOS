/* pages/history.ts — HISTORY: a bounded plot of the catalog's own count.
 *
 * The markers are bounded by the mounted catalog's release count, which the
 * core's state record carries. No captured raster rows cross this boundary.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { TextLabel } from "../components";
import { SketchPage, pageWash } from "./interface";
import { I32 } from "../types";
import { RingSector } from "./ring";

const MARKERS: i32 = 6;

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


export class HistoryPage implements SketchPage {
  private label: TextLabel = new TextLabel();

  draw(g: Graphics, world: World, tick: i32): void {
    pageWash(g, world);
    const packs: I32 = <i32>world.packCount;
    const count: i32 = packs < MARKERS ? packs : MARKERS;
    const fg = world.fg;
    const accent = world.ink(2);
    g.strokeWeight(2);
    g.stroke(g.color(fg.r, fg.g, fg.b, 255));
    g.line(24, 188, 216, 188);
    for (let i: i32 = 0; i < count; i++) {
      g.fill(g.color(accent.r, accent.g, accent.b, 255));
      g.circle(32 + i * 32, 188 - ((i + 1) * 12), 8);
    }
    this.label.draw(g, world, tick);
  }

  // HISTORY plots the record's count only; nav hooks emit no ops.
  onHit(kind: i32, sector: i32, action: i32, target: i32): void {}
  onHold(sector: i32): void {}
  onScroll(steps: i32): void {}
}
