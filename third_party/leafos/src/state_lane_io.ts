/* state_lane_io.ts — the guest's ONLY state-lane capacity and copy-in door.
 *
 * The generated import is historically named `stateReadLane`, but it COPIES
 * the host's lane bytes into this module's linear memory; this wrapper names
 * what it actually does without changing the ABI. world.ts (buffer size),
 * entry.ts (core|host copy) and runtime.ts (motion-only copy) all come through
 * here, so neither the capacity nor the copy can drift into a second home.
 */
import * as sk from "./generated/sketch.generated";
import { I32 } from "./types";

/* The pin's LK_STATE_ARENA_BYTES as a BYTE COUNT, not a field width, opcode
 * or wire limit. */
export const STATE_LANE_BYTES: i32 = 384;

/* The page-drawable extent of a str8 label, not a wire limit: a page reads
 * at most this many bytes from the lane offset the generated walk found. */
export const LABEL_BYTE_CAP: i32 = 8;

export function copyStateLanes(dst: i32, cap: i32, mask: i32): I32 {
  return sk.stateReadLane(dst, cap, mask);
}
