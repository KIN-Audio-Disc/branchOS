/* sound/playing-view.ts — the PLAYING view-mode machine and cursor-reset latch.
 *
 * Owns the page's MODE (rest cover, scrubbing CD plate with a 60-tick window,
 * paused, ended, unknown), the progress latch (lastSample/lastTargetQ16), the
 * one 60-tick LINEAR tween decision, and consumption of the core's cursor-reset
 * generation. It does not own media time (the host/transport does), the motion
 * sampler (the core does) or a second clock: every sample is supplied by the
 * caller. Integer only, no allocation after init, deterministic.
 *
 * The generation protocol, stated once:
 *   reset frame      -> latch target+sample, draw the target, NO tween, no cancel
 *   changed sample   -> commission one 60-tick LINEAR tween (page calls motionTo)
 *   pause / UNKNOWN  -> stopProgress (page calls motionCancel; latch clears only
 *                       when the core accepted the cancel)
 *   hidden layer or crossfade -> CURSOR_PRESENTATION.observe holds the pending
 *                       generation until the indicator actually paints, so the
 *                       event cannot be swallowed; the reset frame outranks both
 *                       pause and UNKNOWN.
 */
import * as st from "../generated/state.generated";
import {
  TRANSPORT_PAUSED, TRANSPORT_ENDED, TRANSPORT_UNAVAILABLE
} from "./transport";

/* View modes. */
export const VIEW_REST: i32 = 0;
export const VIEW_SCRUBBING: i32 = 1;
export const VIEW_PAUSED: i32 = 2;
export const VIEW_ENDED: i32 = 3;
export const VIEW_UNKNOWN: i32 = 4;

/* The scrub window is a 60-tick presentation window; the progress tween is the
 * one 60-tick LINEAR ramp the 30 Hz indicator samples. */
export const SCRUB_WINDOW_TICKS: i32 = 60;
export const PROGRESS_SLOT: i32 = 0;
export const PROGRESS_TWEEN_TICKS: i32 = 60;
export const PROGRESS_CURVE_LINEAR: i32 = 0;
export const FULL_TURN_DEGREES: i32 = 360;
export const MAX_DEGREES: i32 = 359;

/* The core owns the cursor reset and its generation. This is the AS
 * OBSERVATORY only: observe notices a generation changed by a command and
 * holds the notice until the view consumes it, so hidden layers and crossfades
 * cannot swallow the event. */
export class CursorPresentation {
  generation: i32 = -1;
  pending: bool = false;

  observe(bytes: Uint8Array, len: i32): void {
    const gen: i32 = st.motionStateMotionCursorResetGeneration(bytes, len);
    if (gen == st.STATE_ABSENT) return;
    /* A jump can land before the page is ever presented: the first
     * observation is a GENUINE one, not a baseline to swallow it. */
    if (this.generation < 0 ? gen != 0 : gen != this.generation) this.pending = true;
    this.generation = gen;
  }

  consume(): bool {
    const pending = this.pending;
    this.pending = false;
    return pending;
  }

  reset(): void {
    this.generation = -1;
    this.pending = false;
  }
}

export const CURSOR_PRESENTATION: CursorPresentation = new CursorPresentation();

export class PlayingViewState {
  view: i32 = VIEW_REST;
  lastSample: i32 = -1;
  lastTargetQ16: i32 = 0;
  scrubTicks: i32 = 0;

  /* What the page must do after drawing displayQ16: at most one of wantsTween
   * and wantsCancel is set by frame(). */
  wantsTween: bool = false;
  tweenTargetQ16: i32 = 0;
  pendingSample: i32 = -1;
  wantsCancel: bool = false;
  displayQ16: i32 = 0;

  reset(): void {
    this.view = VIEW_REST;
    this.lastSample = -1;
    this.lastTargetQ16 = 0;
    this.scrubTicks = 0;
    this.wantsTween = false;
    this.tweenTargetQ16 = 0;
    this.pendingSample = -1;
    this.wantsCancel = false;
    this.displayQ16 = 0;
  }

  /* The mode a settled frame is in, from the transport status and whether the
   * host supplied a measured time pair. Unknown time is a NAMED mode, never a
   * zero-length bar. */
  static modeFor(status: u8, timeKnown: bool): i32 {
    if (status == TRANSPORT_UNAVAILABLE) return VIEW_UNKNOWN;
    if (!timeKnown) return VIEW_UNKNOWN;
    if (status == TRANSPORT_ENDED) return VIEW_ENDED;
    if (status == TRANSPORT_PAUSED) return VIEW_PAUSED;
    return VIEW_REST;
  }

  /* Arm (or refresh) the 60-tick scrubbing window. */
  armScrub(status: u8, timeKnown: bool): i32 {
    this.view = VIEW_SCRUBBING;
    this.scrubTicks = SCRUB_WINDOW_TICKS;
    return this.view;
  }

  /* Advance the scrub window one presentation. At zero ticks it expires to
   * the mode the transport status and time facts name; a non-scrubbing view
   * simply tracks the transport/time mode. */
  tickScrub(status: u8, timeKnown: bool): i32 {
    if (this.view == VIEW_SCRUBBING) {
      if (this.scrubTicks > 0) this.scrubTicks -= 1;
      if (this.scrubTicks == 0)
        this.view = PlayingViewState.modeFor(status, timeKnown);
    } else {
      this.view = PlayingViewState.modeFor(status, timeKnown);
    }
    return this.view;
  }

  /* The one tween command the view may commission (playing-view owns the
   * constants; the page forwards them to motionTo/motionCancel). */
  slot(): i32 { return PROGRESS_SLOT; }
  tweenTicks(): i32 { return PROGRESS_TWEEN_TICKS; }
  tweenCurve(): i32 { return PROGRESS_CURVE_LINEAR; }

  /* One presentation. Consumes the pending cursor-reset generation, reads the
   * motion lane for this tick and updates the latch/mode. Returns the Q16
   * value the page draws this frame; the page then executes the single
   * wantsTween or wantsCancel command. Drawing happens BEFORE a new tween is
   * commissioned, so a new sample cannot jump the frame being presented. */
  frame(bytes: Uint8Array, len: i32, present: bool,
        sample: i32, durationSeconds: i32, playing: bool,
        status: u8): i32 {
    this.wantsTween = false;
    this.tweenTargetQ16 = 0;
    this.pendingSample = -1;
    this.wantsCancel = false;

    const timeKnown: bool = durationSeconds > 0 && sample >= 0;
    this.tickScrub(status, timeKnown);

    const resetFrame: bool = CURSOR_PRESENTATION.consume();
    const slot: i32 = st.motionStateMotionSlot(bytes, len);
    const resetTargetQ16: i32 = st.motionStateMotionCursorResetTargetQ16(bytes, len);
    const liveQ16: i32 = st.motionStateMotionValueQ16(bytes, len);

    /* ONE projection per presentation. On a reset frame the current sample
     * latches WITH the target, so an unchanged sample cannot commission a
     * stale ramp on the next frame. -1 is the sentinel. */
    if (resetFrame) {
      this.lastTargetQ16 = resetTargetQ16 == st.STATE_ABSENT ? 0 : resetTargetQ16;
      this.lastSample = sample < 0 ? -1 : sample;
    }

    let valueQ16: i32 = this.lastTargetQ16;
    if (!resetFrame && present && slot == PROGRESS_SLOT && liveQ16 != st.STATE_ABSENT)
      valueQ16 = liveQ16;
    this.displayQ16 = valueQ16;

    if (resetFrame) return valueQ16;
    if (!playing || !timeKnown) {
      if (this.lastSample >= 0) this.wantsCancel = true;
      return valueQ16;
    }
    if (sample != this.lastSample) {
      let degrees: i32 = (FULL_TURN_DEGREES * sample) / durationSeconds;
      if (degrees < 0) degrees = 0;
      else if (degrees > MAX_DEGREES) degrees = MAX_DEGREES;
      this.pendingSample = sample;
      this.tweenTargetQ16 = degrees << 16;
      this.wantsTween = true;
    }
    return valueQ16;
  }

  /* Called only when the core accepted the commissioned tween. */
  tweenAccepted(): void {
    if (!this.wantsTween) return;
    this.lastSample = this.pendingSample;
    this.lastTargetQ16 = this.tweenTargetQ16;
    this.wantsTween = false;
  }

  /* Called only when the core accepted the cancel. */
  cancelAccepted(): void {
    if (!this.wantsCancel) return;
    this.lastSample = -1;
    this.lastTargetQ16 = 0;
    this.wantsCancel = false;
  }
}
