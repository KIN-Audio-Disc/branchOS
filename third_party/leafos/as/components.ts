/* components.ts — the reusable class library for the creative template.
 *
 * Every class owns its props and its own state; nothing reaches back into a
 * capture. The instances are built ONCE at module init and reused by every
 * 30 Hz presentation, so no draw allocates and the host's memory view never
 * detaches. All drawing goes through Graphics, which emits only ops.json ops
 * into the one gyrfalcon rasteriser.
 */
import { Graphics } from "./graphics";
import { rgb565 } from "./wire";
import { World } from "./world";

export class Component {
  visible: bool = true;

  draw(g: Graphics, world: World, tick: i32): void {}
}

/* The frame's chrome: background and panel edge. It reads the token table,
 * not a captured style diff. */
export class Chrome extends Component {
  inset: i32 = 4;
  radius: i32 = 8;

  draw(g: Graphics, world: World, tick: i32): void {
    if (!this.visible) return;
    g.background(g.color(
      world.token(1, 0), world.token(1, 1), world.token(1, 2), world.token(1, 3)));
    g.fill(g.color(
      world.token(0, 0), world.token(0, 1), world.token(0, 2), world.token(0, 3)));
    g.rect(this.inset, this.inset,
           240 - this.inset * 2, 240 - this.inset * 2, this.radius);
  }
}

/* The medallion. Selection is a live navigation fact: one change moves one
 * disc payload byte, which is what the World mutation proof measures. */
export class Medallion extends Component {
  cx: i32 = 120;
  cy: i32 = 120;
  baseDiameter: i32 = 48;

  draw(g: Graphics, world: World, tick: i32): void {
    if (!this.visible || world.layer(0) == 0) return;
    g.fill(g.color(
      world.token(2, 0), world.token(2, 1), world.token(2, 2), world.token(2, 3)));
    const d: i32 = this.baseDiameter + <i32>(world.selection & 7);
    g.circle(this.cx, this.cy, d);
  }
}

/* The kestrel ring reads sectorCount and selection from the World. It never
 * owns a second hit table: leafOS's C kestrel_resolve remains the authority
 * for input, and this class only draws the result. */
export class KestrelRing extends Component {
  cx: i32 = 120;
  cy: i32 = 120;
  diameter: i32 = 200;

  draw(g: Graphics, world: World, tick: i32): void {
    if (!this.visible || world.ringOn == 0 || world.sectorCount == 0) return;
    g.stroke(g.color(
      world.token(0, 0), world.token(0, 1), world.token(0, 2), world.token(0, 3)));
    const step: i32 = 65536 / <i32>world.sectorCount;
    const first: i32 = <i32>world.selection * step;
    g.arc(this.cx, this.cy, this.diameter, this.diameter, first, first + step);
  }
}

/* Coverflow names a resource id the host owns; it never carries pixels. */
export class Coverflow extends Component {
  x: i32 = 20;
  y: i32 = 80;
  w: i32 = 40;
  h: i32 = 40;

  draw(g: Graphics, world: World, tick: i32): void {
    if (!this.visible || world.coverId == 0 || world.layer(1) == 0) return;
    g.image(<i32>world.coverId, this.x, this.y, this.w, this.h, 255);
  }
}

/* A short label from the World block. The bytes are UTF-8 and stay in the
 * host-written arena: textRun takes a from-offset instead of a copy. */
export class TextLabel extends Component {
  x: i32 = 12;
  y: i32 = 220;
  font: i32 = 1;
  size: i32 = 12;

  draw(g: Graphics, world: World, tick: i32): void {
    if (!this.visible || world.labelLen <= 0 || world.layer(2) == 0) return;
    const colour: u16 = rgb565(
      <u8>world.token(2, 0), <u8>world.token(2, 1), <u8>world.token(2, 2));
    g.textRun(this.x, this.y, this.font, this.size, colour,
              world.bytes, world.labelLen, world.labelAt);
  }
}
