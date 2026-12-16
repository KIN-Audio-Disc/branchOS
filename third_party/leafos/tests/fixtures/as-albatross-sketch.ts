/* as-albatross-sketch.ts — a host-runnable AS caller for the Albatross doors.
 *
 * This is a real asc-compiled guest, but not the shipped entry module: its
 * six imports are the new `albatross` doors and it draws no pixels. `present()`
 * is the smallest player VIEW that consumes the projection — it installs a
 * loaded key with an UNKNOWN duration, reads the media and current-record
 * doors, saves the user resume, then offers an UNKNOWN position and expects
 * that door to refuse. Every fact it tests comes back through the host; the
 * guest holds no transport state and no key map of its own beyond the fixture
 * constants the test also asserts.
 */
import { Albatross, UNKNOWN_MS } from "../../src/albatross";

const alb = new Albatross();

export const KEY_RELEASE: i32 = 0x4b494e55;
export const KEY_TRACK: i32 = 7;
export const KNOWN_DURATION_MS: i32 = 65000;

/* One bit per named result. A wrong key, a coerced -1, a manufactured
 * descriptor or a guessed ordinal clears a bit, so the test sees WHICH door
 * lied rather than only a zero return. */
export function present(): i32 {
  let bits: i32 = 0;
  if (alb.load(KEY_RELEASE, KEY_TRACK, UNKNOWN_MS, 0) == 1) bits |= 1;
  if (alb.durationSeconds() == -1) bits |= 2;
  if (alb.positionSeconds() == 0) bits |= 4;
  if (alb.currentAudio() == 0) bits |= 8;
  if (alb.recordOrdinal() == -1) bits |= 16;
  if (alb.saveResume() == 1) bits |= 32;
  /* UNKNOWN position is refused: leafOS would otherwise print a 0:00 that
   * nobody measured. This is the second load in the recorded call log. */
  if (alb.load(KEY_RELEASE, KEY_TRACK, KNOWN_DURATION_MS, UNKNOWN_MS) == 0) bits |= 64;
  return bits;
}
