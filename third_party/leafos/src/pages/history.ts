/* pages/history.ts — HISTORY on the framework: ArcList (derived charts).
 *
 * The markers are bounded by the mounted catalog's own count (state_host /
 * pack count) and sit ON the row sectors their hit records test. ROWS stays
 * the single row declaration; the generated centres/radii set the annular
 * band, and the divider is the polar chord projection before the rows.
 *
 * Phase 1 Charts: the ArcList paints SIX derived chart rows (now-playing
 * authority, three consent-gated top genres, encounter histogram peak and
 * last-seen) from confirmed state_host facts and the one AS-only encounter
 * summary — never only world.packCount. With no encounter data the named
 * NO_AUTHORITY / PARTIAL_PROFILE refusal is drawn in the text layer.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { SketchPage } from "./interface";
import { LAYERS, LAYER_BACKGROUND, LAYER_PAGE, LAYER_TEXT, NO_SCOPE } from "../layers";
import { I32, deg } from "../types";
import { ListRow, RingSector, PageDecl } from "./ring";
import { LIST_ROW_CENTRES, LIST_ROW_RADII } from "../generated/nav.generated";
import { ViewSpec, Painter } from "../ui/view";
import { ViewNode, NodePool, NO_NODE, NF_NO_PAINT, NF_HIT_ONLY } from "../ui/node";
import { SAFE_RADIUS, packRgba, Environment } from "../ui/env";
import { polarToXY } from "../ui/polar";
import {
  NODE_CONTAINER, NODE_HIT, NODE_PRIMITIVE,
  TAG_PAGE_WASH, TAG_ARCLIST, TAG_ROW, TAG_LABEL, TAG_DIVIDER, TAG_CUSTOM
} from "../ui/node";
import { LAYOUT_POLAR_RADIAL, LAYOUT_ARCLIST } from "../ui/layout";
import { MOD_FILL } from "../ui/modifiers";
import { ARCLIST_MODE_CHARTS, paintArcList } from "../ui/components/polar";
import { renderLayer } from "../ui/render";
import { Colour } from "../generated/sketch.generated";
import { streetpassStore, SP_NONE, SP_PARTIAL_PROFILE } from "../streetpass/store";
import { AvatarReadout, AsciiRun } from "../streetpass/avatar";
import { ChartModel, CHART_ROWS } from "../streetpass/charts";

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

function colourWord(c: Colour): i32 {
  return packRgba(c.r, c.g, c.b, c.a);
}

class ChartsArcListPainter implements Painter {
  private avatar: AvatarReadout = new AvatarReadout();
  private chart: ChartModel = new ChartModel();

  paint(g: Graphics, world: World, tick: I32, pool: NodePool,
        node: ViewNode, env: Environment): void {
    this.avatar.read(world, streetpassStore());
    this.chart.read(world, streetpassStore(), this.avatar);
    const accent: i32 = colourWord(world.accent);
    const fg: i32 = colourWord(world.fg);
    const bg: i32 = colourWord(world.bg);
    let id: i16 = node.firstChild;
    let i: I32 = 0;
    while (id != NO_NODE) {
      const child = pool.nodeAt(id);
      const v: I32 = this.chart.rowValue[i];
      child.mods[0].a = v > 0 ? accent
        : (this.chart.authority == SP_PARTIAL_PROFILE ? fg : bg);
      child.p1 = v > 0 ? 6 + (v >> 4) : 0;
      id = child.nextSibling;
      i += 1;
    }
    paintArcList(g, world, tick, pool, node, env);
  }
}

class ChartsTextPainter implements Painter {
  private avatar: AvatarReadout = new AvatarReadout();
  private chart: ChartModel = new ChartModel();
  private run: AsciiRun = new AsciiRun(24);

  paint(g: Graphics, world: World, tick: I32, pool: NodePool,
        node: ViewNode, env: Environment): void {
    this.avatar.read(world, streetpassStore());
    this.chart.read(world, streetpassStore(), this.avatar);
    const ink = g.color(world.fg.r, world.fg.g, world.fg.b, world.fg.a);
    if (this.chart.authority != SP_NONE) {
      const refusal = this.chart.refusalText();
      g.text(refusal, 48, 48, 8, refusal.length, 0, ink);
    }
    this.run.clear();
    this.run.putChar(67); this.run.putChar(72); this.run.putChar(32);
    for (let i = 0; i < CHART_ROWS; i++) {
      this.run.putUint(<u32>this.chart.rowValue[i]);
      if (i + 1 < CHART_ROWS) this.run.putChar(47);
    }
    g.text(this.run.bytes, 48, 62, 8, this.run.len, 0, ink);
  }
}

export class HistoryPage implements SketchPage {
  private view: ViewSpec = new ViewSpec(24);

  constructor() {
    const root = this.view.root;
    this.view.node(root).layoutId = LAYOUT_POLAR_RADIAL;
    this.view.addChild(root, NODE_PRIMITIVE, TAG_PAGE_WASH, LAYER_BACKGROUND);

    const rule = this.view.addChild(root, NODE_PRIMITIVE, TAG_DIVIDER, LAYER_PAGE);
    const dn = this.view.node(rule);
    const pA = polarToXY((SAFE_RADIUS - 12) << 16, deg(210));
    const pB = polarToXY((SAFE_RADIUS - 12) << 16, deg(330));
    dn.p0 = 2; /* stroke weight */
    dn.p1 = pA.x >> 16;
    dn.p2 = pA.y >> 16;
    dn.p3 = pB.x >> 16;
    dn.p4 = pB.y >> 16;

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
    ln.p2 = ARCLIST_MODE_CHARTS;
    ln.painter = this.view.addPainter(new ChartsArcListPainter());
    for (let i = 0; i < n; i++) {
      const rid = this.view.addChild(list, NODE_HIT, TAG_ROW, LAYER_PAGE);
      const rn = this.view.node(rid);
      rn.p0 = i; /* row index, bounded by the generated row table */
      rn.p1 = radii[i] * 2; /* generated row half-height */
      rn.flags |= NF_NO_PAINT | NF_HIT_ONLY;
      this.view.addModifier(rid, MOD_FILL, packRgba(0, 0, 0, 255));
    }

    const label = this.view.addChild(root, NODE_PRIMITIVE, TAG_LABEL, LAYER_TEXT);
    const lln = this.view.node(label);
    lln.p0 = 12;
    lln.p1 = 12;
    lln.p2 = 220;
    lln.p3 = 2;

    const readout = this.view.addChild(root, NODE_PRIMITIVE, TAG_CUSTOM, LAYER_TEXT);
    this.view.node(readout).painter = this.view.addPainter(new ChartsTextPainter());
  }

  drawLayer(g: Graphics, world: World, tick: i32, layer: i32): void {
    renderLayer(this.view, g, world, tick, layer);
  }

  draw(g: Graphics, world: World, tick: i32): void {
    LAYERS.present(g, world, tick, this, NO_SCOPE);
  }

  // HISTORY plots derived charts from confirmed host facts / AS-only summary;
  // nav hooks emit no ops.
  onHit(kind: i32, sector: i32, action: i32, target: i32): void {}
  onHold(sector: i32): void {}
  onScroll(steps: i32): void {}
}
