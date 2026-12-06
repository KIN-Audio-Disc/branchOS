/* pages/playing.ts — PLAYING: one Albatross projection, one transport action.
 *
 * The page reads media time ONLY through the host's Albatross projection. It
 * never mixes in the core record's media fields: an UNKNOWN answer is a
 * named refusal, not permission to draw a different clock. The play ring door
 * is the same authority; a NO_AUTHORITY answer leaves the core untouched.
 * The page emits p5 verbs and gyrfalcon still owns every pixel. The cover blit
 * names the resource the SHELL bound (state_host.cover, id 69) and nothing
 * else: which image that handle refers to is a shell fact, so the page repeats
 * the binding and never chooses one.
 */
import { Graphics } from "../graphics";
import { Albatross } from "../albatross";
import { World, TOKEN_SELECTION } from "../world";
import { Medallion, Coverflow, TextLabel } from "../components";
import { SketchPage, pageWash } from "./interface";
import { I32 } from "../types";
import { RingSector, RingActions, RingComponent,
         PageDecl, WedgeDecl } from "./ring";

/* Page-owned ring: angles in degrees (0 at 12 o'clock, clockwise) and links.
 * `id` names the hit sector; `target` is where a tap leads (empty = stay);
 * `gestures` names the behaviours this sector can bind. Change here, then run
 * node tools/sync-page-rings.mjs and regenerate Kestrel. */
export const RING: RingSector[] = [
  { id: "back", degrees: 0, target: "pop", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
  { id: "browse", degrees: 60, target: "browse", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
  { id: "play", degrees: 120, target: "", gestures: ["tap"],
    on: { tap: "@togglePlay" } },
  { id: "playlist", degrees: 180, target: "playlist", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
  { id: "history", degrees: 240, target: "history", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
  { id: "settings", degrees: 300, target: "settings", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } }
];

/* Page identity and the four spoke wedges. Angles are clock units
 * (0 at 12 oclock, clockwise); `@none` declares no hold action. These rows
 * are the authority for as/nav.generated.ts and the generated C view. */
export const PAGE: PageDecl = { id: 2, screen: "play", module: "play", medallion: true };
export const WEDGES: WedgeDecl[] = [
  { slot: "top", center: 0, halfWidth: 8192, tap: "back", hold: "@none", tapLink: "pop" },
  { slot: "right", center: 16384, halfWidth: 8192, tap: "next", hold: "@ff", tapLink: "" },
  { slot: "bottom", center: 32768, halfWidth: 8192, tap: "play_pause", hold: "@like", tapLink: "" },
  { slot: "left", center: 49152, halfWidth: 8192, tap: "prev", hold: "@rewind", tapLink: "" },
];


/* One caller over the host's projection. A page never installs a key or
 * mounts a pack: the host owns both, and this object holds no transport state. */
const alb = new Albatross();

/* The page names the action; the host owns the transport. No local playing
 * bit is kept: NO_AUTHORITY (-1) is the door's refusal and this page flips no
 * core bit of its own when the authority cannot answer. */
class PlayingActions extends RingActions {
  run(name: string, id: string, index: i32): void {
    if (name == "togglePlay") alb.toggle();
  }
}

export class PlayingPage implements SketchPage {
  private medallion: Medallion = new Medallion();
  private cover: Coverflow = new Coverflow();
  private label: TextLabel = new TextLabel();
  private actions: PlayingActions = new PlayingActions();
  private ring: RingComponent = new RingComponent(RING, this.actions);

  draw(g: Graphics, world: World, tick: i32): void {
    pageWash(g, world);
    this.medallion.draw(g, world, tick);
    this.cover.draw(g, world, tick);

    if (world.playing != 0) {
      const accent = world.ink(TOKEN_SELECTION);
      const fg = world.fg;
      g.strokeWeight(2);
      g.stroke(g.color(accent.r, accent.g, accent.b, 255));
      g.line(40, 196, 200, 196);
      /* ONE projection: an unmeasured duration is a refusal, so the knob is
       * absent. No core-record fallback may supply a second clock. */
      const dur: I32 = alb.durationSeconds();
      if (dur > 0) {
        const atSec: I32 = alb.positionSeconds();
        if (atSec >= 0) {
          const at: I32 = 40 + (160 * atSec) / dur;
          g.fill(g.color(fg.r, fg.g, fg.b, 255));
          g.circle(at, 196, 10);
        }
      }
    }
    this.label.draw(g, world, tick);
  }

  /* The ring owns tap dispatch; time comes only from the host projection. */
  onHit(kind: i32, sector: i32, action: i32, target: i32): void {
    this.ring.hit(kind, sector);
  }
  onHold(sector: i32): void {}
  onScroll(steps: i32): void {}
}
