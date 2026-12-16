/* runtime.ts — the 30 Hz creative-template loop and its AS router.
 *
 * The logical core stays at 60 Hz. This ring is the PRESENTATION ring: it
 * accepts a tick, presents on even ticks only, and refuses a repeated tick.
 * The router selects one sketch per screen from world.screen (the displayed
 * screen fact), while nav.ts resolves the input from the CORE's generated
 * state fields and calls the one screenReq door for a page target. The C core
 * records the same hit but does not navigate it while a guest is bound.
 */
import * as sk from "./generated/sketch.generated";
import { Graphics } from "./graphics";
import { World } from "./world";
import { SketchPage } from "./pages/interface";
import { PAGES, PAGE_COUNT } from "./generated/pages";
import { PRESENTATION } from "./layers";
import * as st from "./generated/state.generated";
import { copyStateLanes } from "./state_lane_io";
import { NavResolver, NavStack, HIT_SECTOR_HOLD } from "./nav";
import { LK_NAV_SCREEN_HOME } from "./generated/nav.generated";
import { U32, I32, Slot, i32FromU8 } from "./types";

export const SCREEN_COUNT: Slot = 6;
export const PRESENT_DIVISOR: I32 = 2;

/* The core owns the cursor reset and its generation. This is the AS
 * OBSERVATORY only: it notices a generation changed by a command at dispatch
 * time, and holds the notice until the page that paints the cursor consumes
 * it. Hidden layers and crossfades therefore cannot swallow the event. */
export class CursorPresentation {
  generation: I32 = -1;
  pending: bool = false;

  observe(world: World): void {
    const gen: I32 = st.motionStateMotionCursorResetGeneration(world.bytes, world.len);
    if (gen == st.STATE_ABSENT) return;
    /* A jump can land before this page is ever presented: the first
     * observation is a GENUINE one, not a baseline to swallow it. */
    if (this.generation < 0 ? gen != 0 : gen != this.generation) this.pending = true;
    this.generation = gen;
  }

  consume(): bool {
    const pending = this.pending;
    this.pending = false;
    return pending;
  }
}

export const CURSOR_PRESENTATION: CursorPresentation = new CursorPresentation();

/* Only the SCROLL count is still read straight from the hit record: the four
 * input facts used for routing come from state_core's generated accessors. */
const NAV_STEPS: I32 = 7;

export class KestrelRouter {
  active: I32 = -1;
  /* The resolver owns nav_seq dedupe; the mirror is for readers of this class. */
  lastNavSeq: I32 = -1;
  readonly nav: NavResolver = new NavResolver();
  /* The ROUTER owns history: C never sees this stack on the guest path. */
  readonly stack: NavStack = new NavStack();

  constructor() { this.stack.reset(LK_NAV_SCREEN_HOME); }

  select(screen: Slot): I32 {
    return screen < SCREEN_COUNT ? i32FromU8(screen) : 0;
  }

  private dispatchNav(page: SketchPage, world: World): void {
    const steps: I32 = sk.navEvent(NAV_STEPS);
    const decision = this.nav.resolve(world.bytes, world.len);
    this.lastNavSeq = this.nav.lastSeq;
    if (decision.seen) {
      if (decision.kind == HIT_SECTOR_HOLD) {
        page.onHold(decision.sector);
      } else if (decision.kind != 0) {
        page.onHit(decision.kind, decision.sector,
                   decision.action, decision.target);
      }
      /* ONE navigation per nav_seq: the AS decision is the only caller of
       * this door. A page crossing pushes here, a declared pop/root crossing
       * pops, and an @action or self-link (target -1 or current page) leaves
       * the stack alone. A refused push/pop never adds a second navigation. */
      if (decision.target >= 0) {
        if (decision.isPop)
          this.stack.pop();
        else if (decision.target != this.stack.current())
          this.stack.push(decision.target);
        sk.screenReq(decision.target);
      }
    }
    if (steps != 0) page.onScroll(steps);
  }

  /* The router owns routing and nav only. The layer presentation owns the
   * optional crossfade scope and the ONE z-ordered walk of every page's
   * providers; hiding a layer cannot change this decision or the core state. */
  draw(g: Graphics, world: World, tick: I32): void {
    const route: I32 = this.select(world.screen);
    this.active = route;
    if (route >= 0 && route < PAGE_COUNT) {
      this.dispatchNav(PAGES[route], world);
      /* dispatchNav issued the core command AFTER the host copied core|host.
       * Refresh MOTION ALONE, into its own buffer, before the walk: the
       * generation is observable on THIS presentation, not a later one, and a
       * second whole-state read can no longer overwrite the captured facts the
       * nav decision already used. world.parseMotion appends the lane behind
       * them in the pin's order; the cadence stays the ring's 30 Hz. */
      const motionLen: I32 = copyStateLanes(
        <i32>world.motionBytes.dataStart, world.motionBytes.length,
        st.STATE_LANE_MOTION);
      world.parseMotion(world.motionBytes, motionLen > 0 ? motionLen : 0);
      CURSOR_PRESENTATION.observe(world);
      PRESENTATION.draw(g, world, tick, PAGES, route);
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
