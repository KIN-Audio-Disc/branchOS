/* components.ts — the reusable class library for the creative template.
 *
 * Every class owns its props and its own state; nothing reaches back into a
 * capture. The instances are built ONCE at module init and reused by every
 * 30 Hz presentation, so no draw allocates and the host's memory view never
 * detaches. All drawing goes through Graphics, which emits only ops.json ops
 * into the one gyrfalcon rasteriser.
 *
 * WHAT IS NO LONGER HERE, and why: `Chrome` (every page owns `pageWash`) and
 * `KestrelRing` (no page drew it — the per-page RingComponent does) were dead
 * weight. `Coverflow` is back because the pin grew the field it needs: which
 * resource the shell declared is a SHELL fact, and state_host.cover (id 69)
 * is where the shell states it, so a sketch names the handle rather than
 * inventing one. `Medallion` draws the centre from the record's own facts.
 */
import { Graphics } from "./graphics";
import { World, LAYER_GFX, LAYER_TEXT, LAYER_MENU, TOKEN_SELECTION } from "./world";
import { I32, EmPx, FontId } from "./types";

export class Component {
  visible: bool = true;

  draw(g: Graphics, world: World, tick: i32): void {}
}

/* The medallion. Selection is a record fact: one change moves one disc
 * payload byte, which is what the state mutation proof measures. */
export class Medallion extends Component {
  cx: i32 = 120;
  cy: i32 = 120;
  baseDiameter: i32 = 48;

  draw(g: Graphics, world: World, tick: i32): void {
    if (!this.visible || world.layer(LAYER_GFX) == 0) return;
    const accent = world.accent;
    g.fill(g.color(accent.r, accent.g, accent.b, accent.a));
    const d: I32 = this.baseDiameter + (<i32>world.selection & 7);
    g.circle(this.cx, this.cy, d);
  }
}

/* Coverflow names the resource the SHELL bound this tick; it never carries
 * pixels. `world.cover` is state_host's own handle (0 = nothing bound), so the
 * class chooses a BOX and the shell's binding chooses the image. */
export class Coverflow extends Component {
  x: i32 = 20;
  y: i32 = 80;
  w: i32 = 40;
  h: i32 = 40;
  /* KDP's dither domain: 0 exact RGB222 levels, 1 ordered Bayer. A page opts
   * in; this component never invents a quantiser of its own. */
  dither: i32 = 0;

  draw(g: Graphics, world: World, tick: i32): void {
    if (!this.visible || world.cover == 0 || world.layer(LAYER_TEXT) == 0) return;
    g.imageScaled(world.cover, this.x, this.y, this.w, this.h, 0, this.dither, 255);
  }
}

/* A short label from the SHELL's record. The bytes are UTF-8 and stay in the
 * buffer the host wrote: text() takes a from-offset instead of a copy, and
 * labelAt is -1 when the shell sent no label this tick. */
export class TextLabel extends Component {
  x: i32 = 12;
  y: i32 = 220;
  font: FontId = 1;
  size: EmPx = 12;

  draw(g: Graphics, world: World, tick: i32): void {
    if (!this.visible || world.labelLen <= 0 || world.layer(LAYER_MENU) == 0) return;
    g.text(world.bytes, this.x, this.y, this.size, world.labelLen,
           0, world.ink(TOKEN_SELECTION), world.labelAt);
  }
}
