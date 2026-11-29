/* runtime.ts — the 30 Hz creative-template loop and its kestrel router.
 *
 * The logical core stays at 60 Hz. This ring is the PRESENTATION ring: it
 * accepts a tick, presents on even ticks only, and refuses a repeated tick.
 * The router selects one sketch per screen from the live World's navigation
 * state; it does not replace leafOS's C state machine or kestrel_resolve.
 */
import { Graphics } from "./graphics";
import { World } from "./world";
import { PAGES, PAGE_COUNT } from "./pages";
import { U32, I32, Slot, i32FromU8 } from "./types";

export const SCREEN_COUNT: Slot = 6;
export const PRESENT_DIVISOR: I32 = 2;

export class KestrelRouter {
  active: I32 = -1;

  select(screen: Slot): I32 {
    return screen < SCREEN_COUNT ? i32FromU8(screen) : 0;
  }

  draw(g: Graphics, world: World, tick: I32): void {
    const route: I32 = this.select(world.screen);
    this.active = route;
    // One named p5-shaped sketch per screen. The array owns the order; this
    // router owns only the choice, matching leafos' C kestrel_resolve.
    if (route >= 0 && route < PAGE_COUNT) PAGES[route].draw(g, world, tick);
  }
}

export class PresentationLoop {
  readonly router: KestrelRouter;
  lastTick: I32 = -1;
  presented: U32 = 0;

  constructor(router: KestrelRouter) { this.router = router; }

  /* -1: not a presentation tick (odd, negative or repeated). 1: drew.
   * The host may call this once per logical 60 Hz tick; the panel sees 30 Hz. */
  draw(g: Graphics, world: World, tick: I32): I32 {
    if (tick < 0 || (tick % PRESENT_DIVISOR) != 0 || tick == this.lastTick) return -1;
    this.lastTick = tick;
    this.presented += 1;
    this.router.draw(g, world, tick);
    g.flush();
    return 1;
  }
}
