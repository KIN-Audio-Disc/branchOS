/* progress-ring.ts — ProgressRing, the PLAYING indicator (track + sweep).
 *
 * Owns: the always-on white track ring, the selection-coloured progress arc
 *       and the one motion command (motionTo or motionCancel) the owned
 *       PlayingViewState asks for after the frame is drawn.
 * Does not own: transport status/pair, the host's audible position, the
 *       progress latch or the generation decision (src/sound/playing-view.ts),
 *       the motion sampler (the core), or a second clock. The page supplies
 *       the sampled BAM16 endpoint and the view machine; this component never
 *       reads a clock or allocates.
 * States: the rest/scrubbing/paused/ended/unknown state lives in the passed
 *       PlayingViewState, not here.
 * Hit region: none (the page's Ring owns the band hits).
 * Layer slot: indicator.
 * Environment keys: ringOuter, strokeWeight, accent (sweep ink).
 */
import { Graphics } from "../../graphics";
import { I32 } from "../../types";
import { Environment, envR, envG, envB, CENTER_X, CENTER_Y, ENV } from "../env";
import { PlayingViewState } from "../../sound/playing-view";
import { motionTo, motionCancel } from "../../generated/sketch.generated";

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

  /** Execute the machine's one wantsTween / wantsCancel command. */
  commands(view: PlayingViewState): void {
    if (view.wantsTween) {
      if (motionTo(view.slot(), view.tweenTargetQ16,
                   view.tweenTicks(), view.tweenCurve()) == 0)
        view.tweenAccepted();
    } else if (view.wantsCancel) {
      if (motionCancel(view.slot()) == 0)
        view.cancelAccepted();
    }
  }
}
