/* as-import-probe.ts — a standalone guest whose only host surface is three
 * scalar imports onto the C sketch verbs.
 *
 * It exists so the import path can be timed without the shipped module
 * (tools/bench-import-spike.mjs): emit_imports draws one fixed fill+box frame
 * through the doors and nothing here encodes a byte — the guest owns no wire
 * writer. No pointer, struct or clock crosses the boundary.
 */
import { I32 } from "../../src/types";

/* One fixed frame, spelled once. */
const R: i32 = 12;
const G: i32 = 34;
const B: i32 = 56;
const A: i32 = 200;
const X: i32 = 7;
const Y: i32 = 9;
const W: i32 = 11;
const H: i32 = 13;

@external("leafos", "lk_wasm_fill")
declare function lk_wasm_fill(r: i32, g: i32, b: i32, a: i32): i32;

@external("leafos", "lk_wasm_box")
declare function lk_wasm_box(x: i32, y: i32, w: i32, h: i32): i32;

@external("leafos", "lk_wasm_sketch_flush")
declare function lk_wasm_sketch_flush(): i32;

let fill_rc: i32 = -1;
let box_rc: i32 = -1;
let flush_rc: i32 = -1;

export function emit_imports(): i32 {
  fill_rc = lk_wasm_fill(R, G, B, A);
  box_rc = lk_wasm_box(X, Y, W, H);
  flush_rc = lk_wasm_sketch_flush();
  return fill_rc + box_rc + flush_rc;
}

export function fill_rc_get(): I32 { return fill_rc; }
export function box_rc_get(): I32 { return box_rc; }
export function flush_rc_get(): I32 { return flush_rc; }
