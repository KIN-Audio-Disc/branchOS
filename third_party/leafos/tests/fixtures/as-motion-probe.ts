/* as-motion-probe.ts — standalone AS guest for tests/leafos-motion.test.mjs.
 *
 * Outside src/entry.ts so the shipped module and its 23-import contract stay
 * untouched. It instantiates the two shipped tween classes, keeps one of each
 * as module state so retarget continuity can be observed, and exports only
 * integer scalars. The one host call is the existing motion-ease shim.
 */
import { Tween, AngularTween, MOTION_LINEAR, MOTION_SMOOTH } from "../../src/motion";

const tween = new Tween(0, 1000, 4, MOTION_LINEAR);
const angle = new AngularTween(65500, 100, 4, MOTION_LINEAR);

export function tweenReset(from: i32, to: i32, duration: i32, curve: i32): void {
  tween.reset(from, to, duration, curve);
}
export function tweenSample(): i32 { return tween.sample(); }
export function tweenTick(): void { tween.tick(); }
export function tweenRetarget(to: i32, duration: i32, curve: i32): void {
  tween.retarget(to, duration, curve);
}

export function angleReset(from: i32, to: i32, duration: i32, curve: i32): void {
  angle.resetBam16(from, to, duration, curve);
}
export function angleSample(): i32 { return angle.sampleBam16(); }
export function angleTick(): void { angle.tick(); }
export function angleRetarget(to: i32, duration: i32, curve: i32): void {
  angle.retargetBam16(to, duration, curve);
}
export function angleFold(from: i32, to: i32): i32 {
  return AngularTween.foldBam16(from, to);
}

/* Exercised so the smooth curve is compiled in too, without a second guest. */
export function smoothSample(): i32 {
  const s = new Tween(0, 1000, 4, MOTION_SMOOTH);
  s.elapsed = 2;
  return s.sample();
}
