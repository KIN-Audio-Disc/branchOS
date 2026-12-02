/* runtime.ts — the 30 Hz creative-template loop and its kestrel router.
 *
 * The logical core stays at 60 Hz. This ring is the PRESENTATION ring: it
 * accepts a tick, presents on even ticks only, and refuses a repeated tick.
 * The router selects one sketch per screen from the screen fact in the core's
 * state record; it does not replace leafOS's C state machine or kestrel_resolve.
 */
import * as sk from "./sketch.generated";
import { Graphics } from "./graphics";
import { World } from "./world";
import { SketchPage } from "./pages/interface";
import { PAGES, PAGE_COUNT } from "./pages";
import { U32, I32, Slot, i32FromU8 } from "./types";

export const SCREEN_COUNT: Slot = 6;
export const PRESENT_DIVISOR: I32 = 2;

/* Field codes of the core's one HIT/SCROLL record (leafos_wasm.h). The core
 * owns the record and the router; AS only reads fields and calls the active
 * page's hooks. Zone and angle stay in the core: no page needs them yet. */
const NAV_SEQ: I32 = 0;
const NAV_KIND: I32 = 1;
const NAV_KIND_SECTOR_HOLD: I32 = 4;
const NAV_SECTOR: I32 = 2;
const NAV_ACTION: I32 = 3;
const NAV_TARGET: I32 = 5;
const NAV_STEPS: I32 = 7;

export class KestrelRouter {
  active: I32 = -1;
  /* The only guest-side nav state: the last sequence seen on a presented
   * frame. No queue, no copy of the record — the core answers every field. */
  lastNavSeq: I32 = -1;

  select(screen: Slot): I32 {
    return screen < SCREEN_COUNT ? i32FromU8(screen) : 0;
  }

  private dispatchNav(page: SketchPage): void {
    const seq: I32 = sk.navEvent(NAV_SEQ);
    if (seq != this.lastNavSeq) {
      this.lastNavSeq = seq;
      const kind: I32 = sk.navEvent(NAV_KIND);
      if (kind == NAV_KIND_SECTOR_HOLD) {
        page.onHold(sk.navEvent(NAV_SECTOR));
      } else if (kind != 0) {
        page.onHit(kind, sk.navEvent(NAV_SECTOR),
                   sk.navEvent(NAV_ACTION), sk.navEvent(NAV_TARGET));
      }
    }
    const steps: I32 = sk.navEvent(NAV_STEPS);
    if (steps != 0) page.onScroll(steps);
  }

  draw(g: Graphics, world: World, tick: I32): void {
    const route: I32 = this.select(world.screen);
    this.active = route;
    // One named p5-shaped sketch per screen. The array owns the order; this
    // router owns only the choice, matching leafos' C kestrel_resolve.
    if (route >= 0 && route < PAGE_COUNT) {
      this.dispatchNav(PAGES[route]);
      PAGES[route].draw(g, world, tick);
    }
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
