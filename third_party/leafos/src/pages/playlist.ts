/* pages/playlist.ts — PLAYLIST: six bounded rows from the live selection fact.
 *
 * The retired port unpacked a capture record for every row. This sketch reads
 * the selection the core's record carries, over the page's own ring rows.
 */
import { Graphics } from "../graphics";
import { World, TOKEN_SELECTION } from "../world";
import { TextLabel } from "../components";
import { SketchPage, pageWash } from "./interface";
import { LAYERS, LAYER_BACKGROUND, LAYER_PAGE, LAYER_TEXT, NO_SCOPE } from "../layers";
import { I32 } from "../types";
import { ListRow, RingSector, PageDecl } from "./ring";
import { LIST_ROW_CENTRES, LIST_ROW_RADII } from "../generated/nav.generated";

/* The six painted bands ARE the hit bands. These flat literals are the ONE
 * row geometry: the registry generator derives the AS paint view and the C
 * tap view from them. */
export const ROWS: ListRow[] = [
  { id: "row0", cy: 48, r: 6 },
  { id: "row1", cy: 64, r: 6 },
  { id: "row2", cy: 80, r: 6 },
  { id: "row3", cy: 96, r: 6 },
  { id: "row4", cy: 112, r: 6 },
  { id: "row5", cy: 128, r: 6 }
];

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

/* Page identity, read by the registry generator. */
export const PAGE: PageDecl = { id: 3, screen: "playlist", module: "playlist", medallion: false };

export class PlaylistPage implements SketchPage {
  private label: TextLabel = new TextLabel();

  drawLayer(g: Graphics, world: World, tick: i32, layer: i32): void {
    if (layer == LAYER_BACKGROUND) {
      pageWash(g, world);
      return;
    }
    if (layer == LAYER_PAGE) {
      const centres: i32[] = LIST_ROW_CENTRES[PAGE.id];
      const radii: i32[] = LIST_ROW_RADII[PAGE.id];
      const accent = world.ink(TOKEN_SELECTION);
      const fg = world.fg;
      for (let i: i32 = 0; i < centres.length; i++) {
        if (i == <i32>world.selection) {
          g.fill(g.color(accent.r, accent.g, accent.b, 255));
        } else {
          g.fill(g.color(fg.r, fg.g, fg.b, 255));
        }
        g.rect(18, centres[i] - radii[i], 204, 2 * radii[i], 3);
      }
      return;
    }
    if (layer == LAYER_TEXT) this.label.draw(g, world, tick);
  }

  draw(g: Graphics, world: World, tick: i32): void {
    LAYERS.present(g, world, tick, this, NO_SCOPE);
  }

  // PLAYLIST's rows come from its own ring; nav hooks emit no ops.
  onHit(kind: i32, sector: i32, action: i32, target: i32): void {}
  onHold(sector: i32): void {}
  onScroll(steps: i32): void {}
}
