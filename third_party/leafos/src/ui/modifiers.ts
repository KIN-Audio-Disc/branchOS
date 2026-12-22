/* modifiers.ts — the modifier descriptors and their phase classification.
 *
 * A modifier is a fixed record { kind, a..e } attached to a ViewNode's bounded
 * chain (max 8). Three phases, in the order the framework applies them:
 *
 *   LAYOUT (0) — padding, frame, safeCircle, position, rotation, scale,
 *                clipCircle, preferredRing, layoutPriority, environment.
 *                Layout modifiers change the proposal/bounds seen by the
 *                content; environment scopes a subtree's defaults.
 *   PAINT  (1) — fill, stroke, opacity, dither, shadow, textStyle.
 *                Paint modifiers never move bounds.
 *   EVENT  (2) — onTap, onHold, onScroll, disabled, selected, focused,
 *                animation, onAppear, onDisappear. Event modifiers attach to
 *                the hit region or to a state flag; they never paint.
 *
 * MODIFIER_LIMIT is 8 per node. NodePool.addModifier returns
 * LAYOUT_MODIFIER_LIMIT (a named refusal) for the ninth and leaves the chain
 * untouched. Nothing here allocates: a Modifier object is written once while
 * the static view tree is built.
 */
import { I32 } from "../types";

export const MODIFIER_LIMIT: i32 = 8;
export const LAYOUT_MODIFIER_LIMIT: i32 = -11;
export const MOTION_SLOTS_MAX: i32 = 2;
export const LAYOUT_MOTION_SLOT_LIMIT: i32 = -12;

export const LAYOUT_PHASE: i32 = 0;
export const PAINT_PHASE: i32 = 1;
export const EVENT_PHASE: i32 = 2;

/* — the layout-phase descriptors — */
export const MOD_PADDING: i32 = 1;          /* a = inset, Q16 */
export const MOD_FRAME: i32 = 2;           /* a = w Q16 or UNSPECIFIED, b = h Q16 or UNSPECIFIED, c = align */
export const MOD_SAFE_CIRCLE: i32 = 3;     /* a = radius px, 0 = environment safeRadius */
export const MOD_POSITION: i32 = 4;        /* a = x Q16 centre, b = y Q16 centre */
export const MOD_ROTATION: i32 = 5;        /* a = angle BAM16 */
export const MOD_SCALE: i32 = 6;           /* a = scale Q16 */
export const MOD_CLIP_CIRCLE: i32 = 7;     /* a = radius px, 0 = environment radius */
export const MOD_PREFERRED_RING: i32 = 8;  /* a = inner px, b = outer px, c = labelRadius px */
export const MOD_LAYOUT_PRIORITY: i32 = 9; /* a = priority */
export const MOD_ENVIRONMENT: i32 = 10;    /* a = EnvKey, b = value; scopes a subtree */

/* — the paint-phase descriptors — */
export const MOD_FILL: i32 = 20;           /* a = packed RGBA */
export const MOD_STROKE: i32 = 21;         /* a = packed RGBA, b = weight */
export const MOD_OPACITY: i32 = 22;        /* a = 0..255 */
export const MOD_DITHER: i32 = 23;         /* a = 0 exact / 1 ordered */
export const MOD_SHADOW: i32 = 24;         /* a = enable, b = angle BAM16, c = distance Q8, d = blur Q8, e = opacity */
export const MOD_TEXT_STYLE: i32 = 25;     /* a = font, b = em, c = weight, d = align, e = tracking */

/* — the event/state-phase descriptors — */
export const MOD_ON_TAP: i32 = 30;         /* a = action id */
export const MOD_ON_HOLD: i32 = 31;        /* a = action id */
export const MOD_ON_SCROLL: i32 = 32;      /* a = action id */
export const MOD_DISABLED: i32 = 33;       /* a = 1/0 */
export const MOD_SELECTED: i32 = 34;       /* a = 1/0 */
export const MOD_FOCUSED: i32 = 35;        /* a = 1/0 */
export const MOD_ANIMATION: i32 = 36;      /* a = curve, b = ticks, c = motion slot (0 or 1) */
export const MOD_ON_APPEAR: i32 = 37;      /* a = action id */
export const MOD_ON_DISAPPEAR: i32 = 38;   /* a = action id */

/* One descriptor record. Stored inside ViewNode.mods; a field is written only
 * while the view tree is built, so a draw never mutates the chain. */
export class Modifier {
  kind: I32 = 0;
  a: I32 = 0;
  b: I32 = 0;
  c: I32 = 0;
  d: I32 = 0;
  e: I32 = 0;

  set(kind: I32, a: I32, b: I32, c: I32, d: I32, e: I32): void {
    this.kind = kind;
    this.a = a;
    this.b = b;
    this.c = c;
    this.d = d;
    this.e = e;
  }
}

/* The phase is a pure function of the descriptor kind, never a second table.
 * Unknown kinds are treated as EVENT so they cannot move geometry or ink. */
export function modifierPhase(kind: I32): I32 {
  if (kind >= MOD_PADDING && kind <= MOD_ENVIRONMENT) return LAYOUT_PHASE;
  if (kind >= MOD_FILL && kind <= MOD_TEXT_STYLE) return PAINT_PHASE;
  return EVENT_PHASE;
}

export function isLayoutModifier(kind: I32): bool {
  return modifierPhase(kind) == LAYOUT_PHASE;
}

export function isPaintModifier(kind: I32): bool {
  return modifierPhase(kind) == PAINT_PHASE;
}

export function isEventModifier(kind: I32): bool {
  return modifierPhase(kind) == EVENT_PHASE;
}

/* A modifier that changes the outer proposal/bounds chain. Environment and
 * priority scope/prefer but do not resize; the layout chain walks these. */
export function isSizingModifier(kind: I32): bool {
  return kind == MOD_PADDING || kind == MOD_FRAME || kind == MOD_SAFE_CIRCLE ||
         kind == MOD_POSITION || kind == MOD_CLIP_CIRCLE;
}
