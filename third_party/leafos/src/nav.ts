/* nav.ts — the guest's routing decision.
 *
 * The input facts come from the CORE's generated state accessors, never from
 * a guest copy of the record. AS classifies the zone from the core's radius
 * and the generated page-layer boundary; C's nav_zone field 17 is an observed
 * fact, not an AS decision. The CORE resolves the sector, target and action
 * and emits them as ids 21..23. This module CONSUMES those ids: it never
 * recomputes a nearest angle or re-reads a declared target. A page target is
 * the ONE thing it does: call the shipped screenReq door. An @action name
 * stays in the page's hook. With a guest bound, C does NOT navigate from the
 * hit — one finger, one navigation.
 */
import * as sk from "./generated/sketch.generated";
import * as st from "./generated/state.generated";
import {
  LK_NAV_PAGES, LK_NAV_SCREEN_HOME, LK_NAV_RADIUS_MEDALLION,
  LK_NAV_LINK_POP, LK_NAV_LINK_ACTION, RING_COUNTS, ACTION_NAMES
} from "./generated/nav.generated";
import { I32 } from "./types";

export const ZONE_MEDALLION: I32 = 0;
export const ZONE_RING: I32 = 2;
export const HIT_SECTOR: I32 = 1;
export const HIT_SECTOR_HOLD: I32 = 4;
export const NAV_STACK_DEPTH: I32 = 8;
export const NAV_REFUSED: I32 = -1;
const NAV_KIND: I32 = 1; /* only the gesture kind; the geometry is state_core */
const NAV_STEPS: I32 = 7;

/* The AS-owned back history. C's stack is untouched on the guest path: this
 * stack, not a C readback, says where a pop returns to. Depth includes root. */
export class NavStack {
  ids: Int32Array = new Int32Array(NAV_STACK_DEPTH);
  depth: I32 = 0;

  reset(root: I32): void {
    for (let i = 0; i < NAV_STACK_DEPTH; i++) this.ids[i] = 0;
    this.ids[0] = root;
    this.depth = 1;
  }

  push(id: I32): I32 {
    if (this.depth >= NAV_STACK_DEPTH) return NAV_REFUSED;
    this.ids[this.depth] = id;
    this.depth += 1;
    return this.depth;
  }

  pop(): I32 {
    if (this.depth <= 1) return NAV_REFUSED;
    this.depth -= 1;
    return this.ids[this.depth];
  }

  current(): I32 {
    return this.depth > 0 ? this.ids[this.depth - 1] : NAV_REFUSED;
  }
}

export class NavDecision {
  seen: bool = false;
  kind: I32 = 0;
  zone: I32 = -1;
  sector: I32 = 0;
  action: I32 = 0;
  /* -1 means "no screen request": an @action, a swallowed medallion, a hold
   * or a self-link. The root id is a real request for a pop target. */
  target: I32 = -1;
  isPop: bool = false;
  actionName: string = "";
}

/* Zone from the CORE's observed radius and the generated medallion boundary.
 * Field 17 is never consulted here. */
export function classifyNavZone(screen: I32, radius: I32): I32 {
  if (radius < LK_NAV_RADIUS_MEDALLION) return ZONE_MEDALLION;
  return ZONE_RING;
}

export class NavResolver {
  /* The ONLY guest-side nav memory: the last sequence consumed, plus the one
   * reused result object. No copy of the record, no queue, no per-frame heap. */
  lastSeq: I32 = -1;
  /* The AS-classified zone from the last consumed hit, for router readers. */
  lastZone: I32 = -1;
  private out: NavDecision = new NavDecision();

  resolve(bytes: Uint8Array, len: I32): NavDecision {
    const out = this.out;
    out.seen = false;
    out.kind = 0;
    out.zone = -1;
    out.sector = 0;
    out.action = 0;
    out.target = -1;
    out.isPop = false;
    out.actionName = "";
    const seq: I32 = st.stateCoreNavSeq(bytes, len);
    if (seq == st.STATE_ABSENT || seq == 0 || seq == this.lastSeq)
      return out;
    /* A wheel record reuses the last hit's fields with a new seq. It is a
     * SCROLL, not a second finger: dispatch no hit and navigate nowhere. */
    if (sk.navEvent(NAV_STEPS) != 0) {
      this.lastSeq = seq;
      return out;
    }
    const screen: I32 = st.stateCoreNavScreen(bytes, len);
    const radius: I32 = st.stateCoreNavRadius(bytes, len);
    const sector: I32 = st.stateCoreNavHitSector(bytes, len);
    const target: I32 = st.stateCoreNavHitTarget(bytes, len);
    const action: I32 = st.stateCoreNavHitAction(bytes, len);
    if (screen == st.STATE_ABSENT || radius == st.STATE_ABSENT ||
        sector == st.STATE_ABSENT || target == st.STATE_ABSENT ||
        action == st.STATE_ABSENT || screen < 0 ||
        screen >= LK_NAV_PAGES.length)
      return out;
    this.lastSeq = seq;
    this.lastZone = classifyNavZone(screen, radius);
    const zone: I32 = this.lastZone;
    out.zone = zone;
    const kind: I32 = sk.navEvent(NAV_KIND);
    out.seen = true;
    out.kind = kind;

    if (zone == ZONE_RING) {
      const n: I32 = RING_COUNTS[screen];
      if (sector < 0 || sector >= n) return out; /* no invented sector */
      out.sector = sector;
      out.action = action >= 0 && action < ACTION_NAMES.length ? action : 0;
      if (kind == HIT_SECTOR_HOLD) return out; /* a hold never navigates */
      if (target == LK_NAV_LINK_POP) {
        out.target = LK_NAV_SCREEN_HOME;
        out.isPop = true;
      } else if (target == LK_NAV_LINK_ACTION) {
        if (out.action > 0) out.actionName = ACTION_NAMES[out.action];
      } else if (target >= 0 && target < LK_NAV_PAGES.length) {
        out.target = target;
      }
      return out;
    }
    return out; /* a swallowed medallion is a fact, not a navigation */
  }
}
