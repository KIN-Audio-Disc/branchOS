/* pages/home.ts — a p5-shaped HOME while the owner designs the pie.
 *
 * The sketch owns the picture: a clear, then ONE centred `text_angle` run whose
 * angle comes from the logical tick. The engine has no rotated-text verb, so
 * leafOS's replay seam renders this op through the core's MSDF sampler — the
 * same path the host's textDraw used, now driven entirely by AS.
 */
import { Graphics } from "../graphics";
import { World } from "../world";
import { SketchPage } from "./interface";
import { Angle, deg } from "../types";
import { RingSector, RingActions, RingComponent, RingStyle,
         PageDecl, WedgeDecl } from "./ring";
import { Motion, MOTION_SMOOTH } from "../motion";

const LABEL = new Uint8Array(3); // "KIN", UTF-8; allocated once at module init
LABEL[0] = 0x4b;
LABEL[1] = 0x49;
LABEL[2] = 0x4e;

/* Page-owned ring: angles in degrees (0 at 12 o'clock, clockwise) and links.
 * `id` names the hit sector; `target` is where a tap leads (empty = stay);
 * `gestures` names the behaviours this sector can bind. Change here, then run
 * node tools/sync-page-rings.mjs and regenerate Kestrel. */
export const RING: RingSector[] = [
  { id: "back", degrees: 0, target: "pop", gestures: ["tap"] },
  { id: "browse", degrees: 60, target: "browse", gestures: ["tap", "motion"] },
  { id: "play", degrees: 120, target: "play", gestures: ["tap", "hold"] },
  { id: "playlist", degrees: 180, target: "playlist", gestures: ["tap"] },
  { id: "history", degrees: 240, target: "history", gestures: ["tap"] },
  { id: "settings", degrees: 300, target: "@bump", gestures: ["tap"] }
];

/* Page identity and the four spoke wedges. Angles are clock units
 * (0 at 12 oclock, clockwise); `@none` declares no hold action. These rows
 * are the authority for as/nav.generated.ts and the generated C view. */
export const PAGE: PageDecl = { id: 0, screen: "home", module: "home", medallion: false };
export const WEDGES: WedgeDecl[] = [
  { slot: "top", center: 0, halfWidth: 8192, tap: "back", hold: "@none", tapLink: "pop" },
  { slot: "right", center: 16384, halfWidth: 8192, tap: "next", hold: "@none" },
  { slot: "bottom", center: 32768, halfWidth: 8192, tap: "select", hold: "@none" },
  { slot: "left", center: 49152, halfWidth: 8192, tap: "prev", hold: "@none" },
];

/* The band is a style, not a second geometry table: the arcs come from RING.
 * Colours come from World ink slots, never from a packed pixel word. */
const HOME_RING_STYLE: RingStyle = {
  centerX: 120, centerY: 120,
  innerRadius: 104, outerRadius: 116, weight: 3,
  inkSlot: 0
};

/* HOME's bound state. The ring component calls these instead of the page
 * switching on sector indices; changing a RING row changes which function
 * runs without touching the router. */
class HomeActions extends RingActions {
    taps: i32 = 0;

    tap(id: string, index: i32): void { this.taps++; }
    hold(id: string, index: i32): void { this.taps += 2; }
    motion(steps: i32): void { this.taps += steps; }
    /* The settings sector's target: "@bump" runs this instead of navigating. */
    run(name: string, id: string, index: i32): void {
      if (name == "bump") this.taps += 7;
    }
}

export class HomePage implements SketchPage {
    private actions: HomeActions = new HomeActions();
    private ring: RingComponent = new RingComponent(RING, this.actions);
    private motion: Motion = new Motion(1);

    draw(g: Graphics, world: World, tick: i32): void {
        const bg = world.bg;
        g.background(g.color(bg.r, bg.g, bg.b, 255));

        // The ring is DRAWN from this page's own declaration: each arc runs
        // between the midpoints of neighbouring declared angles, so a change
        // to RING moves both the picture and the tap sectors together.
        this.ring.draw(g, world, RING, HOME_RING_STYLE);

        // Twelve degrees per 30 Hz presentation: the runtime refuses odd ticks.
        // deg(12) is the loop's historical 2184-unit step; multiplying the step
        // keeps those exact angle bytes (deg of the running total would round up).
        /* The TICK ARGUMENT is the clock: the record carries no frame count,
         * and the runtime already refuses odd and repeated ticks. */
        const angle: Angle = (deg(1) * (tick + 1)) & 0xffff;
        g.text(LABEL, 120, 120, 96, LABEL.length, angle, world.fg);

        /* A visible SMOOTH effect: the bound action retargets a Q16 tween
         * sampled through the nautilus shim. It is page state, not a device
         * fact, and it interpolates between frames instead of jumping. */
        this.motion.tick();
        g.fill(world.fg);
        g.rect(8, 8, ((this.motion.sample(0) >> 16) & 127) + 1, 4);
    }

    private retarget(): void {
        const target = (this.actions.taps & 15) * 4096;
        this.motion.to(0, this.motion.sample(0), target, 12, MOTION_SMOOTH);
    }

    onHit(kind: i32, sector: i32, action: i32, target: i32): void {
        this.ring.hit(kind, sector);
        this.retarget();
    }
    onHold(sector: i32): void { this.ring.hit(4, sector); this.retarget(); }
    onScroll(steps: i32): void { this.ring.scroll(steps); this.retarget(); }
}
