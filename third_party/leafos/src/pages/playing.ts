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
import { World, TOKEN_SELECTION, TOKEN_TEXT } from "../world";
import { Coverflow, TextLabel } from "../components";
import { Colour, motionTo, motionCancel } from "../generated/sketch.generated";
import {
    STATE_ABSENT, motionStateMotionSlot, motionStateMotionValueQ16,
    motionStateMotionCursorResetTargetQ16
} from "../generated/state.generated";
import { Device } from "../device";
import { SketchPage, pageWash } from "./interface";
import { CURSOR_PRESENTATION } from "../runtime";
import {
    LAYERS, LAYER_BACKGROUND, LAYER_PAGE, LAYER_RING, LAYER_TEXT,
    LAYER_INDICATOR, NO_SCOPE
} from "../layers";
import { I32 } from "../types";
import { RingSector, RingActions, RingComponent, RingStyle, PageDecl } from "./ring";

/* Page-owned ring: angles in degrees (0 at 12 o'clock, clockwise) and links.
 * `id` names the hit sector; `target` is where a tap leads (empty = stay);
 * `gestures` names the behaviours this sector can bind. Change here, then run
 * node tools/sync-page-rings.mjs and regenerate Kestrel. */
export const RING: RingSector[] = [
    { id: "back", degrees: 0, target: "pop", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
    { id: "next", degrees: 60, target: "@next", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
    { id: "ff", degrees: 120, target: "@ff", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
    { id: "select", degrees: 180, target: "@select", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
    { id: "rewind", degrees: 240, target: "@rewind", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
    { id: "prev", degrees: 300, target: "@prev", gestures: ["tap"], on: { tap: "", hold: "", motion: "" } },
];

/* Page identity, read by the registry generator. */
export const PAGE: PageDecl = { id: 2, screen: "play", module: "play", medallion: true };

/* The control ring uses the same ring authority as HOME; only the labels and
 * actions are this page's. The cover owns the hub, so no second medallion is
 * painted under it. */
const PLAYING_BAND: Colour = { r: 0, g: 0, b: 255, a: 255 };
const PLAYING_FACE: Colour = { r: 255, g: 255, b: 255, a: 255 };
/* The unplayed track is page-owned, fixed white, and drawn LAST. It is not a
 * world token and not a RingComponent decoration, so neither a colour edit nor
 * a presentation pass can drop it. */
const PLAYING_TRACK: Colour = { r: 255, g: 255, b: 255, a: 255 };
const PLAYING_RING_STYLE: RingStyle = {
    centerX: 120,
    centerY: 120,
    innerRadius: 104,
    outerRadius: 116,
    labelRadius: 90,
    labelSize: 24,
    labelWeight: 8,
    labelBand: PLAYING_BAND,
    labelFace: PLAYING_FACE,
    weight: 8,
    inkSlot: TOKEN_TEXT,
    paintArcs: false,
};

/* The seek step is the core's LK_PLAYING_FF_STEP / LK_PLAYING_RW_STEP. It is
 * named here because no generated AS view carries that playback constant yet;
 * ff and rewind call the one Device.seek axis with its sign. */
const SEEK_STEP: I32 = 32;

/* PLAYING owns registry slot 0; slot 1 and the transition pseudo-slot belong
 * to the core. The sampled position is an authority EDGE, so a 60 Hz LINEAR
 * tween presents the 60 ticks between two 30 Hz frames. */
const PROGRESS_SLOT: I32 = 0;
const TWEEN_TICKS: I32 = 60;
const LINEAR: I32 = 0;
const FULL_TURN_DEGREES: I32 = 360;
const MAX_DEGREES: I32 = 359;

/* PLAYING's cover size is a page choice, not a component default. 96 px keeps
 * the square inside the 88 px hub aperture while showing the authored art at
 * a usable size. Change HERE to resize; the anchor follows the centre. */
const COVER_SIZE: I32 = 240;
/* KDP image dither: 0 exact RGB222 levels, 1 ordered Bayer. */
const COVER_DITHER: I32 = 1;

/* One caller over the host's projection. A page never installs a key or
 * mounts a pack: the host owns both, and this object holds no transport state. */
const alb = new Albatross();

/* The page names the action; the host owns the transport. No local playing
 * bit is kept: NO_AUTHORITY (-1) is the door's refusal and this page flips no
 * core bit of its own when the authority cannot answer. */
class PlayingActions extends RingActions {
    private device: Device = new Device();

    run(name: string, id: string, index: i32): void {
        if (name == "next") alb.next();
        else if (name == "prev") alb.prev();
        else if (name == "ff") this.device.seek(SEEK_STEP);
        else if (name == "rewind") this.device.seek(-SEEK_STEP);
        else if (name == "select") alb.toggle();
    }
}

export class PlayingPage implements SketchPage {
    private cover: Coverflow = new Coverflow();
    private label: TextLabel = new TextLabel();
    private actions: PlayingActions = new PlayingActions();
    private ring: RingComponent = new RingComponent(RING, this.actions);
    /* Edge latches, never the animated value: the core owns the tween. A
     * settled or cancelled slot has no value for the page to draw, so the
     * last accepted target keeps the final frame on screen. */
    private lastSample: I32 = -1;
    private lastTargetQ16: I32 = 0;

    constructor() {
        /* Cover art is the hub. A separate blue medallion disc used to sit at the
         * same centre and clip the square; PLAYING now owns one centre object. */
        this.cover.x = 120 - COVER_SIZE / 2;
        this.cover.y = 120 - COVER_SIZE / 2;
        this.cover.w = COVER_SIZE;
        this.cover.h = COVER_SIZE;
        this.cover.dither = COVER_DITHER;
    }

    /* The neutral 360° track is owned by PLAYING and painted last, so every
     * frame ends with a full white ring before the coloured sweep is added. */
    private drawTrack(g: Graphics): void {
        g.flush();
        g.resetTransform();
        g.noFill();
        g.strokeWeight(PLAYING_RING_STYLE.weight);
        g.stroke(PLAYING_TRACK);
        g.ring(
            PLAYING_RING_STYLE.centerX,
            PLAYING_RING_STYLE.centerY,
            PLAYING_RING_STYLE.outerRadius * 2
        );
        g.flush();
    }

    /* Stop the page's own tween once, when its authority goes away. The
     * sample latch is also the 'a tween was commissioned' bit: before the
     * first accepted sample there is nothing of ours to cancel. */
    private stopProgress(): void {
        if (this.lastSample < 0) return;
        if (motionCancel(PROGRESS_SLOT) == 0) {
            this.lastSample = -1;
            this.lastTargetQ16 = 0;
        }
    }

    /* The coloured half of the control ring, painted over the white track.
     * Draw FIRST from this frame's state; only then command the next tween,
     * so a new sample cannot jump the frame the panel is presenting. */
    private drawProgress(g: Graphics, world: World): void {
        /* The core issued the jump when the command was dispatched. Its
         * generation is the ONLY reset fact here: consume it before the stale
         * slot, the pause gate or an UNKNOWN authority can decide the frame.
         * The target is the generation-scoped field, not the first generic
         * motion value in the lane; the page never commands a tween. */
        const resetFrame: bool = CURSOR_PRESENTATION.consume();
        const slot: I32 = motionStateMotionSlot(world.bytes, world.len);
        const resetTargetQ16: I32 =
            motionStateMotionCursorResetTargetQ16(world.bytes, world.len);
        const liveQ16: I32 = motionStateMotionValueQ16(world.bytes, world.len);
        /* ONE projection per presentation. On a reset frame the current
         * position latches WITH the target, so an unchanged sample cannot
         * commission a stale ramp on the next frame. -1 is the sentinel. */
        const dur: I32 = alb.durationSeconds();
        const atSec: I32 = dur > 0 ? alb.positionSeconds() : -1;
        if (resetFrame) {
            this.lastTargetQ16 =
                resetTargetQ16 == STATE_ABSENT ? 0 : resetTargetQ16;
            this.lastSample = atSec < 0 ? -1 : atSec;
        }
        let valueQ16: I32 = this.lastTargetQ16;
        if (!resetFrame && world.present && slot == PROGRESS_SLOT && liveQ16 != STATE_ABSENT)
            valueQ16 = liveQ16;
        /* One turn is 360<<16 Q16 degrees or 65536 wire angle units. */
        const bam: I32 = valueQ16 / FULL_TURN_DEGREES;
        if (bam > 0) {
            g.flush();
            g.resetTransform();
            g.noFill();
            g.strokeWeight(PLAYING_RING_STYLE.weight);
            const ac = world.ink(TOKEN_SELECTION);
            g.stroke(g.color(ac.r, ac.g, ac.b, 255));
            const diameter: I32 = PLAYING_RING_STYLE.outerRadius * 2;
            g.arc(
                PLAYING_RING_STYLE.centerX,
                PLAYING_RING_STYLE.centerY,
                diameter,
                diameter,
                0,
                bam
            );
            g.flush();
        }

        if (resetFrame) return;
        if (world.playing == 0) { this.stopProgress(); return; }
        /* ONE projection: an unmeasured duration or position is a refusal, so
         * no core-record fallback supplies a second clock. */
        if (dur <= 0 || atSec < 0) { this.stopProgress(); return; }
        if (atSec != this.lastSample) {
            let degrees: I32 = (FULL_TURN_DEGREES * atSec) / dur;
            if (degrees < 0) degrees = 0;
            else if (degrees > MAX_DEGREES) degrees = MAX_DEGREES;
            const targetQ16: I32 = degrees << 16;
            if (motionTo(PROGRESS_SLOT, targetQ16, TWEEN_TICKS, LINEAR) == 0) {
                this.lastSample = atSec;
                this.lastTargetQ16 = targetQ16;
            }
        }
    }

    drawLayer(g: Graphics, world: World, tick: i32, layer: i32): void {
        if (layer == LAYER_BACKGROUND) {
            pageWash(g, world);
            return;
        }
        if (layer == LAYER_PAGE) {
            this.cover.draw(g, world, tick);
            return;
        }
        if (layer == LAYER_RING) {
            this.ring.draw(g, world, RING, PLAYING_RING_STYLE);
            return;
        }
        if (layer == LAYER_TEXT) {
            this.label.draw(g, world, tick);
            return;
        }
        if (layer == LAYER_INDICATOR) {
            /* Track and progress stay AFTER the shell label, exactly where
             * the frame has always drawn them: the indicator pass owns the
             * always-on sweep, not a second ring pass. */
            this.drawTrack(g);
            this.drawProgress(g, world);
        }
    }

    /* Compatibility surface: the same fixed z walk the presentation uses. */
    draw(g: Graphics, world: World, tick: i32): void {
        LAYERS.present(g, world, tick, this, NO_SCOPE);
    }

    /* The ring owns tap dispatch; time comes only from the host projection. */
    onHit(kind: i32, sector: i32, action: i32, target: i32): void {
        this.ring.hit(kind, sector);
    }
    onHold(sector: i32): void {}
    onScroll(steps: i32): void {}
}
