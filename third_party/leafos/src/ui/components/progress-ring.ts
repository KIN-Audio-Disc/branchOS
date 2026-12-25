/* progress-ring.ts — ProgressRing, the PLAYING indicator (track + sweep).
 *
 * Owns: the always-on white track ring and the selection-coloured progress
 *       arc at the caller-supplied BAM16 endpoint.
 * Does not own: transport status/pair, the host's audible position, the
 *       progress angle (src/sound/playing-view.ts), the motion sampler (the
 *       core), or any motionTo/motionCancel command — those retired doors are
 *       not ring authorities in Option A. This component never reads a clock
 *       or allocates.
 * States: the rest/scrubbing/paused/ended/unknown/seeking mode lives in the
 *       PlayingViewState, not here.
 * Hit region: none (the page's Ring owns the band hits).
 * Layer slot: indicator.
 * Environment keys: ringOuter, strokeWeight, accent (sweep ink).
 */
import { Graphics } from "../../graphics";
import { I32 } from "../../types";
import { envR, envG, envB, CENTER_X, CENTER_Y, ENV } from "../env";

export class ProgressRingPainter {
  /** The white 360-degree track. Caller owns flush/resetTransform order. */
  ring(g: Graphics): void {
    const env = ENV.current();
    g.noFill();
    g.strokeWeight(env.strokeWeight);
    g.stroke(g.color(255, 255, 255, 255));
    g.ring(CENTER_X, CENTER_Y, env.ringOuter * 2);
  }

  /** The coloured progress sweep for a measured BAM16 endpoint. */
  arc(g: Graphics, bam: I32): void {
    const env = ENV.current();
    g.noFill();
    g.strokeWeight(env.strokeWeight);
    const ac = env.accent;
    g.stroke(g.color(envR(ac), envG(ac), envB(ac), 255));
    const d = env.ringOuter * 2;
    g.arc(CENTER_X, CENTER_Y, d, d, 0, bam);
  }
}
