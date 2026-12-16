/* motion.ts — page-owned tweens over the nautilus Q16 sampler.
 *
 * The C shim supplies the maths; this module supplies only the state a page
 * needs: a current value, elapsed ticks and a target. No float, no clock and
 * no second easing implementation. A retarget starts from the LAST SAMPLE,
 * so interrupting a tween never snaps back to its old origin.
 */
import * as sk from "./generated/sketch.generated";

export const MOTION_LINEAR: i32 = 0;
export const MOTION_SMOOTH: i32 = 1;

export class Tween {
  from: i32 = 0;
  to: i32 = 0;
  elapsed: i32 = 0;
  duration: i32 = 1;
  curve: i32 = MOTION_LINEAR;

  constructor(from: i32, to: i32, duration: i32, curve: i32) {
    this.reset(from, to, duration, curve);
  }

  reset(from: i32, to: i32, duration: i32, curve: i32): void {
    this.from = from;
    this.to = to;
    this.elapsed = 0;
    this.duration = duration < 1 ? 1 : duration;
    this.curve = curve;
  }

  sample(): i32 {
    return sk.motionEase(this.from, this.to, this.elapsed, this.duration, this.curve);
  }

  tick(): void {
    if (this.elapsed < this.duration) this.elapsed++;
  }

  settled(): bool { return this.elapsed >= this.duration; }

  /* Interrupt: the new tween begins where the old one currently stands. */
  retarget(to: i32, duration: i32, curve: i32): void {
    this.reset(this.sample(), to, duration, curve);
  }
}

/* AngularTween is the BAM16 twin of Tween. sk.motionEase samples a signed
 * interval on a straight line, so the shortest-path fold belongs here: an
 * angle difference is folded at half a turn into [-32768, 32767] (an exact
 * half turn goes backwards), then only the magnitude is sampled by the C
 * curve. The wrapped sum is always in [0, 65535]. Integer maths only. */
export class AngularTween {
  from: i32 = 0;
  to: i32 = 0;
  elapsed: i32 = 0;
  duration: i32 = 1;
  curve: i32 = MOTION_LINEAR;

  constructor(from: i32, to: i32, duration: i32, curve: i32) {
    this.resetBam16(from, to, duration, curve);
  }

  static foldBam16(from: i32, to: i32): i32 {
    let delta = (to & 0xffff) - (from & 0xffff);
    if (delta > 32767) delta -= 65536;
    else if (delta < -32768) delta += 65536;
    return delta;
  }

  resetBam16(from: i32, to: i32, duration: i32, curve: i32): void {
    this.from = from & 0xffff;
    this.to = to & 0xffff;
    this.elapsed = 0;
    this.duration = duration < 1 ? 1 : duration;
    this.curve = curve;
  }

  sampleBam16(): i32 {
    const delta = AngularTween.foldBam16(this.from, this.to);
    return (this.from + sk.motionEase(0, delta, this.elapsed, this.duration, this.curve)) & 0xffff;
  }

  tick(): void {
    if (this.elapsed < this.duration) this.elapsed++;
  }

  settled(): bool { return this.elapsed >= this.duration; }

  /* Interrupt: the next tween starts at the last wrapped sample. */
  retargetBam16(to: i32, duration: i32, curve: i32): void {
    this.resetBam16(this.sampleBam16(), to, duration, curve);
  }
}

/* A fixed registry so pages can name tweens without allocating per frame. */
export class Motion {
  private slots: Tween[] = [];

  constructor(count: i32) {
    for (let i = 0; i < count; i++)
      this.slots.push(new Tween(0, 0, 1, MOTION_LINEAR));
  }

  to(id: i32, from: i32, to: i32, duration: i32, curve: i32): void {
    if (id < 0 || id >= this.slots.length) return;
    this.slots[id].reset(from, to, duration, curve);
  }

  sample(id: i32): i32 {
    return id >= 0 && id < this.slots.length ? this.slots[id].sample() : 0;
  }

  tick(): void {
    for (let i = 0; i < this.slots.length; i++) this.slots[i].tick();
  }

  settled(id: i32): bool {
    return id < 0 || id >= this.slots.length || this.slots[id].settled();
  }
}
