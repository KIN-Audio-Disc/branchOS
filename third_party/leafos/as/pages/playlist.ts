/* pages/playlist.ts — PLAYLIST: six bounded rows from the live selection fact.
 *
 * The retired port unpacked a capture record for every row. This sketch reads
 * the selection the core's record carries, over the page's own ring rows.
 */
import { Graphics } from "../graphics";
import { World, TOKEN_SELECTION } from "../world";
import { TextLabel } from "../components";
import { SketchPage, pageWash } from "./interface";
import { I32 } from "../types";
import { RingSector, PageDecl, WedgeDecl } from "./ring";

const ROWS: i32 = 6;

/* Page-owned ring: angles in degrees (0 at 12 o'clock, clockwise) and links.
 * `id` names the hit sector; `target` is where a tap leads (empty = stay);
 * `gestures` names the behaviours this sector can bind. Change here, then run
 * node tools/sync-page-rings.mjs and regenerate Kestrel. */
export const RING: RingSector[] = [
  { id: "back", degrees: 0, target: "pop", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
  { id: "browse", degrees: 60, target: "browse", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
  { id: "play", degrees: 120, target: "play", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
  { id: "playlist", degrees: 180, target: "playlist", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
  { id: "history", degrees: 240, target: "history", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
  { id: "settings", degrees: 300, target: "settings", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } }
];

/* Page identity and the four spoke wedges. Angles are clock units
 * (0 at 12 oclock, clockwise); `@none` declares no hold action. These rows
 * are the authority for as/nav.generated.ts and the generated C view. */
export const PAGE: PageDecl = { id: 3, screen: "playlist", module: "playlist", medallion: false };
export const WEDGES: WedgeDecl[] = [
  { slot: "top", center: 0, halfWidth: 8192, tap: "back", hold: "@none", tapLink: "pop" },
  { slot: "right", center: 16384, halfWidth: 8192, tap: "next", hold: "@none", tapLink: "" },
  { slot: "bottom", center: 32768, halfWidth: 8192, tap: "select", hold: "@none", tapLink: "" },
  { slot: "left", center: 49152, halfWidth: 8192, tap: "prev", hold: "@none", tapLink: "" },
];


export class PlaylistPage implements SketchPage {
  private label: TextLabel = new TextLabel();

  draw(g: Graphics, world: World, tick: i32): void {
    pageWash(g, world);
    const rows: i32 = ROWS < RING.length ? ROWS : RING.length;
    const accent = world.ink(TOKEN_SELECTION);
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
