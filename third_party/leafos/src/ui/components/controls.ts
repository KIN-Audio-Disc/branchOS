/* controls.ts — Toggle, Slider and Stepper.
 *
 * Toggle
 *   Owns: one settings row band plus the on/off pip; reads the shell gate
 *   byte the row is bound to (row.p0). Rendered through List's loop in
 *   LIST_MODE_SETTINGS; standalone Toggle uses the same paintRow.
 *   Does not own: the layer gate values (the shell owns layers) or the
 *   registry persistence.
 *   States: none beyond read-back world.layer; Hit region: row band; Layer:
 *   page; Environment keys: accent, bg, fg, radiusCorner.
 *
 * Slider
 *   Owns: a value readout bound to the typed settings registry (mode VALUE)
 *   or the always-on media position/status bar (mode INDICATOR). The
 *   settings ring's crossfade tap pair writes the registry; this component
 *   only reads it.
 *   States: the three-digit scratch buffer (filled per draw, never grows).
 *   Hit region: the laid-out slider rect (nav drives it); Layer: text for the
 *   value readout, indicator for the media bar; Environment keys: fg, accent.
 *   mode 0: node p0 = setting key, p1 = x, p2 = y, p3 = em.
 *   mode 1: node p0 = x, p1 = y, p2 = bar height, p3 = status x,
 *           p4 = status y, p5 = status diameter.
 *
 * Stepper
 *   Owns: a bounded integer value row drawn as a short bar with end marks
 *   (min..max from p1/p2). Not used by a page yet; kept for the component
 *   catalogue and hit/geometry tests.
 */
import { Graphics } from "../../graphics";
import { World } from "../../world";
import { I32, Slot } from "../../types";
import { ViewNode, NodePool, NF_VISIBLE } from "../node";
import { Environment, envR, envG, envB, envA } from "../env";
import { Painter } from "../view";
import * as sk from "../../generated/sketch.generated";
import { TRANSPORT_PLAYING } from "../../sound/transport";

/* Fixed three-digit scratch, filled at paint time; no allocation. */
function writeDecimal(dst: Uint8Array, value: I32): I32 {
  let v: I32 = value < 0 ? 0 : value;
  let at: I32 = dst.length;
  do {
    dst[--at] = <u8>(48 + v % 10);
    v /= 10;
  } while (v > 0 && at > 0);
  return at;
}

export const SLIDER_MODE_VALUE: I32 = 0;
export const SLIDER_MODE_INDICATOR: I32 = 1;

export class SliderPainter implements Painter {
  readonly mode: I32;
  private digits: Uint8Array = new Uint8Array(3);

  constructor(mode: I32) { this.mode = mode; }

  paint(g: Graphics, world: World, tick: I32, pool: NodePool,
        node: ViewNode, env: Environment): void {
    if ((node.flags & NF_VISIBLE) == 0) return;
    if (this.mode == SLIDER_MODE_VALUE) {
      const value = sk.settingGet(node.p0);
      const from = writeDecimal(this.digits, value);
      const ink = env.fg;
      g.text(this.digits, node.p1, node.p2, node.p3 > 0 ? node.p3 : 20,
             this.digits.length - from, 0,
             g.color(envR(ink), envG(ink), envB(ink), envA(ink)), from);
      return;
    }
    /* Media position bar + playing status pip: state_host ids 73 and 70. */
    const ink = env.fg;
    const x: I32 = node.p0;
    const y: I32 = node.p1;
    const barH: I32 = node.p2 > 0 ? node.p2 : 4;
    g.fill(g.color(envR(ink), envG(ink), envB(ink), 255));
    g.rect(x, y, (<i32>world.mediaPosMs & 127) + 1, barH);
    if (world.mediaStatus == TRANSPORT_PLAYING) {
      g.circle(node.p3, node.p4, node.p5 > 0 ? node.p5 : 10);
    }
  }
}

/* Toggle standalone paint: same row shape as the settings list uses. */
export function paintToggle(g: Graphics, world: World, tick: I32,
                            pool: NodePool, node: ViewNode,
                            env: Environment): void {
  if ((node.flags & NF_VISIBLE) == 0) return;
  const gate: Slot = <Slot>node.p0;
  const on: bool = world.layer(gate) != 0;
  const bx = node.bx >> 16, by = node.by >> 16;
  const bw = node.bw >> 16, bh = node.bh >> 16;
  const row = on ? env.accent : env.bg;
  g.fill(g.color(envR(row), envG(row), envB(row), 255));
  g.rect(bx, by, bw, bh, env.radiusCorner == 4 ? 6 : env.radiusCorner);
  if (on) {
    const fg = env.fg;
    g.fill(g.color(envR(fg), envG(fg), envB(fg), 255));
    g.circle(bx + bw - 20, by + (bh >> 1), 14);
  }
}

/* Stepper: bounded integer row (value p0, min p1, max p2). */
export function paintStepper(g: Graphics, world: World, tick: I32,
                             pool: NodePool, node: ViewNode,
                             env: Environment): void {
  if ((node.flags & NF_VISIBLE) == 0) return;
  const bx = node.bx >> 16, by = node.by >> 16;
  const bw = node.bw >> 16, bh = node.bh >> 16;
  let value = node.p0;
  const min = node.p1;
  const max = node.p2;
  if (value < min) value = min;
  if (max > min && value > max) value = max;
  const accent = env.accent;
  g.fill(g.color(envR(accent), envG(accent), envB(accent), 255));
  g.rect(bx, by, bw * value / (max > min ? max : 1), bh, 2);
}
