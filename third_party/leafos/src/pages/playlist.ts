/* pages/playlist.ts — PLAYLIST on the framework: ArcList of row sectors.
 *
 * ROWS stays the page's single row declaration (the generator derives the
 * paint and hit tables from it); the generated row centres/radii set the
 * annular band inside the safe circle, and the view is a static ArcList whose
 * sector children are laid out by ArcListLayout and painted by paintArcList.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { SketchPage } from "./interface";
import { LAYERS, LAYER_BACKGROUND, LAYER_PAGE, LAYER_TEXT, NO_SCOPE } from "../layers";
import { I32 } from "../types";
import { ListRow, RingSector, PageDecl } from "./ring";
import { LIST_ROW_CENTRES, LIST_ROW_RADII } from "../generated/nav.generated";
import { ViewSpec } from "../ui/view";
import { SAFE_RADIUS } from "../ui/env";
import {
  NODE_CONTAINER, NODE_HIT, NODE_PRIMITIVE,
  TAG_PAGE_WASH, TAG_ARCLIST, TAG_ROW, TAG_LABEL,
  NF_NO_PAINT, NF_HIT_ONLY
} from "../ui/node";
import { LAYOUT_POLAR_RADIAL, LAYOUT_ARCLIST } from "../ui/layout";
import { ARCLIST_MODE_SELECTION } from "../ui/components/polar";
import { renderLayer } from "../ui/render";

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
  private view: ViewSpec = new ViewSpec(24);

  constructor() {
    const root = this.view.root;
    this.view.node(root).layoutId = LAYOUT_POLAR_RADIAL;
    this.view.addChild(root, NODE_PRIMITIVE, TAG_PAGE_WASH, LAYER_BACKGROUND);

    const centres: i32[] = LIST_ROW_CENTRES[PAGE.id];
    const radii: i32[] = LIST_ROW_RADII[PAGE.id];
    const n: I32 = centres.length < ROWS.length ? centres.length : ROWS.length;
    let lo: I32 = centres[0] - radii[0];
    let hi: I32 = centres[0] + radii[0];
    for (let i = 0; i < n; i++) {
      if (centres[i] - radii[i] < lo) lo = centres[i] - radii[i];
      if (centres[i] + radii[i] > hi) hi = centres[i] + radii[i];
    }
    const thickness: I32 = (hi - lo) / n;
    const rIn: I32 = SAFE_RADIUS - thickness * 2;
    const rOut: I32 = rIn + thickness;

    const list = this.view.addChild(root, NODE_CONTAINER, TAG_ARCLIST, LAYER_PAGE);
    const ln = this.view.node(list);
    ln.layoutId = LAYOUT_ARCLIST;
    ln.p0 = rIn;
    ln.p1 = rOut;
    ln.p2 = ARCLIST_MODE_SELECTION;
    for (let i = 0; i < n; i++) {
      const rid = this.view.addChild(list, NODE_HIT, TAG_ROW, LAYER_PAGE);
      const rn = this.view.node(rid);
      rn.p0 = i; /* row index, selection compared by paintArcList */
      rn.p1 = radii[i] * 2; /* generated row half-height -> selection pip */
      rn.flags |= NF_NO_PAINT | NF_HIT_ONLY;
    }

    const label = this.view.addChild(root, NODE_PRIMITIVE, TAG_LABEL, LAYER_TEXT);
    const lln = this.view.node(label);
    lln.p0 = 12;
    lln.p1 = 12;
    lln.p2 = 220;
    lln.p3 = 2;
  }

  drawLayer(g: Graphics, world: World, tick: i32, layer: i32): void {
    renderLayer(this.view, g, world, tick, layer);
  }

  draw(g: Graphics, world: World, tick: i32): void {
    LAYERS.present(g, world, tick, this, NO_SCOPE);
  }

  // PLAYLIST's rows come from its own ring; nav hooks emit no ops.
  onHit(kind: i32, sector: i32, action: i32, target: i32): void {}
  onHold(sector: i32): void {}
  onScroll(steps: i32): void {}
}
