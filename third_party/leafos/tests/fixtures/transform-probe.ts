/* transform-probe.ts — a narrow AS guest for the five p5 transform doors.
 *
 * It uses the SAME generated transport façade and Graphics record as the
 * shipped guest, with only its exports narrowed: every door below composes in
 * Graphics' one matrix and crosses the already-published lk_wasm_transform /
 * lk_wasm_transform_reset pair. No new wasm import, no wire change.
 */
import * as sk from "../../src/generated/sketch.generated";
import { Graphics } from "../../src/graphics";

const g = new Graphics();
const out = new Uint8Array(8192);

export function outPtr(): i32 { return <i32>out.dataStart; }
export function outCap(): i32 { return out.length; }
export function begin(): void { sk.begin(); }
export function flush(): void { sk.flush(); }
export function copy(): i32 { return sk.streamCopy(<i32>out.dataStart, out.length); }

export function reset(): i32 { return g.resetMatrix(); }
export function translate(x_q16: i32, y_q16: i32): i32 {
  return g.translate(x_q16, y_q16);
}
export function rotate(angle_bam16: i32): i32 { return g.rotate(angle_bam16); }
export function scale(scale_q8: i32): i32 { return g.scale(scale_q8); }
export function shear(x_q16: i32, y_q16: i32): i32 {
  return g.shear(x_q16, y_q16);
}
export function word(index: i32): i32 { return g.matrixWord(index); }
export function identity(): bool { return g.transformIsIdentity(); }

/* Refusals return the façade's -1 and leave the matrix alone; the caller can
 * read the words before and after to prove no coercion happened. */
export function badTranslate(): i32 { return g.translate((1 << 30) + 1, 0); }
export function badScale(): i32 { return g.scale(0); }
export function badShear(): i32 { return g.shear(0, -(1 << 30) - 1); }

/* Vertex-defined draws: the pin maps these through the canvas matrix; an
 * extent draw would be named-refused under a non-identity map. */
export function draw(): void {
  g.background(g.color(0, 0, 0, 255));
  g.noStroke();
  g.fill(g.color(255, 255, 255, 255));
  g.triangle(20, 20, 90, 20, 55, 90);
  g.line(10, 10, 100, 100);
}
