/* env.ts — the one home for framework defaults, and the scoped overlay stack.
 *
 * Environment is a value of integer fields grouped exactly as the UI contract
 * states: theme tokens, circular panel metrics, typography, motion defaults,
 * component defaults and policy. `EnvironmentStack` starts with one base
 * frame; `.environment(key, value)` pushes a copy with that key changed and
 * `pop` restores the parent frame. A real view never allocates: the stack
 * has fixed capacity and its frames are built once at module init.
 *
 * Theme tokens are refreshed from the World's state_host words at the start
 * of every presentation pass (`syncEnvFromWorld`): the one base env is the
 * default every component reads unless a scoped `.environment` overrides a
 * key for one subtree. No page invents a second defaults table.
 */
import { World, TOKEN_TEXT, TOKEN_BASE, TOKEN_SELECTION } from "../world";
import { Colour } from "./../generated/sketch.generated";
import { I32, Slot } from "../types";

/* ── circular panel metrics (pin/design, one home) ─────────────────────── */
export const PANEL: I32 = 240;
export const CENTER_X: I32 = 120;
export const CENTER_Y: I32 = 120;
export const RADIUS: I32 = 120;
export const SAFE_RADIUS: I32 = 112;
export const HUB_RADIUS: I32 = 88;
export const RING_INNER: I32 = 104;
export const RING_OUTER: I32 = 116;
export const STROKE_WEIGHT: I32 = 8;
export const RADIUS_CORNER: I32 = 4;

/* ── environment keys ─────────────────────────────────────────────────── */
export const ENV_FG: I32 = 0;
export const ENV_BG: I32 = 1;
export const ENV_ACCENT: I32 = 2;
export const ENV_DITHER: I32 = 3;
export const ENV_PANEL: I32 = 4;
export const ENV_RADIUS: I32 = 5;
export const ENV_SAFE_RADIUS: I32 = 6;
export const ENV_HUB_RADIUS: I32 = 7;
export const ENV_RING_INNER: I32 = 8;
export const ENV_RING_OUTER: I32 = 9;
export const ENV_STROKE_WEIGHT: I32 = 10;
export const ENV_RADIUS_CORNER: I32 = 11;
export const ENV_FONT: I32 = 12;
export const ENV_EM: I32 = 13;
export const ENV_WEIGHT: I32 = 14;
export const ENV_ALIGN: I32 = 15;
export const ENV_TRACKING: I32 = 16;
export const ENV_SHADOW: I32 = 17;
export const ENV_MOTION_CURVE: I32 = 18;
export const ENV_MOTION_TICKS: I32 = 19;
export const ENV_MOTION_BOUNCE: I32 = 20;
export const ENV_RING_STYLE: I32 = 21;
export const ENV_ROW_STYLE: I32 = 22;
export const ENV_TILE_STYLE: I32 = 23;
export const ENV_PROGRESS_STYLE: I32 = 24;
export const ENV_DISABLED_ALPHA: I32 = 25;
export const ENV_DITHER_POLICY: I32 = 26;
export const ENV_LAYER_GATES: I32 = 27;
export const ENV_LABEL_RADIUS: I32 = 28;
export const ENV_BEZEL: I32 = 29;
export const ENV_SECTOR_COUNT: I32 = 30;
export const ENV_GRID_RINGS: I32 = 31;
export const ENV_KEY_COUNT: I32 = 32;

/* Component style vocabularies (the integer values stored in ENV_*_STYLE). */
export const RING_STYLE_FIXED: I32 = 0;
export const RING_STYLE_CAROUSEL: I32 = 1;
export const ROW_STYLE_BAND: I32 = 0;
export const ROW_STYLE_MARKER: I32 = 1;
export const TILE_STYLE_COVER: I32 = 0;
export const PROGRESS_STYLE_RING: I32 = 0;
export const DITHER_EXACT: I32 = 0;
export const DITHER_ORDERED: I32 = 1;

export const ENV_DEPTH_MAX: I32 = 6;

/* Packed RGBA word: r bits 0..7, g 8..15, b 16..23, a 24..31 (the state_host
 * ink order). One i32 is one environment value, so `.environment` stays a
 * single key/value pair. */
export function packRgba(r: I32, g: I32, b: I32, a: I32): I32 {
  return ((r & 0xff) | ((g & 0xff) << 8) | ((b & 0xff) << 16) | ((a & 0xff) << 24));
}
export function envR(v: I32): I32 { return v & 0xff; }
export function envG(v: I32): I32 { return (v >> 8) & 0xff; }
export function envB(v: I32): I32 { return (v >> 16) & 0xff; }
export function envA(v: I32): I32 { return (v >>> 24) & 0xff; }

export const WHITE: I32 = packRgba(255, 255, 255, 255);
export const BLACK: I32 = packRgba(0, 0, 0, 255);
export const BLUE: I32 = packRgba(0, 0, 255, 255);

export class Environment {
  /* theme tokens */
  fg: I32 = WHITE;
  bg: I32 = BLACK;
  accent: I32 = BLUE;
  dither: I32 = DITHER_EXACT;
  /* circular metrics */
  panel: I32 = PANEL;
  radius: I32 = RADIUS;
  safeRadius: I32 = SAFE_RADIUS;
  hubRadius: I32 = HUB_RADIUS;
  ringInner: I32 = RING_INNER;
  ringOuter: I32 = RING_OUTER;
  strokeWeight: I32 = STROKE_WEIGHT;
  radiusCorner: I32 = RADIUS_CORNER;
  /* typography */
  font: I32 = 1;
  em: I32 = 12;
  weight: I32 = 400;
  align: I32 = 0;
  tracking: I32 = 0;
  shadow: I32 = 0;
  /* motion defaults */
  motionCurve: I32 = 0;
  motionTicks: I32 = 30;
  motionBounce: I32 = 0;
  /* component defaults */
  ringStyle: I32 = RING_STYLE_FIXED;
  rowStyle: I32 = ROW_STYLE_BAND;
  tileStyle: I32 = TILE_STYLE_COVER;
  progressStyle: I32 = PROGRESS_STYLE_RING;
  disabledAlpha: I32 = 128;
  /* policy */
  ditherPolicy: I32 = DITHER_EXACT;
  layerGates: I32 = 0x0f;
  labelRadius: I32 = 90;
  bezel: I32 = 4;
  sectorCount: I32 = 6;
  gridRings: I32 = 0;

  reset(): void {
    this.fg = WHITE; this.bg = BLACK; this.accent = BLUE;
    this.dither = DITHER_EXACT;
    this.panel = PANEL; this.radius = RADIUS; this.safeRadius = SAFE_RADIUS;
    this.hubRadius = HUB_RADIUS; this.ringInner = RING_INNER;
    this.ringOuter = RING_OUTER; this.strokeWeight = STROKE_WEIGHT;
    this.radiusCorner = RADIUS_CORNER;
    this.font = 1; this.em = 12; this.weight = 400; this.align = 0;
    this.tracking = 0; this.shadow = 0;
    this.motionCurve = 0; this.motionTicks = 30; this.motionBounce = 0;
    this.ringStyle = RING_STYLE_FIXED; this.rowStyle = ROW_STYLE_BAND;
    this.tileStyle = TILE_STYLE_COVER; this.progressStyle = PROGRESS_STYLE_RING;
    this.disabledAlpha = 128;
    this.ditherPolicy = DITHER_EXACT;
    this.layerGates = 0x0f;
    this.labelRadius = 90;
    this.bezel = 4;
    this.sectorCount = 6;
    this.gridRings = 0;
  }

  copyFrom(src: Environment): void {
    this.fg = src.fg; this.bg = src.bg; this.accent = src.accent;
    this.dither = src.dither;
    this.panel = src.panel; this.radius = src.radius;
    this.safeRadius = src.safeRadius; this.hubRadius = src.hubRadius;
    this.ringInner = src.ringInner; this.ringOuter = src.ringOuter;
    this.strokeWeight = src.strokeWeight; this.radiusCorner = src.radiusCorner;
    this.font = src.font; this.em = src.em; this.weight = src.weight;
    this.align = src.align; this.tracking = src.tracking; this.shadow = src.shadow;
    this.motionCurve = src.motionCurve; this.motionTicks = src.motionTicks;
    this.motionBounce = src.motionBounce;
    this.ringStyle = src.ringStyle; this.rowStyle = src.rowStyle;
    this.tileStyle = src.tileStyle; this.progressStyle = src.progressStyle;
    this.disabledAlpha = src.disabledAlpha;
    this.ditherPolicy = src.ditherPolicy; this.layerGates = src.layerGates;
    this.labelRadius = src.labelRadius; this.bezel = src.bezel;
    this.sectorCount = src.sectorCount; this.gridRings = src.gridRings;
  }

  setKey(key: I32, value: I32): void {
    switch (key) {
      case ENV_FG: this.fg = value; break;
      case ENV_BG: this.bg = value; break;
      case ENV_ACCENT: this.accent = value; break;
      case ENV_DITHER: this.dither = value; break;
      case ENV_PANEL: this.panel = value; break;
      case ENV_RADIUS: this.radius = value; break;
      case ENV_SAFE_RADIUS: this.safeRadius = value; break;
      case ENV_HUB_RADIUS: this.hubRadius = value; break;
      case ENV_RING_INNER: this.ringInner = value; break;
      case ENV_RING_OUTER: this.ringOuter = value; break;
      case ENV_STROKE_WEIGHT: this.strokeWeight = value; break;
      case ENV_RADIUS_CORNER: this.radiusCorner = value; break;
      case ENV_FONT: this.font = value; break;
      case ENV_EM: this.em = value; break;
      case ENV_WEIGHT: this.weight = value; break;
      case ENV_ALIGN: this.align = value; break;
      case ENV_TRACKING: this.tracking = value; break;
      case ENV_SHADOW: this.shadow = value; break;
      case ENV_MOTION_CURVE: this.motionCurve = value; break;
      case ENV_MOTION_TICKS: this.motionTicks = value; break;
      case ENV_MOTION_BOUNCE: this.motionBounce = value; break;
      case ENV_RING_STYLE: this.ringStyle = value; break;
      case ENV_ROW_STYLE: this.rowStyle = value; break;
      case ENV_TILE_STYLE: this.tileStyle = value; break;
      case ENV_PROGRESS_STYLE: this.progressStyle = value; break;
      case ENV_DISABLED_ALPHA: this.disabledAlpha = value; break;
      case ENV_DITHER_POLICY: this.ditherPolicy = value; break;
      case ENV_LAYER_GATES: this.layerGates = value; break;
      case ENV_LABEL_RADIUS: this.labelRadius = value; break;
      case ENV_BEZEL: this.bezel = value; break;
      case ENV_SECTOR_COUNT: this.sectorCount = value; break;
      case ENV_GRID_RINGS: this.gridRings = value; break;
      default: break;
    }
  }

  getKey(key: I32): I32 {
    switch (key) {
      case ENV_FG: return this.fg;
      case ENV_BG: return this.bg;
      case ENV_ACCENT: return this.accent;
      case ENV_DITHER: return this.dither;
      case ENV_PANEL: return this.panel;
      case ENV_RADIUS: return this.radius;
      case ENV_SAFE_RADIUS: return this.safeRadius;
      case ENV_HUB_RADIUS: return this.hubRadius;
      case ENV_RING_INNER: return this.ringInner;
      case ENV_RING_OUTER: return this.ringOuter;
      case ENV_STROKE_WEIGHT: return this.strokeWeight;
      case ENV_RADIUS_CORNER: return this.radiusCorner;
      case ENV_FONT: return this.font;
      case ENV_EM: return this.em;
      case ENV_WEIGHT: return this.weight;
      case ENV_ALIGN: return this.align;
      case ENV_TRACKING: return this.tracking;
      case ENV_SHADOW: return this.shadow;
      case ENV_MOTION_CURVE: return this.motionCurve;
      case ENV_MOTION_TICKS: return this.motionTicks;
      case ENV_MOTION_BOUNCE: return this.motionBounce;
      case ENV_RING_STYLE: return this.ringStyle;
      case ENV_ROW_STYLE: return this.rowStyle;
      case ENV_TILE_STYLE: return this.tileStyle;
      case ENV_PROGRESS_STYLE: return this.progressStyle;
      case ENV_DISABLED_ALPHA: return this.disabledAlpha;
      case ENV_DITHER_POLICY: return this.ditherPolicy;
      case ENV_LAYER_GATES: return this.layerGates;
      case ENV_LABEL_RADIUS: return this.labelRadius;
      case ENV_BEZEL: return this.bezel;
      case ENV_SECTOR_COUNT: return this.sectorCount;
      case ENV_GRID_RINGS: return this.gridRings;
      default: return 0;
    }
  }
}

/* The scoped overlay stack. Index 0 is the base/default frame; every push
 * copies the top frame and every pop restores it. No frame allocates after
 * module init. */
export class EnvironmentStack {
  readonly frames: StaticArray<Environment>;
  depth: I32 = 0;

  constructor() {
    this.frames = new StaticArray<Environment>(ENV_DEPTH_MAX + 1);
    for (let i = 0; i <= ENV_DEPTH_MAX; i++) this.frames[i] = new Environment();
    this.frames[0].reset();
  }

  base(): Environment { return this.frames[0]; }
  current(): Environment { return this.frames[this.depth]; }

  push(): bool {
    if (this.depth >= ENV_DEPTH_MAX) return false;
    const next = this.frames[this.depth + 1];
    next.copyFrom(this.frames[this.depth]);
    this.depth += 1;
    return true;
  }

  pop(): bool {
    if (this.depth <= 0) return false;
    this.depth -= 1;
    return true;
  }

  pushKey(key: I32, value: I32): bool {
    if (!this.push()) return false;
    this.frames[this.depth].setKey(key, value);
    return true;
  }

  /** Restore the default base and empty the stack (tests / frame boundaries). */
  reset(): void {
    this.depth = 0;
    this.frames[0].reset();
  }

  /** Refresh only the theme tokens on the base frame from World's state_host
   * view. Scoped frames are pushed from it during the walk, so an override
   * inside a subtree never leaks back into the base. */
  syncWorld(world: World): void {
    const base = this.frames[0];
    const fg = world.fg;
    base.fg = packRgba(fg.r, fg.g, fg.b, fg.a);
    const bg = world.bg;
    base.bg = packRgba(bg.r, bg.g, bg.b, bg.a);
    const ac = world.accent;
    base.accent = packRgba(ac.r, ac.g, ac.b, ac.a);
    /* state_host has no dither word; the default is exact and a view opts
     * into ordered dithering with .environment(ENV_DITHER, 1). */
    base.ditherPolicy = base.dither;
  }
}

export const ENV: EnvironmentStack = new EnvironmentStack();

export function envCurrent(): Environment { return ENV.current(); }
export function envBase(): Environment { return ENV.base(); }
export function envDepth(): I32 { return ENV.depth; }
export function envPushKey(key: I32, value: I32): bool { return ENV.pushKey(key, value); }
export function envPop(): bool { return ENV.pop(); }
export function syncEnvFromWorld(world: World): void { ENV.syncWorld(world); }

/* Named token lookup for a World ink slot, packed the same way as ENV_*. */
export function worldTokenPacked(world: World, slot: Slot): I32 {
  const c: Colour = world.ink(slot);
  return packRgba(c.r, c.g, c.b, c.a);
}

/* ── circular geometry helpers shared by layout, hit and components ────── */

/* Largest centred square side inside a circle of radius r, in pixels. The
 * integer approximation of r*sqrt(2) uses Q16 sqrt2 = 92682 shifted down. */
export function safeSquareSide(radius: I32): I32 {
  if (radius <= 0) return 0;
  return (radius * 92682) >> 16;
}
export function safeSquareSideQ16(radius: I32): I32 {
  return safeSquareSide(radius) << 16;
}
export function safeSquareOriginX(radius: I32): I32 {
  return CENTER_X - (safeSquareSide(radius) >> 1);
}
export function safeSquareOriginY(radius: I32): I32 {
  return CENTER_Y - (safeSquareSide(radius) >> 1);
}

export function circleContainsAtPx(x: I32, y: I32, cx: I32, cy: I32, r: I32): bool {
  const dx: i64 = <i64>x - <i64>cx;
  const dy: i64 = <i64>y - <i64>cy;
  const rr: i64 = <i64>r;
  return dx * dx + dy * dy <= rr * rr;
}

export function circleContainsQ16(xQ16: I32, yQ16: I32, cxQ16: I32,
                                 cyQ16: I32, rQ16: I32): bool {
  const dx: i64 = <i64>xQ16 - <i64>cxQ16;
  const dy: i64 = <i64>yQ16 - <i64>cyQ16;
  const r: i64 = <i64>rQ16;
  return dx * dx + dy * dy <= r * r;
}
