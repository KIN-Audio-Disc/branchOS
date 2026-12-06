/* pages/browse.ts — BROWSE: the tile grid as a p5-shaped sketch.
 *
 * The old page read six capture structs for the same geometry. Here the six
 * slots are the page's own ring (RING below is where the count comes from, so
 * a sector added there is a tile added here), and no art bytes cross the ABI:
 * a tile's cover is the resource the SHELL bound, which state_host.cover names
 * (id 69) — the page repeats that handle and never picks a cover of its own.
 */
import { Graphics } from "../graphics";
import { World, TOKEN_SELECTION } from "../world";
import { TextLabel } from "../components";
import { SketchPage, pageWash } from "./interface";
import { I32 } from "../types";
import { RingSector, PageDecl, WedgeDecl } from "./ring";

const TILES: i32 = 6;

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
export const PAGE: PageDecl = { id: 1, screen: "browse", module: "browse", medallion: false };
export const WEDGES: WedgeDecl[] = [
  { slot: "top", center: 0, halfWidth: 8192, tap: "back", hold: "@none", tapLink: "pop" },
  { slot: "right", center: 16384, halfWidth: 8192, tap: "next", hold: "@none", tapLink: "" },
  { slot: "bottom", center: 32768, halfWidth: 8192, tap: "select", hold: "@none", tapLink: "" },
  { slot: "left", center: 49152, halfWidth: 8192, tap: "prev", hold: "@none", tapLink: "" },
];


export class BrowsePage implements SketchPage {
  private label: TextLabel = new TextLabel();

  draw(g: Graphics, world: World, tick: i32): void {
    pageWash(g, world);
    const shown: i32 = TILES < RING.length ? TILES : RING.length;
    const active = world.ink(TOKEN_SELECTION);
    const fg = world.fg;
    g.fill(g.color(active.r, active.g, active.b, 255));
    for (let i: i32 = 0; i < shown; i++) {
      const x: i32 = 12 + i * 36;
      g.rect(x, 52, 32, 44, 4);
      /* Every other tile carries the bound cover at half weight, which is the
       * grid this page has always drawn. cover 0 is "the shell bound nothing",
       * so there is no resource to name and the tile stays bare. */
      if (world.cover != 0 && (i & 1) == 0) {
        g.image(world.cover, x, 52, 32, 44, 200);
      }
    }
    g.fill(g.color(fg.r, fg.g, fg.b, 255));
    g.rect(12, 104, shown * 36 - 4, 2);
    this.label.draw(g, world, tick);
  }

  // BROWSE reads its grid from its own ring, not from nav events; no ops.
  onHit(kind: i32, sector: i32, action: i32, target: i32): void {}
  onHold(sector: i32): void {}
  onScroll(steps: i32): void {}
}
