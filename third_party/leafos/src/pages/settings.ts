/* pages/settings.ts — SETTINGS: one row per live layer gate.
 *
 * The four layer bytes of the SHELL's record are the switches. The page only
 * draws their state; the host owns the state machine.
 */
import { Graphics } from "../graphics";
import { World, TOKEN_SELECTION, LAYER_ORDER } from "../world";
import { TextLabel } from "../components";
import { SketchPage, pageWash } from "./interface";
import { LAYERS, LAYER_BACKGROUND, LAYER_PAGE, LAYER_TEXT, LAYER_INDICATOR, NO_SCOPE } from "../layers";
import { RingSector, RingActions, RingComponent, PageDecl } from "./ring";
import { Device } from "../device";
import { Albatross } from "../albatross";
import * as sk from "../generated/sketch.generated";
import {
  CROSSFADE_STEP, CROSSFADE_FADE_MS_PER_UNIT, TRANSPORT_PLAYING
} from "../sound/transport";

/* The registry key is data in src/settings.c (LK_SETTING_CROSSFADE = 0);
 * the page names it once, not in every gesture. CROSSFADE_STEP and the
 * crossfade ms-per-unit constant come from the sound model. */
const CROSSFADE_KEY: i32 = 0;

/* Fixed three-digit scratch, filled at draw time. Asc writes the digits from
 * the right, so the same buffer shows 0, 42 or 100 without allocating. */
function writeDecimal(dst: Uint8Array, value: i32): i32 {
  let v: i32 = value < 0 ? 0 : value;
  let at: i32 = dst.length;
  do {
    dst[--at] = <u8>(48 + v % 10);
    v /= 10;
  } while (v > 0 && at > 0);
  return at;
}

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


export class SettingsPage implements SketchPage {
  private label: TextLabel = new TextLabel();
  private valueDigits: Uint8Array = new Uint8Array(3);
  private actions: SettingsActions = new SettingsActions();
  private ring: RingComponent = new RingComponent(RING, this.actions);

  drawLayer(g: Graphics, world: World, tick: i32, layer: i32): void {
    if (layer == LAYER_BACKGROUND) {
      pageWash(g, world);
      return;
    }
    if (layer == LAYER_PAGE) {
      const accent = world.ink(TOKEN_SELECTION);
      const bg = world.bg;
      const fg = world.fg;
      for (let i: i32 = 0; i < LAYER_ORDER.length; i++) {
        const on: bool = world.layer(LAYER_ORDER[i]) != 0;
        const y: i32 = 48 + i * 36;
        const row = on ? accent : bg;
        g.fill(g.color(row.r, row.g, row.b, 255));
        g.rect(24, y, 192, 24, 6);
        if (on) {
          g.fill(g.color(fg.r, fg.g, fg.b, 255));
          g.circle(196, y + 12, 14);
        }
      }
      return;
    }
    if (layer == LAYER_TEXT) {
      this.label.draw(g, world, tick);
      /* One NUMERIC row bound to the get door; the set door is the ring pair
       * above. Both draw from the registry, never a page-local counter. */
      const value = sk.settingGet(CROSSFADE_KEY);
      const from = writeDecimal(this.valueDigits, value);
      g.text(this.valueDigits, 204, 64, 20, this.valueDigits.length - from,
             0, world.fg, from);
      return;
    }
    if (layer == LAYER_INDICATOR) {
      /* The indicator reads the extended state_host model: transport status
       * (id 70) and the host's audible position (id 73). The legacy state_core
       * media fields are frozen and are no longer the page read path. */
      const ink = world.fg;
      g.fill(g.color(ink.r, ink.g, ink.b, 255));
      g.rect(24, 200, (<i32>world.mediaPosMs & 127) + 1, 4);
      if (world.mediaStatus == TRANSPORT_PLAYING) g.circle(212, 202, 10);
    }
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
