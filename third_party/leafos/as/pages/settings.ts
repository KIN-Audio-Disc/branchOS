/* pages/settings.ts — SETTINGS: one row per live layer gate.
 *
 * The four layer bytes of the SHELL's record are the switches. The page only
 * draws their state; the host owns the state machine.
 */
import { Graphics } from "../graphics";
import { World, TOKEN_SELECTION, LAYER_ORDER } from "../world";
import { TextLabel } from "../components";
import { SketchPage, pageWash } from "./interface";
import { RingSector, RingActions, RingComponent,
         PageDecl, WedgeDecl } from "./ring";
import { Device } from "../device";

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
  { id: "seekUp", degrees: 180, target: "@seekUp", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
  { id: "seekDown", degrees: 240, target: "@seekDown", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
  { id: "settings", degrees: 300, target: "settings", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } }
];

/* Page identity and the four spoke wedges. Angles are clock units
 * (0 at 12 oclock, clockwise); `@none` declares no hold action. These rows
 * are the authority for as/nav.generated.ts and the generated C view. */
export const PAGE: PageDecl = { id: 5, screen: "settings", module: "settings", medallion: false };
export const WEDGES: WedgeDecl[] = [
  { slot: "top", center: 0, halfWidth: 8192, tap: "back", hold: "@none", tapLink: "pop" },
  { slot: "right", center: 16384, halfWidth: 8192, tap: "next", hold: "@none", tapLink: "" },
  { slot: "bottom", center: 32768, halfWidth: 8192, tap: "select", hold: "@none", tapLink: "" },
  { slot: "left", center: 49152, halfWidth: 8192, tap: "prev", hold: "@none", tapLink: "" },
];

/* @action targets call DEVICE verbs, not page-local counters. The page still
 * decides which name maps to which verb; the core owns the resulting state. */
class SettingsActions extends RingActions {
  device: Device = new Device();

  run(name: string, id: string, index: i32): void {
    if (name == "togglePlay") this.device.togglePlay();
    else if (name == "like") this.device.like();
    else if (name == "seekUp") this.device.seek(8);
    else if (name == "seekDown") this.device.seek(-8);
  }
}


export class SettingsPage implements SketchPage {
  private label: TextLabel = new TextLabel();
  private actions: SettingsActions = new SettingsActions();
  private ring: RingComponent = new RingComponent(RING, this.actions);

  draw(g: Graphics, world: World, tick: i32): void {
    pageWash(g, world);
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
    this.label.draw(g, world, tick);

    /* Both readbacks come from the core's own record — the one live fact the
     * tick emits — so this page keeps no second answer to "is it playing" or
     * "where is the position". */
    g.fill(g.color(fg.r, fg.g, fg.b, 255));
    g.rect(24, 200, (<i32>world.mediaPos & 127) + 1, 4);
    if (world.playing != 0) g.circle(212, 202, 10);
  }

  onHit(kind: i32, sector: i32, action: i32, target: i32): void {
    this.ring.hit(kind, sector);
  }
  onHold(sector: i32): void { this.ring.hit(4, sector); }
  onScroll(steps: i32): void { this.ring.scroll(steps); }
}
