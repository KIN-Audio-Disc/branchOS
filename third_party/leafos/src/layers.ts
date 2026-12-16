/* layers.ts — the AS layer façade: five named layers, one presentation walk.
 *
 * This is the frame-order authority for the shipped sketches. The records are
 * fixed at module init, ordered by z, and carry no sort key, cache, timer or
 * allocation per draw. A page supplies its drawing through ONE callback,
 * drawLayer(g, world, tick, z); a hidden layer never calls it, so it emits no
 * provider ops. The core state and the transition scope are outside that
 * gate: hiding a layer cannot suppress the core record or the wrapper's
 * push/penAlpha/pop bookkeeping.
 */
import { Graphics } from "./graphics";
import { SketchPage } from "./pages/interface";
import {
  World,
  LAYER_GFX as WORLD_GFX,
  LAYER_TEXT as WORLD_TEXT,
  LAYER_MENU as WORLD_MENU,
  LAYER_IND as WORLD_IND
} from "./world";
import { Q16_ONE, bamCosQ16 } from "./generated/pins.generated";
import * as st from "./generated/state.generated";
import { BAM16, I32, Slot } from "./types";

/** The five fixed z positions. A page's drawLayer receives one of these. */
export const LAYER_BACKGROUND: I32 = 0;
export const LAYER_PAGE: I32 = 1;
export const LAYER_RING: I32 = 2;
export const LAYER_TEXT: I32 = 3;
export const LAYER_INDICATOR: I32 = 4;
export const LAYER_COUNT: I32 = 5;

/* -1 is the named "no crossfade scope" alpha; 0..255 is the wrapper's pen. */
export const NO_SCOPE: I32 = -1;
const NO_GATE: Slot = <Slot>255;

/* The CORE owns the transition sweep. These are the same generated readers
 * and the pin's ONE BAM table the router used before the layer façade; only
 * the place that opens the scope moved. */
const TR_VISIBLE: I32 = 0;
const SWEEP_HALF: I32 = Q16_ONE >> 1;
const PEN_ALPHA_MAX: I32 = 255;

/* The provider is SketchPage.drawLayer: one callback per page, called at most
 * once per layer per presented frame. */
export class Layer {
  readonly name: string;
  readonly z: I32;
  /* A shell gate byte, or NO_GATE when the layer has no visibility switch.
   * The gate is read on every presentation, never cached. */
  readonly gate: Slot;

  constructor(name: string, z: I32, gate: Slot) {
    this.name = name;
    this.z = z;
    this.gate = gate;
  }

  visible(world: World): bool {
    return this.gate == NO_GATE || world.layer(this.gate) != 0;
  }
}

export class LayerStack {
  readonly layers: StaticArray<Layer>;

  constructor() {
    /* z order is the frame order. The gates are the SHELL's existing
     * state_host bytes: background uses GFX, page uses the cover's TEXT gate,
     * ring and text are the MENU pass, indicator is IND. */
    this.layers = new StaticArray<Layer>(LAYER_COUNT);
    this.layers[LAYER_BACKGROUND] = new Layer("background", LAYER_BACKGROUND, WORLD_GFX);
    this.layers[LAYER_PAGE] = new Layer("page", LAYER_PAGE, WORLD_TEXT);
    this.layers[LAYER_RING] = new Layer("ring", LAYER_RING, WORLD_MENU);
    this.layers[LAYER_TEXT] = new Layer("text", LAYER_TEXT, WORLD_MENU);
    this.layers[LAYER_INDICATOR] = new Layer("indicator", LAYER_INDICATOR, WORLD_IND);
  }

  visible(layer: I32, world: World): bool {
    if (layer < 0 || layer >= LAYER_COUNT) return false;
    return this.layers[layer].visible(world);
  }

  /** The one presentation walk. The outer scope is opened ONLY for a live
   * crossfade; it never transforms the canvas and outlives hidden layers. */
  present(g: Graphics, world: World, tick: I32, page: SketchPage, alpha: I32): void {
    const scoped: bool = alpha >= 0;
    if (scoped) {
      g.push();
      g.penAlpha(alpha);
    }
    for (let z: I32 = 0; z < LAYER_COUNT; z++) {
      if (this.layers[z].visible(world)) page.drawLayer(g, world, tick, z);
    }
    if (scoped) g.pop();
  }
}

/* One stack for the pages' compatibility draw() and one for the presentation
 * path; both are built at module init and hold only the fixed records. */
export const LAYERS: LayerStack = new LayerStack();

/* The crossfade is computed from the core's own readback, exactly once per
 * presentation, before the single layer walk. */
export class LayerPresentation {
  readonly stack: LayerStack;

  constructor(stack: LayerStack) { this.stack = stack; }

  private sweepAlpha(world: World, count: I32): I32 {
    const active: I32 = st.motionStateTransitionActive(world.bytes, world.len);
    if (active != 1) return NO_SCOPE;
    if (st.motionStateTransitionKind(world.bytes, world.len) == TR_VISIBLE) return NO_SCOPE;
    const from: I32 = st.motionStateTransitionFrom(world.bytes, world.len);
    const to: I32 = st.motionStateTransitionTo(world.bytes, world.len);
    if (from < 0 || from >= count || to < 0 || to >= count || from == to) return NO_SCOPE;
    const prog: I32 = st.motionStateTransitionProgQ16(world.bytes, world.len);
    if (prog < 0 || prog > Q16_ONE) return NO_SCOPE;
    /* Each half spans a full 0..Q16_ONE ease, so both halves have zero slope
     * at their endpoints: the midpoint settles, then the new page rises. */
    const fadingOut: bool = prog < SWEEP_HALF;
    const tQ16: I32 = fadingOut ? prog << 1 : (prog - SWEEP_HALF) << 1;
    /* BAM16's turn is Q16_ONE, so (tQ16 * 32768) >> 16 is tQ16 >> 1; the
     * shift form avoids the i32 overflow at the full-turn endpoint. */
    const angle: BAM16 = tQ16 >> 1;
    const eased: I32 = (Q16_ONE - bamCosQ16(angle)) >> 1;
    const alphaQ16: I32 = fadingOut ? Q16_ONE - eased : eased;
    let alpha: I32 = (alphaQ16 * PEN_ALPHA_MAX) >> 16;
    if (alpha < 0) alpha = 0;
    else if (alpha > PEN_ALPHA_MAX) alpha = PEN_ALPHA_MAX;
    return alpha;
  }

  draw(g: Graphics, world: World, tick: I32, pages: SketchPage[], route: I32): void {
    let page: SketchPage = pages[route];
    let alpha: I32 = NO_SCOPE;
    const active: I32 = st.motionStateTransitionActive(world.bytes, world.len);
    if (active == 1 && st.motionStateTransitionKind(world.bytes, world.len) != TR_VISIBLE) {
      const from: I32 = st.motionStateTransitionFrom(world.bytes, world.len);
      const to: I32 = st.motionStateTransitionTo(world.bytes, world.len);
      alpha = this.sweepAlpha(world, pages.length);
      if (alpha >= 0) {
        const fadingOut: bool = st.motionStateTransitionProgQ16(world.bytes, world.len) < SWEEP_HALF;
        page = fadingOut ? pages[from] : pages[to];
      }
    }
    this.stack.present(g, world, tick, page, alpha);
  }
}

export const PRESENTATION: LayerPresentation = new LayerPresentation(LAYERS);
