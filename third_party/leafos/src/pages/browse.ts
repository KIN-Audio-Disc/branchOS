/* pages/browse.ts — BROWSE on the framework: Grid + Tile inside the safe circle.
 *
 * The six slots are the page's own ring (RING) and the Grid declaration
 * (columns/rows/gap) derives tile geometry from the Environment safe square,
 * so no tile corner leaves the circular aperture. Tile covers are the shell's
 * state_host.cover handle; no art bytes cross the ABI.
 */
import { Graphics } from "../graphics";
import { World, TOKEN_SELECTION } from "../world";
import { SketchPage } from "./interface";
import { LAYERS, LAYER_BACKGROUND, LAYER_PAGE, LAYER_RING, LAYER_TEXT, NO_SCOPE } from "../layers";
import { I32 } from "../types";
import { RingSector, PageDecl } from "./ring";
import { ViewSpec } from "../ui/view";
import { RING_INNER, RING_OUTER } from "../ui/env";
import {
  NODE_CONTAINER, NODE_HIT, NODE_PRIMITIVE, TAG_RING_HIT, TAG_RING_SECTOR,
  TAG_PAGE_WASH, TAG_GRID, TAG_TILE, TAG_LABEL, NF_NO_PAINT, NF_HIT_ONLY
} from "../ui/node";
import { LAYOUT_ZSTACK, LAYOUT_GRID, LAYOUT_RING } from "../ui/layout";
import { renderLayer } from "../ui/render";

const TILES: i32 = 6;
const GRID_COLS: i32 = 3;
const GRID_ROWS: i32 = 2;
const GRID_GAP: i32 = 4;
const GRID_LINE: i32 = 2;
const GRID_RADIUS: i32 = 4;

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
export const PAGE: PageDecl = { id: 1, screen: "browse", module: "browse", medallion: false };

export class BrowsePage implements SketchPage {
  private view: ViewSpec = new ViewSpec(24);

  constructor() {
    const root = this.view.root;
    this.view.node(root).layoutId = LAYOUT_ZSTACK;
    this.view.addChild(root, NODE_PRIMITIVE, TAG_PAGE_WASH, LAYER_BACKGROUND);


    const grid = this.view.addChild(root, NODE_CONTAINER, TAG_GRID, LAYER_PAGE);
    const gn = this.view.node(grid);
    gn.layoutId = LAYOUT_GRID;
    gn.p0 = GRID_COLS;
    gn.p1 = GRID_ROWS;
    gn.p2 = GRID_GAP;
    gn.p3 = GRID_LINE;
    gn.p4 = GRID_RADIUS;
    const shown: I32 = TILES < RING.length ? TILES : RING.length;
    for (let i = 0; i < shown; i++) {
      const tid = this.view.addChild(grid, NODE_HIT, TAG_TILE, LAYER_PAGE);
      const tn = this.view.node(tid);
      tn.p0 = i;
      tn.flags |= NF_NO_PAINT | NF_HIT_ONLY;
    }

    const label = this.view.addChild(root, NODE_PRIMITIVE, TAG_LABEL, LAYER_TEXT);
    const ln = this.view.node(label);
    ln.p0 = 12;
    ln.p1 = 12;
    ln.p2 = 220;
    ln.p3 = 2; /* TOKEN_SELECTION */
  }

  drawLayer(g: Graphics, world: World, tick: i32, layer: i32): void {
    renderLayer(this.view, g, world, tick, layer);
  }

  draw(g: Graphics, world: World, tick: i32): void {
    LAYERS.present(g, world, tick, this, NO_SCOPE);
  }

  // BROWSE reads its grid from its own ring, not from nav events; no ops.
  onHit(kind: i32, sector: i32, action: i32, target: i32): void {}
  onHold(sector: i32): void {}
  onScroll(steps: i32): void {}
}
