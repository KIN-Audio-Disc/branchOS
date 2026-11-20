/* runtime.ts — the 30 Hz creative-template loop and its kestrel router.
 *
 * The logical core stays at 60 Hz. This ring is the PRESENTATION ring: it
 * accepts a tick, presents on even ticks only, and refuses a repeated tick.
 * The router selects one sketch per screen from the live World's navigation
 * state; it does not replace leafOS's C state machine or kestrel_resolve.
 */
import { Graphics } from "./graphics";
import { World } from "./world";
import {
  Component, Chrome, Medallion, KestrelRing, Coverflow, TextLabel
} from "./components";

export const SCREEN_COUNT: u8 = 6;
export const PRESENT_DIVISOR: i32 = 2;

export class KestrelRouter {
  readonly chrome: Chrome = new Chrome();
  readonly medallion: Medallion = new Medallion();
  readonly ring: KestrelRing = new KestrelRing();
  readonly coverflow: Coverflow = new Coverflow();
  readonly label: TextLabel = new TextLabel();
  active: i32 = -1;

  select(screen: u8): i32 {
    return screen < SCREEN_COUNT ? <i32>screen : 0;
  }

  draw(g: Graphics, world: World, tick: i32): void {
    const route: i32 = this.select(world.screen);
    this.active = route;
    this.chrome.draw(g, world, tick);
    if (route == 0) {
      this.ring.draw(g, world, tick);
      this.medallion.draw(g, world, tick);
      this.coverflow.draw(g, world, tick);
      this.label.draw(g, world, tick);
    } else if (route == 1 || route == 2) {
      this.label.draw(g, world, tick);
      this.coverflow.draw(g, world, tick);
    } else {
      this.medallion.draw(g, world, tick);
      this.label.draw(g, world, tick);
    }
  }
}

export class PresentationLoop {
  readonly router: KestrelRouter;
  lastTick: i32 = -1;
  presented: u32 = 0;

  constructor(router: KestrelRouter) { this.router = router; }

  /* -1: not a presentation tick (odd, negative or repeated). 1: drew.
   * The host may call this once per logical 60 Hz tick; the panel sees 30 Hz. */
  draw(g: Graphics, world: World, tick: i32): i32 {
    if (tick < 0 || (tick % PRESENT_DIVISOR) != 0 || tick == this.lastTick) return -1;
    this.lastTick = tick;
    this.presented += 1;
    this.router.draw(g, world, tick);
    g.flush();
    return 1;
  }
}
