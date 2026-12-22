/* pages/history.ts — HISTORY on the framework: List (history mode) + Divider.
 *
 * The markers are bounded by the mounted catalog's own count (state_host /
 * pack count) and sit ON the row bands their hit records test. ROWS stays the
 * single row declaration; the divider is the one framed rule before them.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { SketchPage } from "./interface";
import { LAYERS, LAYER_BACKGROUND, LAYER_PAGE, LAYER_RING, LAYER_TEXT, NO_SCOPE } from "../layers";
import { I32 } from "../types";
import { ListRow, RingSector, PageDecl } from "./ring";
import { LIST_ROW_CENTRES, LIST_ROW_RADII } from "../generated/nav.generated";
import { ViewSpec } from "../ui/view";
import { RING_INNER, RING_OUTER } from "../ui/env";
import {
  NODE_CONTAINER, NODE_HIT, NODE_PRIMITIVE, TAG_RING_HIT, TAG_RING_SECTOR,
  TAG_PAGE_WASH, TAG_LIST, TAG_ROW, TAG_LABEL, TAG_DIVIDER,
  NF_NO_PAINT, NF_HIT_ONLY
} from "../ui/node";
import { LAYOUT_ZSTACK, LAYOUT_LIST, LAYOUT_RING, LIST_MODE_HISTORY } from "../ui/layout";
import { renderLayer } from "../ui/render";

/* Each marker sits ON the band its tap test reads. The registry generator
 * derives both the paint centre/radius and the C hit window from these rows. */
export const ROWS: ListRow[] = [
  { id: "row0", cy: 56, r: 8 },
  { id: "row1", cy: 86, r: 8 },
  { id: "row2", cy: 116, r: 8 },
  { id: "row3", cy: 146, r: 8 },
  { id: "row4", cy: 176, r: 8 },
  { id: "row5", cy: 206, r: 8 }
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
export const PAGE: PageDecl = { id: 4, screen: "history", module: "history", medallion: false };

export class HistoryPage implements SketchPage {
  private view: ViewSpec = new ViewSpec(24);

  constructor() {
    const root = this.view.root;
    this.view.node(root).layoutId = LAYOUT_ZSTACK;
    this.view.addChild(root, NODE_PRIMITIVE, TAG_PAGE_WASH, LAYER_BACKGROUND);


    const rule = this.view.addChild(root, NODE_PRIMITIVE, TAG_DIVIDER, LAYER_PAGE);
    const dn = this.view.node(rule);
    dn.p0 = 2;      /* stroke weight */
    dn.p1 = 24;     /* x0 */
    dn.p2 = 188;    /* y0 */
    dn.p3 = 216;    /* x1 */
    dn.p4 = 188;    /* y1 */

    const list = this.view.addChild(root, NODE_CONTAINER, TAG_LIST, LAYER_PAGE);
    const ln = this.view.node(list);
    ln.layoutId = LAYOUT_LIST;
    ln.p0 = LIST_MODE_HISTORY;
    ln.p1 = 32;  /* first marker centre x */
    ln.p2 = 32;  /* marker x step */
    const centres: i32[] = LIST_ROW_CENTRES[PAGE.id];
    const radii: i32[] = LIST_ROW_RADII[PAGE.id];
    const n: I32 = centres.length < ROWS.length ? centres.length : ROWS.length;
    for (let i = 0; i < n; i++) {
      const rid = this.view.addChild(list, NODE_HIT, TAG_ROW, LAYER_PAGE);
      const rn = this.view.node(rid);
      rn.p0 = centres[i];
      rn.p1 = radii[i];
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

  // HISTORY plots the record's count only; nav hooks emit no ops.
  onHit(kind: i32, sector: i32, action: i32, target: i32): void {}
  onHold(sector: i32): void {}
  onScroll(steps: i32): void {}
}
