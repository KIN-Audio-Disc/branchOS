/* pages/browse.ts — BROWSE on the framework: PolarGrid (two rings of cells).
 *
 * The six slots are cells of a registered PolarGridSpec: two annular rings of
 * three sectors, each laid out as a PolarRegion and projected at the op edge
 * to a thick stroked arc (§10.5). Cover blits use the cell's box projection;
 * no tile corner leaves the circular aperture. Tile covers are the shell's
 * state_host.cover handle; no art bytes cross the ABI.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { SketchPage } from "./interface";
import { LAYERS, LAYER_BACKGROUND, LAYER_PAGE, LAYER_TEXT, NO_SCOPE } from "../layers";
import { I32 } from "../types";
import { RingSector, PageDecl } from "./ring";
import { ViewSpec } from "../ui/view";
import { PolarGridSpec, registerPolarGrid } from "../ui/polar";
import {
  NODE_CONTAINER, NODE_HIT, NODE_PRIMITIVE,
  TAG_PAGE_WASH, TAG_POLAR_GRID, TAG_TILE, TAG_LABEL,
  NF_NO_PAINT, NF_HIT_ONLY
} from "../ui/node";
import { LAYOUT_POLAR_RADIAL, LAYOUT_POLARGRID } from "../ui/layout";
import { renderLayer } from "../ui/render";

const TILES: i32 = 6;
const GRID_RINGS: i32 = 2;
const GRID_SECTORS: i32 = 3;
const GRID_INNER_R: i32 = 20;
const GRID_OUTER_R: i32 = 92;
const GRID_GAP: i32 = 4;

function browseGridId(): i32 {
  const spec = new PolarGridSpec();
  const step: I32 = (GRID_OUTER_R - GRID_INNER_R) / GRID_RINGS;
  spec.addRing(GRID_INNER_R << 16, (GRID_INNER_R + step - GRID_GAP) << 16,
               GRID_SECTORS, 0);
  spec.addRing((GRID_INNER_R + step) << 16, GRID_OUTER_R << 16,
               GRID_SECTORS, 0);
  return registerPolarGrid(spec);
}
const BROWSE_GRID_ID: i32 = browseGridId();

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
    this.view.node(root).layoutId = LAYOUT_POLAR_RADIAL;
    this.view.addChild(root, NODE_PRIMITIVE, TAG_PAGE_WASH, LAYER_BACKGROUND);

    const grid = this.view.addChild(root, NODE_CONTAINER, TAG_POLAR_GRID, LAYER_PAGE);
    const gn = this.view.node(grid);
    gn.layoutId = LAYOUT_POLARGRID;
    gn.aux = BROWSE_GRID_ID;
    gn.p0 = 1; /* cover blit on alternating cells */
    gn.p1 = 1; /* indicator arc at the safe edge */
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
