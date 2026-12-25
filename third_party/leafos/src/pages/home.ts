/* pages/home.ts — HOME on the framework: Radial + Ring + hub label + Avatar.
 *
 * The page declares RING (the nav/ring single source) and PAGE; its view is a
 * static Radial tree built once at init. The ring component paints the six
 * declared sectors plus the page-owned @gift sector, the hub label carries the
 * KIN run in the text layer, and the motion rect stays a page-owned Painter
 * in the indicator layer (the SMOOTH tween keeps its shipped retarget).
 *
 * Phase 1 Avatar readout: a registered PolarGrid paints five consent cells
 * (username / nowPlaying / genres / birthday / region) and a text-layer
 * Painter draws the zero-copy state_host label bytes plus a consent-gated
 * now-playing / genre / region / birthday line or the named NO_AUTHORITY /
 * PARTIAL_PROFILE refusal. The @gift tap records an encounter INTENT only:
 * no PaWr RF claim, no encounter reception (PAWR_TRANSPORT_UNSUPPORTED).
 */
import { Graphics, CENTRE, LEFT, textCentreBaseline } from "../graphics";
import { World, TOKEN_TEXT } from "../world";
import { authoredWorld } from "../world_author";
import { Colour } from "../generated/sketch.generated";
import { SketchPage } from "./interface";
import { LAYERS, LAYER_BACKGROUND, LAYER_PAGE, LAYER_RING, LAYER_TEXT, LAYER_INDICATOR, NO_SCOPE } from "../layers";
import { RingSector, RingActions, RingComponent, RingStyle, PageDecl } from "./ring";
import { Motion, MOTION_SMOOTH } from "../motion";
import { I32 } from "../types";
import { ViewSpec, Painter } from "../ui/view";
import {
  ViewNode, NodePool, NODE_CONTAINER, NODE_HIT, NODE_PRIMITIVE,
  TAG_PAGE_CLEAR, TAG_RING, TAG_RING_SECTOR, TAG_HUB_LABEL, TAG_CUSTOM,
  TAG_POLAR_GRID, TAG_TILE, NO_NODE,
  NF_NO_PAINT, NF_HIT_ONLY, NF_RING_ARCS
} from "../ui/node";
import {
  Environment, packRgba, ENV
} from "../ui/env";
import {
  LAYOUT_POLAR_RADIAL, LAYOUT_POLAR_RING, LAYOUT_POLARGRID
} from "../ui/layout";
import { MOD_FILL } from "../ui/modifiers";
import { PolarGridSpec, registerPolarGrid } from "../ui/polar";
import { paintPolarGrid } from "../ui/components/polar";
import { renderLayer } from "../ui/render";
import { streetpassStore, SP_PARTIAL_PROFILE } from "../streetpass/store";
import { AvatarReadout, AsciiRun, refusalText } from "../streetpass/avatar";

const LABEL = new Uint8Array(3); // "KIN", UTF-8; allocated once at module init
LABEL[0] = 0x4b;
LABEL[1] = 0x49;
LABEL[2] = 0x4e;
const LABEL_EM: i32 = 48;
const HOME_STROKE_WEIGHT: i32 = 8;
const HOME_BAND: Colour = { r: 0, g: 0, b: 255, a: 255 };
const HOME_FACE: Colour = { r: 255, g: 255, b: 255, a: 255 };

const AVATAR_CELLS: i32 = 5;
const AVATAR_R_IN: i32 = 64;
const AVATAR_R_OUT: i32 = 82;

function avatarGridId(): i32 {
  const spec = new PolarGridSpec();
  spec.addRing(AVATAR_R_IN << 16, AVATAR_R_OUT << 16, AVATAR_CELLS, 0);
  return registerPolarGrid(spec);
}
const HOME_AVATAR_GRID_ID: i32 = avatarGridId();

function colourWord(c: Colour): i32 {
  return packRgba(c.r, c.g, c.b, c.a);
}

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
     * producer, no new ABI door, no wire id, no second mirror. It also emits
     * the encounter INTENT refusal: the installed controller has no PaWr. */
    run(name: string, id: string, index: i32): void {
        if (name == "bump") this.taps += 7;
        if (name == "gift") {
            authoredWorld().recordGift(this.action, <u8>index);
            streetpassStore().encounterIntent();
        }
    }
}

class AvatarGridPainter implements Painter {
    private avatar: AvatarReadout = new AvatarReadout();

    paint(g: Graphics, world: World, tick: I32, pool: NodePool,
          node: ViewNode, env: Environment): void {
        this.avatar.read(world, streetpassStore());
        const accent: i32 = colourWord(world.accent);
        const fg: i32 = colourWord(world.fg);
        const bg: i32 = colourWord(world.bg);
        let id: i16 = node.firstChild;
        let i: I32 = 0;
        while (id != NO_NODE) {
            const child = pool.nodeAt(id);
            child.mods[0].a = this.avatar.cellOn(i) ? accent
              : (this.avatar.authority == SP_PARTIAL_PROFILE ? fg : bg);
            id = child.nextSibling;
            i += 1;
        }
        paintPolarGrid(g, world, tick, pool, node, env);
    }
}

class AvatarTextPainter implements Painter {
    private avatar: AvatarReadout = new AvatarReadout();
    private run: AsciiRun = new AsciiRun(32);

    paint(g: Graphics, world: World, tick: I32, pool: NodePool,
          node: ViewNode, env: Environment): void {
        this.avatar.read(world, streetpassStore());
        const ink = g.color(world.fg.r, world.fg.g, world.fg.b, world.fg.a);
        /* Username bytes stay host-owned: zero copy from the state_host lane,
         * gated by CONSENT_USERNAME. Without one, draw the named refusal. */
        if (this.avatar.usernameLen > 0) {
            g.text(world.bytes, 48, 48, 8, this.avatar.usernameLen, 0,
                   ink, this.avatar.usernameAt);
        } else {
            const refusal = refusalText(this.avatar.authority);
            g.text(refusal, 48, 48, 8, refusal.length, 0, ink);
        }
        /* Consent-gated now-playing + genre / region / birthday indicator. */
        this.run.clear();
        if (this.avatar.nowPlaying) {
            this.run.putChar(78); this.run.putChar(80); this.run.putChar(32);
            this.run.putUint(this.avatar.releaseId);
            this.run.putChar(58);
            this.run.putUint(this.avatar.trackNo);
        }
        for (let i = 0; i < 3; i++) {
            const genre = this.avatar.genreAt(i);
            if (genre != 0) {
                this.run.putChar(32); this.run.putChar(71);
                this.run.putUint(genre);
            }
        }
        if (this.avatar.region != 0) {
            this.run.putChar(32); this.run.putChar(82);
            this.run.putUint(this.avatar.region);
        }
        if (this.avatar.birthdayMm != 0 && this.avatar.birthdayDd != 0) {
            this.run.putChar(32); this.run.putChar(66);
            this.run.putUint(this.avatar.birthdayMm);
            this.run.putChar(47);
            this.run.putUint(this.avatar.birthdayDd);
        }
        if (this.run.len > 0) {
            g.text(this.run.bytes, 48, 62, 8, this.run.len, 0, ink);
        }
    }
}

export class HomePage implements SketchPage, Painter {
    private actions: HomeActions = new HomeActions();
    private ring: RingComponent = new RingComponent(RING, this.actions);
    private motion: Motion = new Motion(1);
    private view: ViewSpec = new ViewSpec(24);
    private indicatorId: i16 = -1;

    constructor() {
        const root = this.view.root;
        const rn = this.view.node(root);
        rn.layoutId = LAYOUT_POLAR_RADIAL;
        rn.kind = NODE_CONTAINER;

        this.view.addChild(root, NODE_PRIMITIVE, TAG_PAGE_CLEAR, LAYER_BACKGROUND);

        /* Ring: the declared rows are the only angles; sector children are the
         * hit records RingLayout writes from the same band the painter uses. */
        const ringId = this.view.addChild(root, NODE_CONTAINER, TAG_RING, LAYER_RING);
        const ringNode = this.view.node(ringId);
        ringNode.layoutId = LAYOUT_POLAR_RING;
        ringNode.flags |= NF_RING_ARCS;
        ringNode.p0 = HOME_RING_STYLE.innerRadius;
        ringNode.p1 = HOME_RING_STYLE.outerRadius;
        ringNode.p2 = HOME_RING_STYLE.labelRadius;
        ringNode.p3 = HOME_RING_STYLE.labelSize;
        ringNode.p4 = HOME_RING_STYLE.labelWeight;
        ringNode.p5 = HOME_RING_STYLE.weight;
        ringNode.p6 = packRgba(HOME_BAND.r, HOME_BAND.g, HOME_BAND.b, HOME_BAND.a);
        ringNode.p7 = packRgba(HOME_FACE.r, HOME_FACE.g, HOME_FACE.b, HOME_FACE.a);
        for (let i = 0; i < RING.length; i++) {
            const sid = this.view.addChild(ringId, NODE_HIT, TAG_RING_SECTOR, LAYER_RING);
            const sn = this.view.node(sid);
            sn.p0 = <i32>RING[i].degrees;
            sn.text = labelBytes(RING[i].id);
            sn.flags |= NF_NO_PAINT | NF_HIT_ONLY;
        }

        /* Avatar consent cells: one PolarGridSpec ring, five MOD_FILL cells
         * updated by AvatarGridPainter before the frozen arc projection. */
        const gridId = this.view.addChild(root, NODE_CONTAINER, TAG_POLAR_GRID, LAYER_PAGE);
        const gn = this.view.node(gridId);
        gn.layoutId = LAYOUT_POLARGRID;
        gn.aux = HOME_AVATAR_GRID_ID;
        gn.painter = this.view.addPainter(new AvatarGridPainter());
        for (let i = 0; i < AVATAR_CELLS; i++) {
            const cid = this.view.addChild(gridId, NODE_HIT, TAG_TILE, LAYER_PAGE);
            const cn = this.view.node(cid);
            cn.p0 = i;
            cn.flags |= NF_NO_PAINT | NF_HIT_ONLY;
            this.view.addModifier(cid, MOD_FILL, packRgba(0, 0, 0, 255));
        }

        const hubLabel = this.view.addChild(root, NODE_PRIMITIVE, TAG_HUB_LABEL, LAYER_TEXT);
        const hn = this.view.node(hubLabel);
        hn.p0 = packRgba(HOME_BAND.r, HOME_BAND.g, HOME_BAND.b, HOME_BAND.a);
        hn.p1 = HOME_STROKE_WEIGHT;
        hn.p2 = LABEL_EM;
        hn.text = LABEL;

        const readout = this.view.addChild(root, NODE_PRIMITIVE, TAG_CUSTOM, LAYER_TEXT);
        this.view.node(readout).painter = this.view.addPainter(new AvatarTextPainter());

        this.indicatorId = this.view.addChild(root, NODE_PRIMITIVE, TAG_CUSTOM, LAYER_INDICATOR);
        this.view.node(this.indicatorId).painter = this.view.addPainter(this);
    }

    /* The indicator layer's motion rect. It stays page state: the bound
     * action retargets a Q16 tween sampled through the nautilus shim. */
    paint(g: Graphics, world: World, tick: i32, pool: NodePool,
          node: ViewNode, env: Environment): void {
        this.motion.tick();
        g.fill(world.fg);
        g.rect(8, 8, ((this.motion.sample(0) >> 16) & 127) + 1, 4);
    }

    drawLayer(g: Graphics, world: World, tick: i32, layer: i32): void {
        renderLayer(this.view, g, world, tick, layer);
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

function labelBytes(id: string): Uint8Array {
    return Uint8Array.wrap(String.UTF8.encode(id));
}
