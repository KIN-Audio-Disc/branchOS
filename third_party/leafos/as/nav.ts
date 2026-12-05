/* nav.ts — the guest's routing decision.
 *
 * The input facts come from the CORE's generated state accessors (nav_screen,
 * nav_radius, nav_angle_bam16, nav_seq in state_core), never from a guest copy
 * of the record. AS classifies the zone from that radius and the generated
 * page-layer boundaries; C's nav_zone field 17 is an observed fact, not an
 * AS decision. The geometry and links come from the generated view of the
 * checked-in AS page declarations. A page target is the ONE thing this module
 * does: call the shipped screenReq door. An @action name stays in the page's
 * hook. The C core records the same hit but, with a guest bound, does NOT
 * navigate from it — one finger, one navigation.
 */
import * as sk from "./sketch.generated";
import * as st from "./state.generated";
import {
  LK_NAV_PAGES, LK_NAV_SCREEN_HOME, LK_NAV_RADIUS_MEDALLION,
  LK_NAV_RADIUS_WEDGES_OUT, RING_ANGLES, RING_TARGETS,
  RING_COUNTS, WEDGES, SCREEN_WEDGE_OFFSETS, SCREEN_WEDGE_COUNTS,
  ACTION_NAMES
} from "./nav.generated";
import { I32 } from "./types";

export const ZONE_MEDALLION: I32 = 0;
export const ZONE_WEDGES: I32 = 1;
export const ZONE_RING: I32 = 2;
export const HIT_SECTOR: I32 = 1;
export const HIT_WEDGE: I32 = 2;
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
  wedgeSlot: string = "";
}

/* Zone from the CORE's observed radius plus the generated page boundaries.
 * HOME's whole face outside the medallion is its item ring; other pages split
 * the spoke band from the bezel. Field 17 is never consulted here. */
export function classifyNavZone(screen: I32, radius: I32): I32 {
  if (radius < LK_NAV_RADIUS_MEDALLION) return ZONE_MEDALLION;
  if (screen == LK_NAV_SCREEN_HOME) return ZONE_RING;
  if (radius <= LK_NAV_RADIUS_WEDGES_OUT) return ZONE_WEDGES;
  return ZONE_RING;
}

/* Circular BAM16 distance, folded at half a turn; first row wins a tie. */
function bamDistance(a: I32, b: I32): I32 {
  let d: I32 = (a - b) & 0xffff;
  if (d > 32768) d = 65536 - d;
  return d;
}

function pageId(screen: string): I32 {
  for (let i = 0; i < LK_NAV_PAGES.length; i++) {
    if (LK_NAV_PAGES[i].screen == screen) return i;
  }
  return -1;
}

/* A target is a page name, "pop" (the declared root id) or "@name". Only a
 * page name or pop produces a navigation request. */
function linkTarget(target: string, decision: NavDecision): void {
  if (target == "pop") {
    decision.target = LK_NAV_SCREEN_HOME;
    decision.isPop = true;
  } else if (target.length > 0 && target.charAt(0) == '@') {
    decision.actionName = target.substring(1);
  } else {
    const id: I32 = pageId(target);
    if (id >= 0) decision.target = id;
  }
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
    out.wedgeSlot = "";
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
    const angle: I32 = st.stateCoreNavAngleBam16(bytes, len);
    if (screen == st.STATE_ABSENT || radius == st.STATE_ABSENT ||
        angle == st.STATE_ABSENT || screen < 0 || screen >= LK_NAV_PAGES.length)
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
      let best: I32 = 65536;
      let sector: I32 = 0;
      for (let i = 0; i < n; i++) {
        const d: I32 = bamDistance(angle, RING_ANGLES[screen][i]);
        if (d < best) {
          best = d;
          sector = i;
        }
      }
      out.sector = sector;
      out.action = 0;
      if (kind == HIT_SECTOR_HOLD) return out; /* a hold never navigates */
      linkTarget(RING_TARGETS[screen][sector], out);
      return out;
    }
    if (zone == ZONE_WEDGES) {
      const offset: I32 = SCREEN_WEDGE_OFFSETS[screen];
      const count: I32 = SCREEN_WEDGE_COUNTS[screen];
      for (let i = 0; i < count; i++) {
        const w = WEDGES[offset + i];
        if (bamDistance(angle, w.center) <= w.halfWidth) {
          out.sector = i;
          out.wedgeSlot = w.slot;
          out.kind = HIT_WEDGE;
          const name: string = w.tap;
          out.action = 0;
          for (let a = 0; a < ACTION_NAMES.length; a++) {
            if (ACTION_NAMES[a] == name) { out.action = a; break; }
          }
          linkTarget(w.tapLink, out);
          if (out.target < 0 && out.actionName.length == 0)
            out.actionName = name; /* a wedge's transport verb stays local */
          return out;
        }
      }
      return out;
    }
    return out; /* a swallowed medallion is a fact, not a navigation */
  }
}
