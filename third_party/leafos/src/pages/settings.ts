/* pages/settings.ts — SETTINGS on the framework: ArcList toggles + AlongArc slider.
 *
 * The four layer rows are one ArcList of Toggle sectors (each bound to a shell
 * gate byte); the crossfade readout is a Slider placed by AlongArc in the
 * value mode reading the typed registry; the indicator bar is the page's
 * Painter over the extended state_host model (status id 70, position id 73),
 * never the frozen legacy state_core media fields. The ring declarations stay
 * the nav/action source.
 */
import { Graphics } from "../graphics";
import { World, LAYER_ORDER } from "../world";
import { SketchPage } from "./interface";
import { LAYERS, LAYER_BACKGROUND, LAYER_PAGE, LAYER_TEXT, LAYER_INDICATOR, NO_SCOPE } from "../layers";
import { RingSector, RingActions, RingComponent, PageDecl } from "./ring";
import { Device } from "../device";
import { Albatross } from "../albatross";
import * as sk from "../generated/sketch.generated";
import {
  CROSSFADE_STEP, CROSSFADE_FADE_MS_PER_UNIT, TRANSPORT_PLAYING
} from "../sound/transport";
import { deg, I32 } from "../types";
import { ViewSpec, Painter } from "../ui/view";
import {
  ViewNode, NodePool, NODE_CONTAINER, NODE_HIT, NODE_PRIMITIVE,
  TAG_PAGE_WASH, TAG_ARCLIST, TAG_ROW, TAG_LABEL, TAG_SLIDER, TAG_CUSTOM,
  TAG_NONE, NF_NO_PAINT, NF_HIT_ONLY
} from "../ui/node";
import { Environment } from "../ui/env";
import { polarToXY } from "../ui/polar";
import {
  LAYOUT_POLAR_RADIAL, LAYOUT_ARCLIST, LAYOUT_POLAR_ALONGARC
} from "../ui/layout";
import { ARCLIST_MODE_TOGGLE } from "../ui/components/polar";
import { renderLayer } from "../ui/render";
import { SliderPainter, SLIDER_MODE_VALUE } from "../ui/components/controls";

/* The registry key is data in src/settings.c (LK_SETTING_CROSSFADE = 0);
 * the page names it once, not in every gesture. CROSSFADE_STEP and the
 * crossfade ms-per-unit constant come from the sound model. */
const CROSSFADE_KEY: i32 = 0;
const TOGGLE_INNER_R: i32 = 24;
const TOGGLE_OUTER_R: i32 = 96;
const READOUT_R: i32 = 90;
const READOUT_START: I32 = deg(300);
const READOUT_STEP: I32 = deg(60);

/* Page-owned ring: angles in degrees (0 at 12 o'clock, clockwise) and links.
 * `id` names the hit sector; `target` is where a tap leads (empty = stay);
 * `gestures` names the behaviours this sector can bind. Change here, then run
 * node tools/sync-page-rings.mjs and regenerate Kestrel. */
export const RING: RingSector[] = [
  { id: "back", degrees: 0, target: "pop", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
  /* The one opted-in row: every gesture names an action and the target is
   * empty, so the C core keeps this page instead of navigating on the tap. */
  { id: "togglePlay", degrees: 60, target: "", gestures: ["tap", "hold", "motion"],
    on: { tap: "@togglePlay", hold: "@like", motion: "@seekUp" } },
  { id: "like", degrees: 120, target: "@like", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
  /* A ring sector PAIR drives the one typed setting through the two generic
   * doors: both targets are @crossfade, and the sector id says the direction. */
  { id: "seekUp", degrees: 180, target: "@seekUp", gestures: ["tap"], on: { tap: "@crossfade", hold: "", motion: "" } },
  { id: "seekDown", degrees: 240, target: "@seekDown", gestures: ["tap"], on: { tap: "@crossfade", hold: "", motion: "" } },
  /* The settings sector is an @action, not a self-navigation: a tap asks the
   * WEBSITE bridge's one ping-pong door. The core keeps this page either way. */
  { id: "settings", degrees: 300, target: "@pingpong", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } }
];

/* Page identity, read by the registry generator. */
export const PAGE: PageDecl = { id: 5, screen: "settings", module: "settings", medallion: false };

/* @action targets call DEVICE verbs, not page-local counters. The page still
 * decides which name maps to which verb; the core owns the resulting state. */
class SettingsActions extends RingActions {
  device: Device = new Device();
  alb: Albatross = new Albatross();

  run(name: string, id: string, index: i32): void {
    if (name == "togglePlay") this.device.togglePlay();
    else if (name == "like") this.device.like();
    else if (name == "crossfade") {
      /* Read once, write once: the core clamps on set, so the page cannot
       * drift past 0..100 even after a long hold. */
      const now = sk.settingGet(CROSSFADE_KEY);
      const step = id == "seekUp" ? CROSSFADE_STEP : -CROSSFADE_STEP;
      sk.settingSet(CROSSFADE_KEY, (now < 0 ? 0 : now) + step);
    }
    else if (name == "pingpong") {
      /* Status first: -1 inactive, 0/1 active with the current track. A start
       * carries the crossfade setting in ms (value * 100); a host without the
       * bridge refuses with NO_AUTHORITY. No page-local loop or latch. */
      if (this.alb.pingpongStatus() >= 0) this.alb.pingpongStop();
      else this.alb.pingpongStart(0, sk.settingGet(CROSSFADE_KEY) * CROSSFADE_FADE_MS_PER_UNIT);
    }
  }
}

export class SettingsPage implements SketchPage, Painter {
  private actions: SettingsActions = new SettingsActions();
  private ring: RingComponent = new RingComponent(RING, this.actions);
  private view: ViewSpec = new ViewSpec(24);
  private indicatorId: i16 = -1;

  constructor() {
    const root = this.view.root;
    this.view.node(root).layoutId = LAYOUT_POLAR_RADIAL;
    this.view.addChild(root, NODE_PRIMITIVE, TAG_PAGE_WASH, LAYER_BACKGROUND);

    /* Allocated before the sector rows so a row's polar hit wins the deepest
     * fallback over this full-panel painter node. */
    this.indicatorId = this.view.addChild(root, NODE_PRIMITIVE, TAG_CUSTOM, LAYER_INDICATOR);
    this.view.node(this.indicatorId).painter = this.view.addPainter(this);

    const list = this.view.addChild(root, NODE_CONTAINER, TAG_ARCLIST, LAYER_PAGE);
    const ln = this.view.node(list);
    ln.layoutId = LAYOUT_ARCLIST;
    ln.p0 = TOGGLE_INNER_R;
    ln.p1 = TOGGLE_OUTER_R;
    ln.p2 = ARCLIST_MODE_TOGGLE;
    for (let i = 0; i < LAYER_ORDER.length; i++) {
      const rid = this.view.addChild(list, NODE_HIT, TAG_ROW, LAYER_PAGE);
      const rn = this.view.node(rid);
      rn.p0 = i; /* layer gate slot */
      rn.p1 = 14; /* on-state pip diameter */
      rn.flags |= NF_NO_PAINT | NF_HIT_ONLY;
    }

    const label = this.view.addChild(root, NODE_PRIMITIVE, TAG_LABEL, LAYER_TEXT);
    const lln = this.view.node(label);
    lln.p0 = 12;
    lln.p1 = 12;
    lln.p2 = 220;
    lln.p3 = 2;

    /* One NUMERIC row bound to the get door; the set door is the ring pair
     * above. AlongArc places its text anchor on the same polar ray that
     * SliderPainter reads from p1/p2, and checks the chord width at layout. */
    const arc = this.view.addChild(root, NODE_CONTAINER, TAG_NONE, LAYER_TEXT);
    const an = this.view.node(arc);
    an.layoutId = LAYOUT_POLAR_ALONGARC;
    an.p0 = READOUT_R;
    an.p1 = READOUT_START;
    an.p2 = READOUT_STEP;

    const anchor = polarToXY(READOUT_R << 16, READOUT_START);
    const slider = this.view.addChild(arc, NODE_PRIMITIVE, TAG_SLIDER, LAYER_TEXT);
    const sn = this.view.node(slider);
    sn.p0 = CROSSFADE_KEY;
    sn.p1 = anchor.x >> 16;
    sn.p2 = anchor.y >> 16;
    sn.p3 = 20;
    sn.iw = 8 << 16;
    sn.ih = 8 << 16;
    sn.painter = this.view.addPainter(new SliderPainter(SLIDER_MODE_VALUE));
  }

  /* The indicator reads the extended state_host model: transport status
   * (id 70) and the host's audible position (id 73). */
  paint(g: Graphics, world: World, tick: i32, pool: NodePool,
        node: ViewNode, env: Environment): void {
    const ink = world.fg;
    g.fill(g.color(ink.r, ink.g, ink.b, 255));
    g.rect(24, 200, (<i32>world.mediaPosMs & 127) + 1, 4);
    if (world.mediaStatus == TRANSPORT_PLAYING) g.circle(212, 202, 10);
  }

  drawLayer(g: Graphics, world: World, tick: i32, layer: i32): void {
    renderLayer(this.view, g, world, tick, layer);
  }

  draw(g: Graphics, world: World, tick: i32): void {
    LAYERS.present(g, world, tick, this, NO_SCOPE);
  }

  onHit(kind: i32, sector: i32, action: i32, target: i32): void {
    this.ring.hit(kind, sector);
  }
  onHold(sector: i32): void { this.ring.hit(4, sector); }
  onScroll(steps: i32): void { this.ring.scroll(steps); }
}
