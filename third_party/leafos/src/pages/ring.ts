/* ring.ts — the typed shape and one derived geometry fact for page-owned rings.
 *
 * A page declares `export const RING: RingSector[] = [...]`; the generator
 * turns each `degrees` into the clock units Kestrel resolves and leaves an
 * empty `target` as "stay on this page". `id` is the sector's NAME in the hit
 * record — it is not where the sector leads. `gestures` names what this sector
 * can do; the binding layer attaches behaviour to those names. This module
 * holds no SECTOR table of its own: it types the declaration, owns the shared
 * label style and derives the geometry. A row may also declare `on: {tap: "@name", ...}`; a bound gesture
 * overrides its default behaviour, while an absent one keeps it.
 */
import { Graphics, CENTRE, LEFT, bamCosQ16, bamSinQ16, textCentreBaseline } from "../graphics";
import { World, TOKEN_TEXT } from "../world";
import { Colour } from "../generated/sketch.generated";
import { Angle, I32, Slot, deg } from "../types";

export const GESTURE_TAP = "tap";
export const GESTURE_HOLD = "hold";
export const GESTURE_MOTION = "motion";

/* Optional per-gesture bindings. Empty means unbound; every row gets a
 * default instance, so the old declaration form still compiles unchanged. */
export class RingBindings {
    tap: string = "";
    hold: string = "";
    motion: string = "";
}

export class RingSector {
    id: string = "";
    degrees: u16 = 0;
    target: string = "";
    gestures: string[] = [GESTURE_TAP];
    on: RingBindings = new RingBindings();
}

/* Page identity is ALSO page-owned. The generators read this declaration
 * without an AS compiler, so its shape stays a flat row of literals: no
 * methods, no computed fields, no imported constants. */
export class PageDecl {
    id: u8 = 0;
    screen: string = "";
    module: string = "";
    medallion: bool = false;
}

/* A list page declares its row CENTRE and half-height in panel pixels. The
 * generator turns these flat literals into the AS paint view and the C hit
 * view; `cy - r .. cy + r` is the band both consumers test, so a row cannot
 * paint in one place and answer a tap in another. */
export class ListRow {
    id: string = "";
    cy: i32 = 0;
    r: i32 = 0;
}

/* The one NAVIGATION boundary is a flat literal here so the generator can
 * emit it to both AS and C; drawing edges in RingStyle stay page paint facts.
 * `radius < medallion` is the hub, everything else is the ring. */
export const NAV_MEDALLION_R: i32 = 88;

/* A reusable drawing contract: the band's edges and stroke weight are page
 * style, and the colour is a World token (TOKEN_TEXT/BASE/SELECTION), never a
 * packed pixel word. */
export class RingStyle {
    centerX: I32 = 120;
    centerY: I32 = 120;
    innerRadius: I32 = 104;
    outerRadius: I32 = 116;
    labelRadius: I32 = 116;
    labelSize: I32 = 48;
    labelWeight: I32 = 8;
    labelFace: Colour = { r: 255, g: 255, b: 255, a: 255 };
    labelBand: Colour = { r: 0, g: 0, b: 255, a: 255 };
    weight: I32 = 20;
    inkSlot: Slot = TOKEN_TEXT;
    /* A page may replace the per-sector navigation arcs with its own ring
     * painting while keeping the labels and hit routing. PLAYING uses one
     * full ring plus one progress arc instead of six sector arcs. */
    paintArcs: bool = true;
}

function bindingFor(sector: RingSector, gesture: string): string {
    if (gesture == GESTURE_TAP) return sector.on.tap;
    if (gesture == GESTURE_HOLD) return sector.on.hold;
    if (gesture == GESTURE_MOTION) return sector.on.motion;
    return "";
}

/* Actions are named without the declaration's '@': that prefix marks an
 * action link, not part of the verb a page handles. Both `target: "@name"`
 * and `on: { tap: "@name" }` therefore reach `run("name", ...)` the same
 * way, and a handler can compare one bare name. */
function runBinding(actions: RingActions, name: string, sector: RingSector, index: i32): void {
    const bare = name.length > 0 && name.charAt(0) == "@" ? name.substring(1) : name;
    actions.run(bare, sector.id, index);
}

export function hasGesture(sector: RingSector, gesture: string): bool {
    for (let i = 0; i < sector.gestures.length; i++) {
        if (sector.gestures[i] == gesture) return true;
    }
    return false;
}

const HIT_SECTOR: i32 = 1; /* LK_NAV_HIT_SECTOR */
const HIT_SECTOR_HOLD: i32 = 4; /* LK_NAV_HIT_SECTOR_HOLD */
const LEFTWARD_FROM: Angle = deg(90);
const LEFTWARD_TO: Angle = deg(270);
const HALF_TURN: Angle = deg(180);

/** RADIAL_OS.md §9: a tangent reading leftwards is flipped by half a turn.
 * The predicate is on the angle, never on a rounded cosine. */
function labelDirection(degrees: u16): Angle {
    const tangent: Angle = deg(<i32>degrees);
    return tangent > LEFTWARD_FROM && tangent < LEFTWARD_TO ? tangent + HALF_TURN : tangent;
}

/* The binding surface a page implements. Names are the page's own: a page
 * can route a tap to a function, a hold to another, and motion to a state
 * object, without touching C. */
export class RingActions {
    tap(id: string, index: i32): void {}
    hold(id: string, index: i32): void {}
    motion(steps: i32): void {}
    /* A target beginning with '@' names an action here instead of a page. */
    run(name: string, id: string, index: i32): void {}
}

/* One reusable component per page: it owns no geometry, only dispatch. The
 * generator reads RING; this component reads the same rows at runtime. */
export class RingComponent {
    private labels: Uint8Array[] = [];
    sectors: RingSector[];
    actions: RingActions;

    constructor(sectors: RingSector[], actions: RingActions) {
        this.sectors = sectors;
        this.actions = actions;
        /* Painting moved to src/ui/components/ring.ts; this component owns
         * only the hit dispatch, so it no longer allocates label copies. */
    }

    hit(kind: i32, index: i32): void {
        if (index < 0 || index >= this.sectors.length) return;
        const sector = this.sectors[index];
        if (kind == HIT_SECTOR && hasGesture(sector, GESTURE_TAP)) {
            const bound = bindingFor(sector, GESTURE_TAP);
            const target = sector.target;
            if (bound.length > 0) runBinding(this.actions, bound, sector, index);
            else if (target.length > 0 && target.charAt(0) == "@")
                runBinding(this.actions, target.substring(1), sector, index);
            else this.actions.tap(sector.id, index);
        } else if (kind == HIT_SECTOR_HOLD && hasGesture(sector, GESTURE_HOLD)) {
            const bound = bindingFor(sector, GESTURE_HOLD);
            const target = sector.target;
            if (bound.length > 0) runBinding(this.actions, bound, sector, index);
            else if (target.length > 0 && target.charAt(0) == "@")
                runBinding(this.actions, target.substring(1), sector, index);
            else this.actions.hold(sector.id, index);
        }
    }

    scroll(steps: i32): void {
        if (steps == 0) return;
        for (let i = 0; i < this.sectors.length; i++) {
            if (hasGesture(this.sectors[i], GESTURE_MOTION)) {
                const sector = this.sectors[i];
                const bound = bindingFor(sector, GESTURE_MOTION);
                if (bound.length > 0) runBinding(this.actions, bound, sector, i);
                else this.actions.motion(steps);
                return;
            }
        }
    }

    /* Optional painter: one arc per declared sector, from the midpoint with
     * its previous neighbour to the midpoint with its next. The stroke order
     * and the World-ink door are shared by every page that opts in. */
    draw(g: Graphics, world: World, sectors: RingSector[], style: RingStyle): void {
        g.noFill();
        g.stroke(world.ink(style.inkSlot));
        g.strokeWeight(style.weight);
        const diameter: I32 = style.outerRadius * 2;
        if (style.paintArcs) {
            for (let i = 0; i < sectors.length; i++) {
                const current = sectors[i];
                const previous = sectors[(i + sectors.length - 1) % sectors.length];
                const next = sectors[(i + 1) % sectors.length];
                const start: Angle = deg(ringMidpoint(previous.degrees, current.degrees));
                const stop: Angle = deg(ringMidpoint(current.degrees, next.degrees));
                g.arc(style.centerX, style.centerY, diameter, diameter, start, stop);
            }
        }
        /* One closed segment per label: a segment inherits no state, so the
         * transform, band and run must commit together. CENTRE does the
         * sequence-width/2 move in the wire; the tangent and flip are the
         * RADIAL_OS.md §9 orientation. */
        g.textAlign(CENTRE);
        for (let i = 0; i < sectors.length; i++) {
            g.flush();
            const radial: Angle = deg(<i32>sectors[i].degrees - 90);
            const ux: I32 = bamCosQ16(radial);
            const uy: I32 = bamSinQ16(radial);
            const anchorX: I32 = (style.centerX + ((ux * style.labelRadius) >> 16)) << 16;
            const anchorY: I32 = (style.centerY + ((uy * style.labelRadius) >> 16)) << 16;
            g.push();
            g.translate(anchorX, anchorY);
            g.rotate(labelDirection(sectors[i].degrees));
            g.textStroke(style.labelBand);
            g.textStrokeWeight(style.labelWeight);
            g.text(
                this.labels[i],
                0,
                textCentreBaseline(style.labelSize),
                style.labelSize,
                this.labels[i].length,
                0,
                style.labelFace,
            );
            g.pop();
        }
        g.textAlign(LEFT);
    }
}

/* The boundary between neighbours is their midpoint in degrees. The forward
 * distance is folded at half a turn, so a wrap (settings -> back) needs no
 * special case. The caller converts the result to the sketch's angle type. */
export function ringMidpoint(from: u16, to: u16): u16 {
    let forward: i32 = <i32>to - <i32>from;
    if (forward < 0) forward += 360;
    return <u16>((<i32>from + forward / 2) % 360);
}
