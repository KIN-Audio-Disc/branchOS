/* as-cover-probe.ts — the witness for ONE question a page cannot answer out
 * loud: what does the record's cover handle parse to?
 *
 * The shipped module exposes its ops, not its World, so a rendered frame can
 * only say THAT a blit happened (the page reaches the C image door) — not
 * which handle it named, because an image verb closes the segment it lands in.
 * This probe is a second, zero-import guest that parses the same bytes through
 * the same src/world.ts and answers `cover()` (tests/leafos-as-world.test.mjs).
 */
import { World } from "../../src/world";
import { I32 } from "../../src/types";

/* The core's own channel capacity (leafos_core.h LK_STATE_ARENA_BYTES), so the
 * host can copy a complete two-lane record here without a bound of its own. */
const CAP: i32 = 384;
const bytes = new Uint8Array(CAP);
const world = new World();

export function buf_ptr(): I32 { return <i32>bytes.dataStart; }
export function buf_cap(): I32 { return CAP; }

/* The handle the shell bound for this tick: 0 when it bound nothing. */
export function cover(len: i32): I32 {
  world.bindCoreHostLanes(bytes, len);
  return world.cover;
}

/* The distinct question "is there a record at all", so a 0 above can be read
 * as "no cover" only when a record was present. */
export function present(len: i32): I32 {
  return world.bindCoreHostLanes(bytes, len) ? 1 : 0;
}
