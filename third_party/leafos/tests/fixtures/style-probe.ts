/* style-probe.ts — a narrow AS guest for the v7 style/text façade gate.
 *
 * It uses the SAME generated door table and Graphics record as the shipped
 * guest; only the exports differ. Every v5 colour-bearing op (blend_mode,
 * pen_alpha, pen_rgb888, stroke_style, text_run) is gone: one `style` door
 * carries all eighteen ink fields, and `text()` crosses the consolidated
 * scalar `textP5` door. Nothing here writes wire bytes: the host replays what
 * the doors recorded. */
import * as sk from "../../src/generated/sketch.generated";
import { Graphics } from "../../src/graphics";

const graphics = new Graphics();
const out = new Uint8Array(8192);
const LABEL = new Uint8Array(3); // "KIN"
LABEL[0] = 0x4b;
LABEL[1] = 0x49;
LABEL[2] = 0x4e;

export function outPtr(): i32 { return <i32>out.dataStart; }
export function outCap(): i32 { return out.length; }
export function begin(): void { sk.begin(); }
export function flush(): void { sk.flush(); }
export function copy(): i32 { return sk.streamCopy(<i32>out.dataStart, out.length); }

export function background(r: i32, g: i32, b: i32): void {
  graphics.background(graphics.color(r, g, b, 255));
}
export function fillRgb(r: i32, g: i32, b: i32): void {
  graphics.fill(graphics.color(r, g, b, 255));
}
export function stroke(r: i32, g: i32, b: i32, weight: i32): void {
  graphics.strokeWeight(weight);
  graphics.stroke(graphics.color(r, g, b, 255));
}
export function strokeRgb(r: i32, g: i32, b: i32): void {
  graphics.penRgb888(1, r, g, b); // PEN_STROKE in the one style record
}
export function penAlpha(alpha: i32): void { graphics.penAlpha(alpha); }
export function blendMode(mode: i32): void { graphics.blendMode(mode); }
export function capJoin(cap: i32, join: i32): void { graphics.capJoin(cap, join); }
export function push(): void { graphics.push(); }
export function pop(): void { graphics.pop(); }
export function ring(cx: i32, cy: i32, r: i32): void { graphics.ring(cx, cy, r); }

/* The same v7 text op carries either angle; a rotated call must reach the
 * wire with its BAM16 angle intact rather than being silently straightened. */
export function text(): void {
  graphics.text(LABEL, 40, 90, 1, LABEL.length, 0,
                 graphics.color(80, 140, 255, 255));
}
export function rotatedText(): void {
  graphics.text(LABEL, 40, 90, 1, LABEL.length, 2184,
                 graphics.color(80, 140, 255, 255));
}

/* A named non-255 face alpha: the colour's alpha must reach style.fill_a,
 * not the band's text_* ink, with the scoped pen multiplier composed once. */
export function textAlpha(): void {
  graphics.text(LABEL, 40, 90, 1, LABEL.length, 0,
                 graphics.color(80, 140, 255, 128));
}
/* A band whose channels cannot be mistaken for the face above. */
export function textStroke(r: i32, g: i32, b: i32, a: i32): void {
  graphics.textStroke(graphics.color(r, g, b, a));
}
