/* as-import-probe.ts — the option-B spike's GUEST, outside as/entry.ts.
 *
 * The shipped module stays zero-import: this probe is a second, standalone
 * AssemblyScript module whose only host surface is three scalar imports onto
 * the C sketch verbs (tests/leafos-import-spike.test.mjs). emit_imports draws
 * one fixed fill+box frame through those imports; emit_local draws the SAME
 * frame through OpWriter so a host can compare the C segment with the AS wire
 * byte for byte. No pointer, struct or clock crosses the boundary.
 */
import { OpWriter, PEN_FILL, rgb565 } from "../../as/wire";
import { I32 } from "../../as/types";

/* One fixed frame, spelled once for both producers. */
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

/* 2 KB is ample for one five-op frame and the writer's 2-byte length prefix.
 * The frame buffer itself is the byte-exact surface: the C door hands back a
 * wire frame, not a length-prefixed stream. */
const frameBytes = new Uint8Array(2048);
const streamBytes = new Uint8Array(2048);
const writer = new OpWriter(frameBytes, streamBytes);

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

export function emit_local(): i32 {
  /* lk_init opens the first C segment at seq 0 and the first verb reuses that
   * open writer, so the guest's first frame is seq 0 too — not seq 1. */
  writer.outLen = 0;
  writer.segments = 0;
  writer.overflow = false;
  writer.seq = 0;
  writer.begin();
  writer.fill(rgb565(<u8>R, <u8>G, <u8>B));
  writer.penRgb888(PEN_FILL, R, G, B);
  writer.penAlpha(A);
  /* Wire v4: pen_rect retired into fill_rect, which carries its own colour.
   * The probe emits the same word `fill` just set, so the C side still reads
   * one pen-sourced ink at one alpha. */
  writer.fillRect(X, Y, W, H, rgb565(<u8>R, <u8>G, <u8>B));
  writer.flush();
  return writer.overflow ? -1 : writer.len;
}

export function ops_ptr(): I32 { return <i32>frameBytes.dataStart; }
export function ops_len(): I32 { return writer.len; }
export function stream_ptr(): I32 { return <i32>streamBytes.dataStart; }
export function stream_len(): I32 { return writer.outLen; }
