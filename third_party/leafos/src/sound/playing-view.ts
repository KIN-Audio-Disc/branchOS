/* sound/playing-view.ts — the PLAYING view-mode machine and ring angle.
 *
 * Option A: the ring derives ONLY from confirmed host facts (state_host ids
 * 73/74) and TRANSPORT status/pendingSeek/refusal. `frame()` is pure/read-only
 * with respect to the core and the host: it crosses no door, issues no tween
 * or cancel, reads no motion_state generation and owns no second clock. It
 * returns the angle in whole degrees (0..359) clamped from
 * (360 * confirmedPosMs) / confirmedDurMs, and holds the last confirmed angle
 * while a single seek command is in flight (SEEKING) until ack or timeout.
 *
 * Integer only, no allocation after init, deterministic.
 */
import {
  TRANSPORT_UNAVAILABLE, TRANSPORT_ENDED, TRANSPORT_PAUSED
} from "./transport";

/* View modes. */
export const VIEW_REST: i32 = 0;
export const VIEW_SCRUBBING: i32 = 1;
export const VIEW_PAUSED: i32 = 2;
export const VIEW_ENDED: i32 = 3;
export const VIEW_UNKNOWN: i32 = 4;
export const VIEW_SEEKING: i32 = 5;

/* The scrub window is a 60-tick presentation window (kept for the mode
 * machine's arm/expire contract). */
export const SCRUB_WINDOW_TICKS: i32 = 60;
export const FULL_TURN_DEGREES: i32 = 360;
export const MAX_DEGREES: i32 = 359;

export class PlayingViewState {
  view: i32 = VIEW_REST;
  lastDegrees: i32 = 0;
  hasConfirmedAngle: bool = false;
  scrubTicks: i32 = 0;

  reset(): void {
    this.view = VIEW_REST;
    this.lastDegrees = 0;
    this.hasConfirmedAngle = false;
    this.scrubTicks = 0;
  }

  /* The mode a settled frame is in, from the transport status and whether the
   * host confirmed a measurable duration/position pair. Unknown time is a
   * NAMED mode, never a zero-length bar. */
  static modeFor(status: u8, timeKnown: bool, seeking: bool = false): i32 {
    if (seeking) return VIEW_SEEKING;
    if (status == TRANSPORT_UNAVAILABLE) return VIEW_UNKNOWN;
    if (!timeKnown) return VIEW_UNKNOWN;
    if (status == TRANSPORT_ENDED) return VIEW_ENDED;
    if (status == TRANSPORT_PAUSED) return VIEW_PAUSED;
    return VIEW_REST;
  }

  /* Arm (or refresh) the 60-tick scrubbing window. */
  armScrub(status: u8, timeKnown: bool, seeking: bool = false): i32 {
    this.view = VIEW_SCRUBBING;
    this.scrubTicks = SCRUB_WINDOW_TICKS;
    return this.view;
  }

  /* Advance the scrub window one presentation. At zero ticks it expires to
   * the mode the transport status and confirmed facts name. */
  tickScrub(status: u8, timeKnown: bool, seeking: bool = false): i32 {
    if (this.view == VIEW_SCRUBBING) {
      if (this.scrubTicks > 0) this.scrubTicks -= 1;
      if (this.scrubTicks == 0)
        this.view = PlayingViewState.modeFor(status, timeKnown, seeking);
    } else {
      this.view = PlayingViewState.modeFor(status, timeKnown, seeking);
    }
    return this.view;
  }

  /* One presentation. Pure/read-only: no motionTo, motionCancel, generation
   * latch or projection door. SEEKING holds the last confirmed angle; every
   * other frame with a known pair returns (360 * posMs) / durMs clamped to
   * 0..359 and remembers it for the next held frame. */
  frame(posMs: i32, durMs: i32, status: u8, seeking: bool = false): i32 {
    const timeKnown: bool = durMs > 0 && posMs >= 0;
    this.tickScrub(status, timeKnown, seeking);
    if (seeking || !timeKnown || status == TRANSPORT_UNAVAILABLE)
      return this.hasConfirmedAngle ? this.lastDegrees : 0;
    let degrees: i32 = (FULL_TURN_DEGREES * posMs) / durMs;
    if (degrees < 0) degrees = 0;
    else if (degrees > MAX_DEGREES) degrees = MAX_DEGREES;
    this.lastDegrees = degrees;
    this.hasConfirmedAngle = true;
    return degrees;
  }
}
