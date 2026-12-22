/* pages/playing.ts — PLAYING on the framework: Radial + ProgressRing + Text/Cover.
 *
 * The page still reads media time ONLY through the host's Albatross
 * projection, owns the PlayingViewState machine (mode, latch, reset
 * consumption), and emits the same track -> label -> sweep op order. The
 * cover is a Cover component with an env dither override; the ring is the
 * page's Ring component with no arcs (PLAYING owns a track/sweep instead).
 */
import { Graphics } from "../graphics";
import { Albatross } from "../albatross";
import { World, TOKEN_SELECTION, TOKEN_TEXT } from "../world";
import { Colour, motionTo, motionCancel } from "../generated/sketch.generated";
import { Device } from "../device";
import { SketchPage } from "./interface";
import {
    PlayingViewState, FULL_TURN_DEGREES
} from "../sound/playing-view";
import {
    SEEK_STEP, TRANSPORT_PLAYING
} from "../sound/transport";
import {
    LAYERS, LAYER_BACKGROUND, LAYER_PAGE, LAYER_RING, LAYER_TEXT,
    LAYER_INDICATOR, NO_SCOPE
} from "../layers";
import { I32 } from "../types";
import { RingSector, RingActions, RingComponent, RingStyle, PageDecl } from "./ring";
import { ViewSpec, Painter } from "../ui/view";
import {
    ViewNode, NodePool, NODE_CONTAINER, NODE_HIT, NODE_PRIMITIVE,
    TAG_PAGE_WASH, TAG_RING, TAG_RING_SECTOR, TAG_COVER, TAG_LABEL,
    TAG_PROGRESS_RING, NF_NO_PAINT, NF_HIT_ONLY
} from "../ui/node";
import { Environment, packRgba } from "../ui/env";
import {
    LAYOUT_POLAR_RADIAL, LAYOUT_POLAR_RING
} from "../ui/layout";
import { MOD_DITHER } from "../ui/modifiers";
import { renderLayer } from "../ui/render";
import { ProgressRingPainter } from "../ui/components/progress-ring";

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

function labelBytes(id: string): Uint8Array {
    return Uint8Array.wrap(String.UTF8.encode(id));
}

export class PlayingPage implements SketchPage, Painter {
    private actions: PlayingActions = new PlayingActions();
    private ring: RingComponent = new RingComponent(RING, this.actions);
    /* The PLAYING view-mode machine owns the mode, the progress latch and the
     * cursor-reset generation consumption (src/sound/playing-view.ts). */
    private view: PlayingViewState = new PlayingViewState();
    private progress: ProgressRingPainter = new ProgressRingPainter();
    private spec: ViewSpec = new ViewSpec(24);

    constructor() {
        const root = this.spec.root;
        this.spec.node(root).layoutId = LAYOUT_POLAR_RADIAL;
        this.spec.addChild(root, NODE_PRIMITIVE, TAG_PAGE_WASH, LAYER_BACKGROUND);

        const cover = this.spec.addChild(root, NODE_PRIMITIVE, TAG_COVER, LAYER_PAGE);
        const cn = this.spec.node(cover);
        cn.iw = COVER_SIZE << 16;
        cn.ih = COVER_SIZE << 16;
        this.spec.addModifier(cover, MOD_DITHER, COVER_DITHER);

        const ringId = this.spec.addChild(root, NODE_CONTAINER, TAG_RING, LAYER_RING);
        const rn = this.spec.node(ringId);
        rn.layoutId = LAYOUT_POLAR_RING;
        rn.p0 = PLAYING_RING_STYLE.innerRadius;
        rn.p1 = PLAYING_RING_STYLE.outerRadius;
        rn.p2 = PLAYING_RING_STYLE.labelRadius;
        rn.p3 = PLAYING_RING_STYLE.labelSize;
        rn.p4 = PLAYING_RING_STYLE.labelWeight;
        rn.p5 = PLAYING_RING_STYLE.weight;
        rn.p6 = packRgba(PLAYING_BAND.r, PLAYING_BAND.g, PLAYING_BAND.b, PLAYING_BAND.a);
        rn.p7 = packRgba(PLAYING_FACE.r, PLAYING_FACE.g, PLAYING_FACE.b, PLAYING_FACE.a);
        /* paintArcs: false — NF_RING_ARCS stays clear */
        for (let i = 0; i < RING.length; i++) {
            const sid = this.spec.addChild(ringId, NODE_HIT, TAG_RING_SECTOR, LAYER_RING);
            const sn = this.spec.node(sid);
            sn.p0 = <i32>RING[i].degrees;
            sn.text = labelBytes(RING[i].id);
            sn.flags |= NF_NO_PAINT | NF_HIT_ONLY;
        }

        const label = this.spec.addChild(root, NODE_PRIMITIVE, TAG_LABEL, LAYER_TEXT);
        const ln = this.spec.node(label);
        ln.p0 = 12;
        ln.p1 = 12;
        ln.p2 = 220;
        ln.p3 = 2;

        const ind = this.spec.addChild(root, NODE_PRIMITIVE, TAG_PROGRESS_RING, LAYER_INDICATOR);
        this.spec.node(ind).painter = this.spec.addPainter(this);
    }

    /* The neutral 360° track is owned by PLAYING and painted last, so every
     * frame ends with a full white ring before the coloured sweep is added. */
    private drawTrack(g: Graphics): void {
        g.flush();
        g.resetTransform();
        this.progress.ring(g);
        g.flush();
    }

    /* The coloured half of the control ring, painted over the white track.
     * The view machine owns the reset-generation consumption, mode, progress
     * latch and tween decision; the page draws FIRST from the frame's state and
     * only then commands the one tween or cancel the machine asked for. */
    private drawProgress(g: Graphics, world: World): void {
        const dur: I32 = alb.durationSeconds();
        const atSec: I32 = dur > 0 ? alb.positionSeconds() : -1;
        const playing: bool = world.mediaStatus == TRANSPORT_PLAYING;
        const valueQ16: I32 = this.view.frame(
            world.bytes, world.len, world.present,
            atSec, dur, playing, world.mediaStatus);
        /* One turn is 360<<16 Q16 degrees or 65536 wire angle units. */
        const bam: I32 = valueQ16 / FULL_TURN_DEGREES;
        if (bam > 0) {
            g.flush();
            g.resetTransform();
            this.progress.arc(g, bam);
            g.flush();
        }
        this.progress.commands(this.view);
    }

    paint(g: Graphics, world: World, tick: i32, pool: NodePool,
          node: ViewNode, env: Environment): void {
        this.drawTrack(g);
        this.drawProgress(g, world);
    }

    drawLayer(g: Graphics, world: World, tick: i32, layer: i32): void {
        renderLayer(this.spec, g, world, tick, layer);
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
