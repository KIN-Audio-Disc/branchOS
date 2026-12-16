/* text-letters-probe.ts — a narrow AS guest for the v8 transform and the
 * decorative textLetters façade. It uses the SAME generated doors and Graphics
 * record as the shipped guest; only the exports differ. The host writes the
 * six-word letter rows into this module's fixed scratch, so no draw allocates.
 */
import * as sk from "../../src/generated/sketch.generated";
import { Graphics, bamSinQ16, bamCosQ16 } from "../../src/graphics";
import { deg } from "../../src/types";

const graphics = new Graphics();
const out = new Uint8Array(8192);
const text = new Uint8Array(3); // "KIN"
text[0] = 0x4b; text[1] = 0x49; text[2] = 0x4e;
/* 3 letters * 6 words, allocated once at module init. */
const styles = new StaticArray<i32>(18);

export function outPtr(): i32 { return <i32>out.dataStart; }
export function outCap(): i32 { return out.length; }
export function textPtr(): i32 { return <i32>text.dataStart; }
export function stylesPtr(): i32 { return <i32>changetype<usize>(styles); }
export function stylesCap(): i32 { return styles.length; }
export function begin(): void { sk.begin(); }
export function flush(): void { sk.flush(); }
export function copy(): i32 { return sk.streamCopy(<i32>out.dataStart, out.length); }

export function letters(): void { graphics.textLetters(text, 20, 30, styles); }
/* A style-only baseline: no text door, so the C face-ink write cannot change
 * the record behind the AS mirror's back. */
export function baselineStyle(): void {
  graphics.fill(graphics.color(255, 255, 255, 255));
}
export function textPlain(): void {
  graphics.text(text, 20, 30, 1, text.length, 0, graphics.color(255, 255, 255, 255));
}
export function resetTransform(): void { graphics.resetTransform(); }
export function translate(x_q16: i32, y_q16: i32): void { graphics.translate(x_q16, y_q16); }
export function rotate(angle: i32): void { graphics.rotate(angle); }
export function scale(q8: i32): void { graphics.scale(q8); }
export function transform(a: i32, b: i32, c: i32, d: i32, e: i32, f: i32): void {
  graphics.transform(a, b, c, d, e, f);
}
/* The scope proof: a matrix set INSIDE push must be gone again after pop,
 * in the AS scratch and in the core, without a second reset op. */
export function scopedTransform(): i32 {
  graphics.push();
  graphics.translate(10 << 16, 20 << 16);
  graphics.rotate(deg(90));
  const inside = graphics.matrixWord(2);
  graphics.pop();
  return inside;
}
export function matrixWord(i: i32): i32 { return graphics.matrixWord(i); }
export function sinQ16(angle: i32): i32 { return bamSinQ16(angle); }
export function cosQ16(angle: i32): i32 { return bamCosQ16(angle); }
export function transformIsIdentity(): i32 { return graphics.transformIsIdentity() ? 1 : 0; }

/* The stub allocator walks a static bump pointer. Two consecutive probes give
 * the one-block stride; a probe after N frames must move by exactly that same
 * stride, or something in the draw path allocated in between. */
export function allocProbe(): i32 {
  const block = new StaticArray<i32>(1);
  return <i32>changetype<usize>(block);
}
