/* pages/home.ts — a p5-shaped HOME while the owner designs the pie.
 *
 * The sketch owns the picture: a clear, a ring of six rotated labels, ONE
 * centred upright KIN run and the tick-driven motion rect. Angles, labels,
 * hits and text ink each have one declaration here.
 */
import { Graphics, CENTRE, LEFT, textCentreBaseline } from "../graphics";
import { World, TOKEN_TEXT } from "../world";
import { authoredWorld } from "../world_author";
import { Colour } from "../generated/sketch.generated";
import { SketchPage } from "./interface";
import { LAYERS, LAYER_BACKGROUND, LAYER_RING, LAYER_TEXT, LAYER_INDICATOR, NO_SCOPE } from "../layers";
import { RingSector, RingActions, RingComponent, RingStyle, PageDecl } from "./ring";
import { Motion, MOTION_SMOOTH } from "../motion";

const LABEL = new Uint8Array(3); // "KIN", UTF-8; allocated once at module init
LABEL[0] = 0x4b;
LABEL[1] = 0x49;
LABEL[2] = 0x4e;
const LABEL_EM: i32 = 48;
const HOME_STROKE_WEIGHT: i32 = 8;
const HOME_BAND: Colour = { r: 0, g: 0, b: 255, a: 255 };
const HOME_FACE: Colour = { r: 255, g: 255, b: 255, a: 255 };

/* Page-owned ring: angles in degrees (0 at 12 o'clock, clockwise) and links.
 * `id` names the hit sector; `target` is where a tap leads (empty = stay);
 * `gestures` names the behaviours this sector can bind. Change here, then run
 * node tools/sync-page-rings.mjs and regenerate Kestrel. */
export const RING: RingSector[] = [
    { id: "back", degrees: 0, target: "pop", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
    { id: "browse", degrees: 60, target: "browse", gestures: ["tap", "motion"], on: { tap: "", hold: "", motion: "" } },
    { id: "play", degrees: 120, target: "play", gestures: ["tap", "hold"], on: { tap: "", hold: "", motion: "" } },
    { id: "playlist", degrees: 180, target: "playlist", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
    { id: "history", degrees: 240, target: "history", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
    { id: "settings", degrees: 300, target: "@bump", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
    { id: "gift", degrees: 330, target: "@gift", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
];

/* Page identity, read by the registry generator. */
export const PAGE: PageDecl = { id: 0, screen: "home", module: "home", medallion: false };
/* The band is a style, not a second geometry table: the arcs come from RING.
 * Colours come from World ink slots, never from a packed pixel word. */
const HOME_RING_STYLE: RingStyle = {
    centerX: 120,
    centerY: 120,
    innerRadius: 104,
    outerRadius: 116,
    labelRadius: 90,
    labelSize: 24,
    labelWeight: HOME_STROKE_WEIGHT,
    labelBand: HOME_BAND,
    labelFace: HOME_FACE,
    weight: 8,
    inkSlot: TOKEN_TEXT,
};

/* HOME's bound state. The ring component calls these instead of the page
 * switching on sector indices; changing a RING row changes which function
 * runs without touching the router. */
class HomeActions extends RingActions {
    taps: i32 = 0;
    /* The generated action id of the hit, set by the page before dispatch. */
    action: u8 = 0;

    tap(id: string, index: i32): void {
        this.taps++;
    }
    hold(id: string, index: i32): void {
        this.taps += 2;
    }
    motion(steps: i32): void {
        this.taps += steps;
    }
    /* The settings sector's target: "@bump" runs this instead of navigating.
     * "@gift" records an AS-ONLY fact in the ONE authored store — no C
     * producer, no new ABI door, no wire id, no second mirror. */
    run(name: string, id: string, index: i32): void {
        if (name == "bump") this.taps += 7;
        if (name == "gift") authoredWorld().recordGift(this.action, <u8>index);
    }
}

export class HomePage implements SketchPage {
    private actions: HomeActions = new HomeActions();
    private ring: RingComponent = new RingComponent(RING, this.actions);
    private motion: Motion = new Motion(1);

    drawLayer(g: Graphics, world: World, tick: i32, layer: i32): void {
        if (layer == LAYER_BACKGROUND) {
            const bg = world.bg;
            g.background(g.color(bg.r, bg.g, bg.b, 255));
            return;
        }
        if (layer == LAYER_RING) {
            // The ring is DRAWN from this page's own declaration: each arc runs
            // between the midpoints of neighbouring declared angles, so a change
            // to RING moves both the picture and the tap sectors together.
            this.ring.draw(g, world, RING, HOME_RING_STYLE);
            return;
        }
        if (layer == LAYER_TEXT) {
            /* One closed segment holds the scoped band, CENTRE alignment and run;
             * pop() restores the rect style before the tick-driven rect. */
            g.flush();
            g.push();
            g.textStroke(HOME_BAND);
            g.textStrokeWeight(HOME_STROKE_WEIGHT);
            g.textAlign(CENTRE);
            g.text(
                LABEL,
                HOME_RING_STYLE.centerX,
                HOME_RING_STYLE.centerY + textCentreBaseline(LABEL_EM),
                LABEL_EM,
                LABEL.length,
                0,
                world.fg,
            );
            g.textAlign(LEFT);
            g.pop();
            return;
        }
        if (layer == LAYER_INDICATOR) {
            /* A visible SMOOTH effect: the bound action retargets a Q16 tween
             * sampled through the nautilus shim. It is page state, not a device
             * fact, and it interpolates between frames instead of jumping. */
            this.motion.tick();
            g.fill(world.fg);
            g.rect(8, 8, ((this.motion.sample(0) >> 16) & 127) + 1, 4);
        }
    }

    /* Compatibility surface: the same fixed z walk the presentation uses. */
    draw(g: Graphics, world: World, tick: i32): void {
        LAYERS.present(g, world, tick, this, NO_SCOPE);
    }

    private retarget(): void {
        const target = (this.actions.taps & 15) * 4096;
        this.motion.to(0, this.motion.sample(0), target, 12, MOTION_SMOOTH);
    }

    onHit(kind: i32, sector: i32, action: i32, target: i32): void {
        this.actions.action = <u8>action;
        this.ring.hit(kind, sector);
        this.retarget();
    }
    onHold(sector: i32): void {
        this.ring.hit(4, sector);
        this.retarget();
    }
    onScroll(steps: i32): void {
        this.ring.scroll(steps);
        this.retarget();
    }
}
