/* layout.ts — the Layout protocol and the circular built-in layouts.
 *
 * Protocol (SwiftUI shape, integer Q16.16):
 *   sizeThatFits(proposal, subviews, cache) -> Size
 *   placeSubviews(bounds, proposal, subviews, cache)
 * ProposedViewSize fields are Q16.16 or UNSPECIFIED (-1) / MAX (0x7fffffff);
 * safeRadius wraps a circular proposal (0 = rectangular). A layout never
 * allocates: the cache owns fixed scratch Size/Rect/ProposedViewSize records,
 * a recursive layout uses one slot per depth and releases it on return.
 *
 * Built-ins: VStack, HStack, ZStack, SafeCircle, Ring, Radial, List, Grid,
 * AlongArc. Every geometry result is integer; a refusal is a named code set
 * on LayoutCache.refusal (never a silent clip).
 */
import { I32, U8, deg, Angle, BAM16 } from "../types";
import { Q16_ONE, bamSinQ16, bamCosQ16 } from "../generated/pins.generated";
import {
  ViewNode, NodePool, NO_NODE,
  NF_NO_PAINT, NF_HIT_ONLY, NF_RING_ARCS, NF_DISABLED, NF_SELECTED, NF_FOCUSED,
  TAG_PAGE_WASH, TAG_RING, TAG_RING_SECTOR, TAG_RING_HIT, TAG_HUB,
  TAG_MEDALLION, TAG_HUB_LABEL, TAG_BEZEL, TAG_LIST, TAG_ROW, TAG_GRID,
  TAG_TILE, TAG_TEXT, TAG_LABEL, TAG_COVER, TAG_PROGRESS_RING, TAG_TOGGLE,
  TAG_SLIDER, TAG_STEPPER, TAG_DIVIDER, TAG_SPACER, TAG_PAGE_CLEAR, TAG_CUSTOM
} from "./node";
import {
  Environment, EnvironmentStack, ENV,
  CENTER_X, CENTER_Y, PANEL, RADIUS, SAFE_RADIUS,
  safeSquareSide, safeSquareSideQ16, circleContainsQ16,
  ENV_SAFE_RADIUS, ENV_RING_INNER, ENV_RING_OUTER, ENV_LABEL_RADIUS, RING_STYLE_CAROUSEL
} from "./env";
import {
  Modifier, MOD_PADDING, MOD_FRAME, MOD_SAFE_CIRCLE, MOD_POSITION,
  MOD_ROTATION, MOD_SCALE, MOD_CLIP_CIRCLE, MOD_PREFERRED_RING,
  MOD_LAYOUT_PRIORITY, MOD_ENVIRONMENT, MOD_DISABLED, MOD_SELECTED, MOD_FOCUSED,
  modifierPhase, LAYOUT_PHASE
} from "./modifiers";
import {
  hitClear, hitRow, hitTile, hitRingSector, writeDefaultHit,
  HIT_NONE, HIT_RING_SECTOR, HIT_RECT
} from "./hit";
import {
  PolarProposal, PolarSize, PolarRegion, PolarPoint, PolarCell, Box,
  REGION_DISC, REGION_ANNULUS, REGION_SECTOR, REGION_CELL, REGION_BOX,
  isPolarRegionKind, polarToXYInto, chord, regionToBox, regionToBoxInto,
  regionContains, angleNormalize, pointInBox,
  PolarGridSpec, PolarGridRing, polarGridById, BAM_TURN
} from "./polar";
import { LAYER_PAGE, LAYER_RING, LAYER_TEXT, LAYER_INDICATOR,
         LAYER_BACKGROUND } from "../layers";

/* ── protocol value types ─────────────────────────────────────────────── */

export const UNSPECIFIED: I32 = -1;
export const MAX_SIZE: I32 = 0x7fffffff;

export const LAYOUT_OK: I32 = 0;
export const LAYOUT_OUTSIDE_CIRCLE: I32 = -2;
export const LAYOUT_ARC_TOO_WIDE: I32 = -3;
export const LAYOUT_ENV_DEPTH: I32 = -4;
export const LAYOUT_STACK_OVERFLOW: I32 = -5;

export const ALIGN_LEADING: I32 = 0;
export const ALIGN_CENTER: I32 = 1;
export const ALIGN_TRAILING: I32 = 2;

export const LAYOUT_NONE: U8 = 0;
export const LAYOUT_VSTACK: U8 = 1;
export const LAYOUT_HSTACK: U8 = 2;
export const LAYOUT_ZSTACK: U8 = 3;
export const LAYOUT_SAFECIRCLE: U8 = 4;
export const LAYOUT_RING: U8 = 5;
export const LAYOUT_RADIAL: U8 = 6;
export const LAYOUT_LIST: U8 = 7;
export const LAYOUT_GRID: U8 = 8;
export const LAYOUT_ALONG_ARC: U8 = 9;
/* Polar-native layouts (§10). Rect layouts (1..9) remain for boxes inside
 * SafeCircle; ids >= LAYOUT_POLAR_BASE speak PolarRegion/PolarProposal. */
export const LAYOUT_POLARGRID: U8 = 10;
export const LAYOUT_POLAR_RING: U8 = 11;
export const LAYOUT_POLAR_RADIAL: U8 = 12;
export const LAYOUT_POLAR_SECTOR: U8 = 13;
export const LAYOUT_ARCLIST: U8 = 14;
export const LAYOUT_POLAR_ALONGARC: U8 = 15;
export const LAYOUT_POLAR_BASE: U8 = 10;
export function isPolarLayoutId(id: U8): bool { return id >= LAYOUT_POLAR_BASE; }

/* List layout mode words (node.p0 on the List container). */
export const LIST_MODE_PLAYLIST: I32 = 0;
export const LIST_MODE_HISTORY: I32 = 1;
export const LIST_MODE_SETTINGS: I32 = 2;

export class ProposedViewSize {
  width: I32 = UNSPECIFIED;
  height: I32 = UNSPECIFIED;
  safeRadius: I32 = 0;

  constructor(width: I32 = UNSPECIFIED, height: I32 = UNSPECIFIED, safeRadius: I32 = 0) {
    this.width = width;
    this.height = height;
    this.safeRadius = safeRadius;
  }

  set(width: I32, height: I32, safeRadius: I32): void {
    this.width = width;
    this.height = height;
    this.safeRadius = safeRadius;
  }

  static unspecified(safeRadius: I32 = 0): ProposedViewSize {
    return new ProposedViewSize(UNSPECIFIED, UNSPECIFIED, safeRadius);
  }
  static exact(width: I32, height: I32, safeRadius: I32 = 0): ProposedViewSize {
    return new ProposedViewSize(width, height, safeRadius);
  }
  static max(safeRadius: I32 = 0): ProposedViewSize {
    return new ProposedViewSize(MAX_SIZE, MAX_SIZE, safeRadius);
  }
}

export class Size {
  width: I32 = 0;
  height: I32 = 0;
  constructor(width: I32 = 0, height: I32 = 0) {
    this.width = width;
    this.height = height;
  }
}

export class Rect {
  x: I32 = 0;
  y: I32 = 0;
  w: I32 = 0;
  h: I32 = 0;
  constructor(x: I32 = 0, y: I32 = 0, w: I32 = 0, h: I32 = 0) {
    this.x = x; this.y = y; this.w = w; this.h = h;
  }
  set(x: I32, y: I32, w: I32, h: I32): void {
    this.x = x; this.y = y; this.w = w; this.h = h;
  }
  xPx(): I32 { return this.x >> 16; }
  yPx(): I32 { return this.y >> 16; }
  wPx(): I32 { return this.w >> 16; }
  hPx(): I32 { return this.h >> 16; }
}

/* ── Layout protocol ─────────────────────────────────────────────────── */

export interface Layout {
  sizeThatFits(proposal: ProposedViewSize, subviews: LayoutSubviews,
               cache: LayoutCache): Size;
  placeSubviews(bounds: Rect, proposal: ProposedViewSize,
                subviews: LayoutSubviews, cache: LayoutCache): void;
}

const EMPTY_POOL: NodePool = new NodePool(1);

/* One child subview proxy. It is rebound by LayoutSubviews.subview(i) and
 * never allocated after the static view build. */
export class LayoutSubview {
  pool: NodePool = EMPTY_POOL;
  nodeId: i16 = NO_NODE;
  env: EnvironmentStack = ENV;
  cache: LayoutCache | null = null;

  bind(pool: NodePool, nodeId: i16, env: EnvironmentStack, cache: LayoutCache): void {
    this.pool = pool;
    this.nodeId = nodeId;
    this.env = env;
    this.cache = cache;
  }
  node(): ViewNode { return this.pool.nodeAt(this.nodeId); }
  sizeThatFits(proposal: ProposedViewSize): Size {
    return measureNode(this.pool, this.nodeId, proposal, this.env, this.cache!);
  }
  place(at: Rect, proposal: ProposedViewSize): void {
    placeNode(this.pool, this.nodeId, at, proposal, this.env, this.cache!);
  }
  layoutValue(key: I32): I32 {
    return layoutValueOf(this.node(), key);
  }
}

/* Per-node layout values: mirrored from the component parameters and the
 * layout modifiers so a custom Layout can ask for the same override the
 * component reads. */
export function layoutValueOf(n: ViewNode, key: I32): I32 {
  switch (key) {
    case 0: return n.p0;
    case 1: return n.p1;
    case 2: return n.p2;
    case 3: return n.p3;
    case 4: return n.p4;
    case 5: return n.p5;
    case 6: return n.p6;
    case 7: return n.p7;
    default: return 0;
  }
}

export class LayoutSubviews {
  pool: NodePool = EMPTY_POOL;
  parentId: i16 = NO_NODE;
  env: EnvironmentStack = ENV;
  cache: LayoutCache | null = null;
  private proxy: LayoutSubview = new LayoutSubview();

  bind(pool: NodePool, parentId: i16, env: EnvironmentStack, cache: LayoutCache): void {
    this.pool = pool;
    this.parentId = parentId;
    this.env = env;
    this.cache = cache;
  }
  parent(): ViewNode { return this.pool.nodeAt(this.parentId); }
  count(): I32 {
    if (this.parentId < 0) return 0;
    return <i32>this.pool.nodeAt(this.parentId).childCount;
  }
  childId(index: I32): i16 {
    let at: i16 = this.pool.nodeAt(this.parentId).firstChild;
    let i = 0;
    while (at != NO_NODE && i < index) {
      at = this.pool.nodeAt(at).nextSibling;
      i += 1;
    }
    return at;
  }
  subview(index: I32): LayoutSubview {
    this.proxy.bind(this.pool, this.childId(index), this.env, this.cache!);
    return this.proxy;
  }
  layoutValue(index: I32, key: I32): I32 {
    const id = this.childId(index);
    if (id == NO_NODE) return 0;
    return layoutValueOf(this.pool.nodeAt(id), key);
  }
  sizeOf(index: I32, proposal: ProposedViewSize): Size {
    return this.subview(index).sizeThatFits(proposal);
  }
  placeOf(index: I32, at: Rect, proposal: ProposedViewSize): void {
    this.subview(index).place(at, proposal);
  }
  /* Polar protocol views (same child list; region/rank proposals instead of
   * Q16 rects). */
  polarSizeOf(index: I32, proposal: PolarProposal): PolarSize {
    return measurePolarNode(this.pool, this.childId(index), proposal,
                            this.env, this.cache!);
  }
  placePolar(index: I32, region: PolarRegion, proposal: PolarProposal): void {
    placePolarNode(this.pool, this.childId(index), region, proposal,
                   this.env, this.cache!);
  }
}

const CACHE_STACK: I32 = 8;
const CACHE_GROUPS: I32 = 4;
const CACHE_POLAR: I32 = 6;

export class LayoutCache {
  readonly sizes: StaticArray<Size>;
  readonly rects: StaticArray<Rect>;
  readonly proposals: StaticArray<ProposedViewSize>;
  readonly groups: StaticArray<LayoutSubviews>;
  readonly polarRegions: StaticArray<PolarRegion>;
  readonly polarSizes: StaticArray<PolarSize>;
  sizeDepth: I32 = 0;
  rectDepth: I32 = 0;
  proposalDepth: I32 = 0;
  groupDepth: I32 = 0;
  polarRegionDepth: I32 = 0;
  polarSizeDepth: I32 = 0;

  /* state generation the cached layout was computed for; 0 = no cache */
  epoch: u32 = 0;
  hasLayout: bool = false;
  refusal: I32 = LAYOUT_OK;

  constructor() {
    this.sizes = new StaticArray<Size>(CACHE_STACK);
    this.rects = new StaticArray<Rect>(CACHE_STACK);
    this.proposals = new StaticArray<ProposedViewSize>(CACHE_STACK);
    this.groups = new StaticArray<LayoutSubviews>(CACHE_GROUPS);
    this.polarRegions = new StaticArray<PolarRegion>(CACHE_POLAR);
    this.polarSizes = new StaticArray<PolarSize>(CACHE_POLAR);
    for (let i = 0; i < CACHE_STACK; i++) {
      this.sizes[i] = new Size();
      this.rects[i] = new Rect();
      this.proposals[i] = new ProposedViewSize();
    }
    for (let i = 0; i < CACHE_GROUPS; i++) this.groups[i] = new LayoutSubviews();
    for (let i = 0; i < CACHE_POLAR; i++) {
      this.polarRegions[i] = new PolarRegion();
      this.polarSizes[i] = new PolarSize();
    }
  }

  reset(): void {
    this.sizeDepth = 0;
    this.rectDepth = 0;
    this.proposalDepth = 0;
    this.groupDepth = 0;
    this.polarRegionDepth = 0;
    this.polarSizeDepth = 0;
    this.refusal = LAYOUT_OK;
  }
  invalidate(): void {
    this.hasLayout = false;
    this.epoch = 0;
  }

  acquireSize(): Size {
    const i = this.sizeDepth < CACHE_STACK ? this.sizeDepth : CACHE_STACK - 1;
    if (this.sizeDepth < CACHE_STACK) this.sizeDepth += 1;
    else this.refusal = LAYOUT_STACK_OVERFLOW;
    return this.sizes[i];
  }
  releaseSize(): void { if (this.sizeDepth > 0) this.sizeDepth -= 1; }

  acquireRect(): Rect {
    const i = this.rectDepth < CACHE_STACK ? this.rectDepth : CACHE_STACK - 1;
    if (this.rectDepth < CACHE_STACK) this.rectDepth += 1;
    else this.refusal = LAYOUT_STACK_OVERFLOW;
    return this.rects[i];
  }
  releaseRect(): void { if (this.rectDepth > 0) this.rectDepth -= 1; }

  acquireProposal(width: I32, height: I32, safeRadius: I32): ProposedViewSize {
    const i = this.proposalDepth < CACHE_STACK ? this.proposalDepth : CACHE_STACK - 1;
    if (this.proposalDepth < CACHE_STACK) this.proposalDepth += 1;
    else this.refusal = LAYOUT_STACK_OVERFLOW;
    const p = this.proposals[i];
    p.width = width; p.height = height; p.safeRadius = safeRadius;
    return p;
  }
  releaseProposal(): void { if (this.proposalDepth > 0) this.proposalDepth -= 1; }

  acquireSubviews(pool: NodePool, parentId: i16, env: EnvironmentStack): LayoutSubviews {
    const i = this.groupDepth < CACHE_GROUPS ? this.groupDepth : CACHE_GROUPS - 1;
    if (this.groupDepth < CACHE_GROUPS) this.groupDepth += 1;
    else this.refusal = LAYOUT_STACK_OVERFLOW;
    const g = this.groups[i];
    g.bind(pool, parentId, env, this);
    return g;
  }
  releaseSubviews(): void { if (this.groupDepth > 0) this.groupDepth -= 1; }

  acquirePolarRegion(): PolarRegion {
    const i = this.polarRegionDepth < CACHE_POLAR ? this.polarRegionDepth : CACHE_POLAR - 1;
    if (this.polarRegionDepth < CACHE_POLAR) this.polarRegionDepth += 1;
    else this.refusal = LAYOUT_STACK_OVERFLOW;
    return this.polarRegions[i];
  }
  releasePolarRegion(): void { if (this.polarRegionDepth > 0) this.polarRegionDepth -= 1; }

  acquirePolarSize(): PolarSize {
    const i = this.polarSizeDepth < CACHE_POLAR ? this.polarSizeDepth : CACHE_POLAR - 1;
    if (this.polarSizeDepth < CACHE_POLAR) this.polarSizeDepth += 1;
    else this.refusal = LAYOUT_STACK_OVERFLOW;
    return this.polarSizes[i];
  }
  releasePolarSize(): void { if (this.polarSizeDepth > 0) this.polarSizeDepth -= 1; }

  fail(code: I32): void { if (this.refusal == LAYOUT_OK) this.refusal = code; }
}

/* ── shared helpers ──────────────────────────────────────────────────── */

function maxI(a: I32, b: I32): I32 { return a > b ? a : b; }
function minI(a: I32, b: I32): I32 { return a < b ? a : b; }

function innerProposal(cache: LayoutCache, proposal: ProposedViewSize,
                       dw: I32, dh: I32): ProposedViewSize {
  let w = proposal.width;
  let h = proposal.height;
  if (w != UNSPECIFIED && w != MAX_SIZE) w = maxI(0, w - dw);
  if (h != UNSPECIFIED && h != MAX_SIZE) h = maxI(0, h - dh);
  return cache.acquireProposal(w, h, proposal.safeRadius);
}

function pushNodeEnv(n: ViewNode, env: EnvironmentStack, cache: LayoutCache): I32 {
  /* event/state modifiers fold into node flags on every pass */
  let fl = n.flags & ~(NF_DISABLED | NF_SELECTED | NF_FOCUSED);
  let pushed = 0;
  for (let i = 0; i < <i32>n.modCount; i++) {
    const m = n.mods[i];
    if (m.kind == MOD_ENVIRONMENT) {
      if (env.pushKey(m.a, m.b)) pushed += 1;
      else cache.fail(LAYOUT_ENV_DEPTH);
    } else if (m.kind == MOD_DISABLED) {
      if (m.a != 0) fl |= NF_DISABLED;
    } else if (m.kind == MOD_SELECTED) {
      if (m.a != 0) fl |= NF_SELECTED;
    } else if (m.kind == MOD_FOCUSED) {
      if (m.a != 0) fl |= NF_FOCUSED;
    } else if (m.kind == MOD_PREFERRED_RING) {
      /* .preferredRing(inner, outer, labelRadius) scopes the ring keys for
       * its subtree: one frame, three keys, popped on exit. */
      if (env.push()) {
        const e = env.current();
        e.setKey(ENV_RING_INNER, m.a);
        e.setKey(ENV_RING_OUTER, m.b);
        e.setKey(ENV_LABEL_RADIUS, m.c);
        pushed += 1;
      } else {
        cache.fail(LAYOUT_ENV_DEPTH);
      }
    }
  }
  n.flags = fl;
  return pushed;
}

function popNodeEnv(env: EnvironmentStack, pushed: I32): void {
  let n = pushed;
  while (n > 0) { env.pop(); n -= 1; }
}

/* ── measure ─────────────────────────────────────────────────────────── */

export function measureNode(pool: NodePool, nodeId: i16,
                            proposal: ProposedViewSize,
                            env: EnvironmentStack,
                            cache: LayoutCache): Size {
  const out = cache.acquireSize();
  const n = pool.nodeAt(nodeId);
  const pushed = pushNodeEnv(n, env, cache);
  measureChain(pool, nodeId, <i32>n.modCount - 1, proposal, env, cache, out);
  popNodeEnv(env, pushed);
  cache.releaseSize();
  return out;
}

function measureChain(pool: NodePool, nodeId: i16, idx: I32,
                      proposal: ProposedViewSize, env: EnvironmentStack,
                      cache: LayoutCache, out: Size): void {
  const n = pool.nodeAt(nodeId);
  if (idx < 0) {
    measureContent(pool, nodeId, proposal, env, cache, out);
    return;
  }
  const m = n.mods[idx];
  switch (m.kind) {
    case MOD_PADDING: {
      const inset = m.a;
      const p = innerProposal(cache, proposal, inset * 2, inset * 2);
      const inner = cache.acquireSize();
      measureChain(pool, nodeId, idx - 1, p, env, cache, inner);
      cache.releaseProposal();
      out.width = inner.width + inset * 2;
      out.height = inner.height + inset * 2;
      cache.releaseSize();
      return;
    }
    case MOD_FRAME: {
      const fw = m.a;
      const fh = m.b;
      const w = fw >= 0 ? fw : proposal.width;
      const h = fh >= 0 ? fh : proposal.height;
      const p = cache.acquireProposal(w, h, proposal.safeRadius);
      const inner = cache.acquireSize();
      measureChain(pool, nodeId, idx - 1, p, env, cache, inner);
      cache.releaseProposal();
      out.width = fw >= 0 ? fw : inner.width;
      out.height = fh >= 0 ? fh : inner.height;
      cache.releaseSize();
      return;
    }
    case MOD_SAFE_CIRCLE: {
      const radius = m.a > 0 ? m.a
        : (proposal.safeRadius > 0 ? proposal.safeRadius : env.current().safeRadius);
      const allowed = safeSquareSideQ16(radius);
      measureChain(pool, nodeId, idx - 1, proposal, env, cache, out);
      if (out.width > allowed || out.height > allowed)
        cache.fail(LAYOUT_OUTSIDE_CIRCLE);
      return;
    }
    case MOD_CLIP_CIRCLE: {
      measureChain(pool, nodeId, idx - 1, proposal, env, cache, out);
      return;
    }
    default: {
      measureChain(pool, nodeId, idx - 1, proposal, env, cache, out);
      return;
    }
  }
}

function measureContent(pool: NodePool, nodeId: i16,
                        proposal: ProposedViewSize, env: EnvironmentStack,
                        cache: LayoutCache, out: Size): void {
  const n = pool.nodeAt(nodeId);
  if (n.layoutId != LAYOUT_NONE) {
    const layout = layoutFor(n.layoutId);
    const sub = cache.acquireSubviews(pool, nodeId, env);
    const s = layout.sizeThatFits(proposal, sub, cache);
    out.width = s.width;
    out.height = s.height;
    cache.releaseSubviews();
    return;
  }
  let w = n.iw;
  let h = n.ih;
  if (w <= 0) {
    if (proposal.width == MAX_SIZE) w = env.current().panel << 16;
    else if (proposal.width > 0) w = proposal.width;
    else w = 0;
  }
  if (h <= 0) {
    if (proposal.height == MAX_SIZE) h = env.current().panel << 16;
    else if (proposal.height > 0) h = proposal.height;
    else h = 0;
  }
  out.width = w;
  out.height = h;
}

/* ── place ───────────────────────────────────────────────────────────── */

export function placeNode(pool: NodePool, nodeId: i16, bounds: Rect,
                          proposal: ProposedViewSize, env: EnvironmentStack,
                          cache: LayoutCache): void {
  const n = pool.nodeAt(nodeId);
  n.bx = bounds.x; n.by = bounds.y; n.bw = bounds.w; n.bh = bounds.h;
  const pushed = pushNodeEnv(n, env, cache);
  placeChain(pool, nodeId, <i32>n.modCount - 1, bounds, proposal, env, cache);
  popNodeEnv(env, pushed);
}

function placeChain(pool: NodePool, nodeId: i16, idx: I32, rect: Rect,
                    proposal: ProposedViewSize, env: EnvironmentStack,
                    cache: LayoutCache): void {
  const n = pool.nodeAt(nodeId);
  if (idx < 0) {
    placeContent(pool, nodeId, rect, proposal, env, cache);
    return;
  }
  const m = n.mods[idx];
  switch (m.kind) {
    case MOD_PADDING: {
      const inset = m.a;
      const r = cache.acquireRect();
      r.set(rect.x + inset, rect.y + inset,
            maxI(0, rect.w - inset * 2), maxI(0, rect.h - inset * 2));
      const p = innerProposal(cache, proposal, inset * 2, inset * 2);
      placeChain(pool, nodeId, idx - 1, r, p, env, cache);
      cache.releaseProposal();
      cache.releaseRect();
      return;
    }
    case MOD_FRAME: {
      const fw = m.a;
      const fh = m.b;
      const w = fw >= 0 ? fw : proposal.width;
      const h = fh >= 0 ? fh : proposal.height;
      const p = cache.acquireProposal(w, h, proposal.safeRadius);
      const inner = cache.acquireSize();
      measureChain(pool, nodeId, idx - 1, p, env, cache, inner);
      const align = m.c;
      const hAlign = align & 3;
      const vAlign = (align >> 2) & 3;
      let cw = inner.width;
      let ch = inner.height;
      if (cw > rect.w) cw = rect.w;
      if (ch > rect.h) ch = rect.h;
      let ax = rect.x;
      let ay = rect.y;
      if (hAlign == ALIGN_CENTER) ax = rect.x + ((rect.w - cw) >> 1);
      else if (hAlign == ALIGN_TRAILING) ax = rect.x + rect.w - cw;
      if (vAlign == ALIGN_CENTER) ay = rect.y + ((rect.h - ch) >> 1);
      else if (vAlign == ALIGN_TRAILING) ay = rect.y + rect.h - ch;
      const r = cache.acquireRect();
      r.set(ax, ay, cw, ch);
      placeChain(pool, nodeId, idx - 1, r, p, env, cache);
      cache.releaseRect();
      cache.releaseSize();
      cache.releaseProposal();
      return;
    }
    case MOD_POSITION: {
      const r = cache.acquireRect();
      r.set(m.a - (rect.w >> 1), m.b - (rect.h >> 1), rect.w, rect.h);
      placeChain(pool, nodeId, idx - 1, r, proposal, env, cache);
      cache.releaseRect();
      return;
    }
    case MOD_SAFE_CIRCLE: {
      const radius = m.a > 0 ? m.a
        : (proposal.safeRadius > 0 ? proposal.safeRadius : env.current().safeRadius);
      const rQ16: I32 = radius << 16;
      const cx: I32 = CENTER_X << 16;
      const cy: I32 = CENTER_Y << 16;
      if (!circleContainsQ16(rect.x, rect.y, cx, cy, rQ16) ||
          !circleContainsQ16(rect.x + rect.w, rect.y, cx, cy, rQ16) ||
          !circleContainsQ16(rect.x, rect.y + rect.h, cx, cy, rQ16) ||
          !circleContainsQ16(rect.x + rect.w, rect.y + rect.h, cx, cy, rQ16))
        cache.fail(LAYOUT_OUTSIDE_CIRCLE);
      placeChain(pool, nodeId, idx - 1, rect, proposal, env, cache);
      return;
    }
    case MOD_CLIP_CIRCLE: {
      const radius = m.a > 0 ? m.a : env.current().radius;
      const rQ16: I32 = radius << 16;
      const cx: I32 = CENTER_X << 16;
      const cy: I32 = CENTER_Y << 16;
      if (!circleContainsQ16(rect.x, rect.y, cx, cy, rQ16) ||
          !circleContainsQ16(rect.x + rect.w, rect.y, cx, cy, rQ16) ||
          !circleContainsQ16(rect.x, rect.y + rect.h, cx, cy, rQ16) ||
          !circleContainsQ16(rect.x + rect.w, rect.y + rect.h, cx, cy, rQ16))
        cache.fail(LAYOUT_OUTSIDE_CIRCLE);
      placeChain(pool, nodeId, idx - 1, rect, proposal, env, cache);
      return;
    }
    default: {
      placeChain(pool, nodeId, idx - 1, rect, proposal, env, cache);
      return;
    }
  }
}

function placeContent(pool: NodePool, nodeId: i16, rect: Rect,
                      proposal: ProposedViewSize, env: EnvironmentStack,
                      cache: LayoutCache): void {
  const n = pool.nodeAt(nodeId);
  n.bx = rect.x; n.by = rect.y; n.bw = rect.w; n.bh = rect.h;
  if (n.layoutId != LAYOUT_NONE) {
    const layout = layoutFor(n.layoutId);
    const sub = cache.acquireSubviews(pool, nodeId, env);
    layout.placeSubviews(rect, proposal, sub, cache);
    cache.releaseSubviews();
    return;
  }
  if (n.hitKind == HIT_NONE) {
    if (n.tag == TAG_PAGE_WASH || n.tag == TAG_SPACER || n.tag == TAG_DIVIDER ||
        n.tag == TAG_BEZEL) {
      hitClear(n);
    } else if (n.tag == TAG_HUB || n.tag == TAG_MEDALLION) {
      const r = (rect.w < rect.h ? rect.w : rect.h) >> 1;
      n.hitKind = 5; /* HIT_CIRCLE */
      n.ha = rect.x + (rect.w >> 1);
      n.hb = rect.y + (rect.h >> 1);
      n.hc = r;
      n.hd = 0; n.he = 0; n.hf = 0;
      n.hitSector = -1; n.hitAction = 0;
    } else {
      writeDefaultHit(n, rect.x, rect.y, rect.w, rect.h);
    }
  }
}

/* ── a small helper to centre a measured child inside bounds ─────────── */

function centreRect(cache: LayoutCache, bounds: Rect, w: I32, h: I32): Rect {
  const r = cache.acquireRect();
  r.set(bounds.x + ((bounds.w - w) >> 1),
        bounds.y + ((bounds.h - h) >> 1), w, h);
  return r;
}

/* ── VStack / HStack / ZStack ────────────────────────────────────────── */

export class VStackLayout implements Layout {
  sizeThatFits(proposal: ProposedViewSize, subviews: LayoutSubviews,
               cache: LayoutCache): Size {
    const out = cache.acquireSize();
    const n = subviews.parent();
    const spacing = n.p0;
    const align = n.p1;
    const count = subviews.count();
    let maxW = 0;
    let totalH = 0;
    const p = cache.acquireProposal(proposal.width, UNSPECIFIED, proposal.safeRadius);
    for (let i = 0; i < count; i++) {
      const s = subviews.subview(i).sizeThatFits(p);
      if (s.width > maxW) maxW = s.width;
      totalH += s.height;
      if (i + 1 < count) totalH += spacing;
    }
    cache.releaseProposal();
    out.width = proposal.width != UNSPECIFIED && proposal.width != MAX_SIZE
      ? proposal.width : maxW;
    out.height = totalH;
    cache.releaseSize();
    return out;
  }
  placeSubviews(bounds: Rect, proposal: ProposedViewSize,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const n = subviews.parent();
    const spacing = n.p0;
    const align = n.p1;
    const count = subviews.count();
    const p = cache.acquireProposal(bounds.w, UNSPECIFIED, proposal.safeRadius);
    let y = bounds.y;
    for (let i = 0; i < count; i++) {
      const s = subviews.subview(i).sizeThatFits(p);
      const cw = s.width;
      const ch = s.height;
      let x = bounds.x;
      if (align == ALIGN_CENTER) x = bounds.x + ((bounds.w - cw) >> 1);
      else if (align == ALIGN_TRAILING) x = bounds.x + bounds.w - cw;
      const r = cache.acquireRect();
      r.set(x, y, cw, ch);
      subviews.subview(i).place(r, p);
      cache.releaseRect();
      y += ch + spacing;
    }
    cache.releaseProposal();
  }
}

export class HStackLayout implements Layout {
  sizeThatFits(proposal: ProposedViewSize, subviews: LayoutSubviews,
               cache: LayoutCache): Size {
    const out = cache.acquireSize();
    const n = subviews.parent();
    const spacing = n.p0;
    const count = subviews.count();
    let maxH = 0;
    let totalW = 0;
    const p = cache.acquireProposal(UNSPECIFIED, proposal.height, proposal.safeRadius);
    for (let i = 0; i < count; i++) {
      const s = subviews.subview(i).sizeThatFits(p);
      if (s.height > maxH) maxH = s.height;
      totalW += s.width;
      if (i + 1 < count) totalW += spacing;
    }
    cache.releaseProposal();
    out.width = totalW;
    out.height = proposal.height != UNSPECIFIED && proposal.height != MAX_SIZE
      ? proposal.height : maxH;
    cache.releaseSize();
    return out;
  }
  placeSubviews(bounds: Rect, proposal: ProposedViewSize,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const n = subviews.parent();
    const spacing = n.p0;
    const align = n.p1;
    const count = subviews.count();
    const p = cache.acquireProposal(UNSPECIFIED, bounds.h, proposal.safeRadius);
    let x = bounds.x;
    for (let i = 0; i < count; i++) {
      const s = subviews.subview(i).sizeThatFits(p);
      const cw = s.width;
      const ch = s.height;
      let y = bounds.y;
      if (align == ALIGN_CENTER) y = bounds.y + ((bounds.h - ch) >> 1);
      else if (align == ALIGN_TRAILING) y = bounds.y + bounds.h - ch;
      const r = cache.acquireRect();
      r.set(x, y, cw, ch);
      subviews.subview(i).place(r, p);
      cache.releaseRect();
      x += cw + spacing;
    }
    cache.releaseProposal();
  }
}

export class ZStackLayout implements Layout {
  sizeThatFits(proposal: ProposedViewSize, subviews: LayoutSubviews,
               cache: LayoutCache): Size {
    const out = cache.acquireSize();
    const count = subviews.count();
    let maxW = 0;
    let maxH = 0;
    for (let i = 0; i < count; i++) {
      const s = subviews.subview(i).sizeThatFits(proposal);
      if (s.width > maxW) maxW = s.width;
      if (s.height > maxH) maxH = s.height;
    }
    out.width = proposal.width != UNSPECIFIED && proposal.width != MAX_SIZE
      ? proposal.width : maxW;
    out.height = proposal.height != UNSPECIFIED && proposal.height != MAX_SIZE
      ? proposal.height : maxH;
    cache.releaseSize();
    return out;
  }
  placeSubviews(bounds: Rect, proposal: ProposedViewSize,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const count = subviews.count();
    for (let i = 0; i < count; i++) {
      const s = subviews.subview(i).sizeThatFits(proposal);
      const cw = s.width;
      const ch = s.height;
      const r = centreRect(cache, bounds, cw, ch);
      subviews.subview(i).place(r, proposal);
      cache.releaseRect();
    }
  }
}

/* ── SafeCircle ──────────────────────────────────────────────────────── */

export class SafeCircleLayout implements Layout {
  private radiusOf(proposal: ProposedViewSize, env: Environment): I32 {
    return proposal.safeRadius > 0 ? proposal.safeRadius : env.safeRadius;
  }
  sizeThatFits(proposal: ProposedViewSize, subviews: LayoutSubviews,
               cache: LayoutCache): Size {
    const out = cache.acquireSize();
    const env = subviews.env.current();
    const radius = this.radiusOf(proposal, env);
    const allowed = safeSquareSideQ16(radius);
    let w = 0;
    let h = 0;
    const p = cache.acquireProposal(allowed, allowed, radius);
    const count = subviews.count();
    for (let i = 0; i < count; i++) {
      const s = subviews.subview(i).sizeThatFits(p);
      if (s.width > w) w = s.width;
      if (s.height > h) h = s.height;
    }
    cache.releaseProposal();
    if (w > allowed || h > allowed) cache.fail(LAYOUT_OUTSIDE_CIRCLE);
    out.width = count == 0 ? allowed : w;
    out.height = count == 0 ? allowed : h;
    cache.releaseSize();
    return out;
  }
  placeSubviews(bounds: Rect, proposal: ProposedViewSize,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const env = subviews.env.current();
    const radius = this.radiusOf(proposal, env);
    const side = safeSquareSideQ16(radius);
    const cx = bounds.x + (bounds.w >> 1);
    const cy = bounds.y + (bounds.h >> 1);
    const sx = cx - (side >> 1);
    const sy = cy - (side >> 1);
    const rQ16 = radius << 16;
    const p = cache.acquireProposal(side, side, radius);
    const count = subviews.count();
    for (let i = 0; i < count; i++) {
      const s = subviews.subview(i).sizeThatFits(p);
      const cw = s.width;
      const ch = s.height;
      if (cw > side || ch > side) {
        cache.fail(LAYOUT_OUTSIDE_CIRCLE);
        continue;
      }
      const x = sx + ((side - cw) >> 1);
      const y = sy + ((side - ch) >> 1);
      if (!circleContainsQ16(x, y, cx, cy, rQ16) ||
          !circleContainsQ16(x + cw, y, cx, cy, rQ16) ||
          !circleContainsQ16(x, y + ch, cx, cy, rQ16) ||
          !circleContainsQ16(x + cw, y + ch, cx, cy, rQ16)) {
        cache.fail(LAYOUT_OUTSIDE_CIRCLE);
        continue;
      }
      const r = cache.acquireRect();
      r.set(x, y, cw, ch);
      subviews.subview(i).place(r, p);
      cache.releaseRect();
    }
    cache.releaseProposal();
  }
}

/* ── Ring ─────────────────────────────────────────────────────────────── */

function ringMidpointDegrees(fromDeg: I32, toDeg: I32): I32 {
  let forward = toDeg - fromDeg;
  if (forward < 0) forward += 360;
  return (fromDeg + forward / 2) % 360;
}

export function ringMidpointBam(fromDeg: I32, toDeg: I32): BAM16 {
  return deg(ringMidpointDegrees(fromDeg, toDeg));
}

export class RingLayout implements Layout {
  sizeThatFits(proposal: ProposedViewSize, subviews: LayoutSubviews,
               cache: LayoutCache): Size {
    const out = cache.acquireSize();
    const n = subviews.parent();
    const env = subviews.env.current();
    const outer = n.p1 > 0 ? n.p1 : env.ringOuter;
    const d = (outer * 2) << 16;
    out.width = proposal.width != UNSPECIFIED && proposal.width != MAX_SIZE
      ? proposal.width : d;
    out.height = proposal.height != UNSPECIFIED && proposal.height != MAX_SIZE
      ? proposal.height : d;
    cache.releaseSize();
    return out;
  }
  placeSubviews(bounds: Rect, proposal: ProposedViewSize,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const node = subviews.parent();
    const env = subviews.env.current();
    const count = subviews.count();
    if (count <= 0) return;
    const inner = node.p0 > 0 ? node.p0 : env.ringInner;
    const outer = node.p1 > 0 ? node.p1 : env.ringOuter;
    const cx = bounds.x + (bounds.w >> 1);
    const cy = bounds.y + (bounds.h >> 1);
    const innerQ = inner << 16;
    const outerQ = outer << 16;
    const carousel = env.ringStyle == 1; /* RING_STYLE_CAROUSEL */
    const offset = carousel ? node.aux : 0;
    /* Degrees per child are declared on the sector node (p0). In carousel
     * mode the declaration is treated as equal spacing around the ring with
     * the explicit offset; fixed mode keeps the declared angles untouched. */
    for (let i = 0; i < count; i++) {
      const childId = subviews.childId(i);
      if (childId == NO_NODE) continue;
      const child = subviews.pool.nodeAt(childId);
      let degHere = child.p0;
      if (carousel) degHere = ((360 / count) * i + offset) % 360;
      const prevId = subviews.childId((i + count - 1) % count);
      const nextId = subviews.childId((i + 1) % count);
      let prevDeg = degHere;
      let nextDeg = degHere;
      if (prevId != NO_NODE) {
        prevDeg = subviews.pool.nodeAt(prevId).p0;
        if (carousel) prevDeg = ((360 / count) * ((i + count - 1) % count) + offset) % 360;
      }
      if (nextId != NO_NODE) {
        nextDeg = subviews.pool.nodeAt(nextId).p0;
        if (carousel) nextDeg = ((360 / count) * ((i + 1) % count) + offset) % 360;
      }
      const start = ringMidpointBam(prevDeg, degHere);
      const stop = ringMidpointBam(degHere, nextDeg);
      const r = cache.acquireRect();
      r.set(cx - outerQ, cy - outerQ, outerQ * 2, outerQ * 2);
      placeNode(subviews.pool, childId, r, proposal, subviews.env, cache);
      cache.releaseRect();
      child.layer = node.layer;
      hitRingSector(child, cx, cy, innerQ, outerQ, start, stop, <i16>i, 0);
    }
  }
}

/* ── Radial ──────────────────────────────────────────────────────────── */

function radialLayerFor(tag: U8): i32 {
  if (tag == TAG_PAGE_WASH) return LAYER_BACKGROUND;
  if (tag == TAG_RING || tag == TAG_RING_HIT || tag == TAG_BEZEL) return LAYER_RING;
  if (tag == TAG_TEXT || tag == TAG_LABEL || tag == TAG_HUB_LABEL) return LAYER_TEXT;
  if (tag == TAG_PROGRESS_RING) return LAYER_INDICATOR;
  if (tag == TAG_COVER || tag == TAG_HUB || tag == TAG_MEDALLION) return LAYER_PAGE;
  return -1;
}

export class RadialLayout implements Layout {
  sizeThatFits(proposal: ProposedViewSize, subviews: LayoutSubviews,
               cache: LayoutCache): Size {
    const out = cache.acquireSize();
    const side = PANEL << 16;
    out.width = proposal.width != UNSPECIFIED && proposal.width != MAX_SIZE
      ? proposal.width : side;
    out.height = proposal.height != UNSPECIFIED && proposal.height != MAX_SIZE
      ? proposal.height : side;
    cache.releaseSize();
    return out;
  }
  placeSubviews(bounds: Rect, proposal: ProposedViewSize,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const node = subviews.parent();
    const env = subviews.env;
    const count = subviews.count();
    const cx = bounds.x + (bounds.w >> 1);
    const cy = bounds.y + (bounds.h >> 1);
    for (let i = 0; i < count; i++) {
      const childId = subviews.childId(i);
      if (childId == NO_NODE) continue;
      const child = subviews.pool.nodeAt(childId);
      const ly = radialLayerFor(child.tag);
      if (ly >= 0) child.layer = <u8>ly;
      let rect: Rect;
      if (ly == LAYER_BACKGROUND || child.tag == TAG_RING ||
          child.tag == TAG_RING_HIT || child.tag == TAG_TEXT ||
          child.tag == TAG_LABEL || child.tag == TAG_HUB_LABEL ||
          child.tag == TAG_PROGRESS_RING || child.tag == TAG_BEZEL) {
        rect = cache.acquireRect();
        rect.set(bounds.x, bounds.y, bounds.w, bounds.h);
      } else {
        /* Hub/cover and generic leaves: scaled to their own size, centred
         * in the panel; Cover carries its page-declared intrinsic size. */
        const p = cache.acquireProposal(UNSPECIFIED, UNSPECIFIED, env.current().safeRadius);
        const s = subviews.subview(i).sizeThatFits(p);
        cache.releaseProposal();
        let cw = s.width;
        let ch = s.height;
        if (cw <= 0 || ch <= 0) {
          const hub = env.current().hubRadius * 2;
          cw = cw > 0 ? cw : hub << 16;
          ch = ch > 0 ? ch : hub << 16;
        }
        rect = cache.acquireRect();
        rect.set(cx - (cw >> 1), cy - (ch >> 1), cw, ch);
      }
      placeNode(subviews.pool, childId, rect, proposal, env, cache);
      cache.releaseRect();
    }
  }
}

/* ── List ────────────────────────────────────────────────────────────── */

export class ListLayout implements Layout {
  sizeThatFits(proposal: ProposedViewSize, subviews: LayoutSubviews,
               cache: LayoutCache): Size {
    const out = cache.acquireSize();
    const side = PANEL << 16;
    out.width = proposal.width != UNSPECIFIED && proposal.width != MAX_SIZE
      ? proposal.width : side;
    out.height = proposal.height != UNSPECIFIED && proposal.height != MAX_SIZE
      ? proposal.height : side;
    cache.releaseSize();
    return out;
  }
  placeSubviews(bounds: Rect, proposal: ProposedViewSize,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const list = subviews.parent();
    const mode = list.p0;
    const count = subviews.count();
    for (let i = 0; i < count; i++) {
      const childId = subviews.childId(i);
      if (childId == NO_NODE) continue;
      const child = subviews.pool.nodeAt(childId);
      let x = 0, y = 0, w = 0, h = 0;
      let cy = 0, r = 0;
      if (mode == LIST_MODE_PLAYLIST) {
        const rowCy = child.p0;
        const rowR = child.p1;
        x = (list.p1 << 16); y = (rowCy - rowR) << 16;
        w = (list.p2 << 16); h = (rowR * 2) << 16;
        cy = rowCy; r = rowR;
      } else if (mode == LIST_MODE_HISTORY) {
        const rowCy = child.p0;
        const rowR = child.p1;
        const centreX = list.p1 + i * list.p2;
        x = (centreX - rowR) << 16; y = (rowCy - rowR) << 16;
        w = (rowR * 2) << 16; h = (rowR * 2) << 16;
        cy = rowCy; r = rowR;
      } else { /* SETTINGS */
        const rowY = list.p6 + i * (list.p4 + list.p5);
        x = (list.p1 << 16); y = (rowY << 16);
        w = (list.p2 << 16); h = (list.p4 << 16);
        cy = rowY + (list.p4 >> 1); r = list.p4 >> 1;
      }
      const rr = cache.acquireRect();
      rr.set(x, y, w, h);
      placeNode(subviews.pool, childId, rr, proposal, subviews.env, cache);
      cache.releaseRect();
      child.layer = list.layer;
      hitRow(child, cy << 16, r << 16, x, w, <i16>i, 0);
    }
  }
}

/* ── Grid ────────────────────────────────────────────────────────────── */

export class GridLayout implements Layout {
  sizeThatFits(proposal: ProposedViewSize, subviews: LayoutSubviews,
               cache: LayoutCache): Size {
    const out = cache.acquireSize();
    const side = PANEL << 16;
    out.width = proposal.width != UNSPECIFIED && proposal.width != MAX_SIZE
      ? proposal.width : side;
    out.height = proposal.height != UNSPECIFIED && proposal.height != MAX_SIZE
      ? proposal.height : side;
    cache.releaseSize();
    return out;
  }
  placeSubviews(bounds: Rect, proposal: ProposedViewSize,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const grid = subviews.parent();
    const env = subviews.env.current();
    const cols = grid.p0 > 0 ? grid.p0 : 1;
    const rows = grid.p1 > 0 ? grid.p1 : 1;
    const gap = grid.p2;
    const sidePx = safeSquareSide(env.safeRadius);
    const x0 = (bounds.x >> 16) + ((bounds.w >> 16) - sidePx) / 2;
    const y0 = (bounds.y >> 16) + ((bounds.h >> 16) - sidePx) / 2;
    const lineH = grid.p3 > 0 ? grid.p3 : 2;
    const innerH = sidePx - lineH - gap;
    const tileW = (sidePx - gap * (cols - 1)) / cols;
    const tileH = (innerH - gap * (rows - 1)) / rows;
    const count = subviews.count();
    for (let i = 0; i < count; i++) {
      const childId = subviews.childId(i);
      if (childId == NO_NODE) continue;
      const col = i % cols;
      const row = i / cols;
      const tx = x0 + col * (tileW + gap);
      const ty = y0 + row * (tileH + gap);
      const rr = cache.acquireRect();
      rr.set(tx << 16, ty << 16, tileW << 16, tileH << 16);
      placeNode(subviews.pool, childId, rr, proposal, subviews.env, cache);
      cache.releaseRect();
      const child = subviews.pool.nodeAt(childId);
      child.layer = grid.layer;
      hitTile(child, tx << 16, ty << 16, tileW << 16, tileH << 16, 0);
    }
  }
}

/* ── AlongArc ────────────────────────────────────────────────────────── */

export class AlongArcLayout implements Layout {
  sizeThatFits(proposal: ProposedViewSize, subviews: LayoutSubviews,
               cache: LayoutCache): Size {
    const out = cache.acquireSize();
    const side = PANEL << 16;
    out.width = proposal.width != UNSPECIFIED && proposal.width != MAX_SIZE
      ? proposal.width : side;
    out.height = proposal.height != UNSPECIFIED && proposal.height != MAX_SIZE
      ? proposal.height : side;
    cache.releaseSize();
    return out;
  }
  placeSubviews(bounds: Rect, proposal: ProposedViewSize,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const node = subviews.parent();
    const radius = node.p0 > 0 ? node.p0 : CENTER_X;
    const start = node.p1;
    const step = node.p2;
    const cx = bounds.x + (bounds.w >> 1);
    const cy = bounds.y + (bounds.h >> 1);
    const half = step >> 1;
    const chordPx = (2 * radius * bamSinQ16(half)) >> 16;
    const chordQ16 = chordPx << 16;
    const count = subviews.count();
    for (let i = 0; i < count; i++) {
      const childId = subviews.childId(i);
      if (childId == NO_NODE) continue;
      const p = cache.acquireProposal(UNSPECIFIED, UNSPECIFIED, proposal.safeRadius);
      const s = subviews.subview(i).sizeThatFits(p);
      const cw = s.width;
      const ch = s.height;
      cache.releaseProposal();
      if (cw > chordQ16) cache.fail(LAYOUT_ARC_TOO_WIDE);
      const angle = (start + step * i) & 0xffff;
      const ux = bamCosQ16(angle);
      const uy = bamSinQ16(angle);
      const nxPx = (cx >> 16) + ((radius * ux) >> 16);
      const nyPx = (cy >> 16) + ((radius * uy) >> 16);
      const x = (nxPx << 16) - (cw >> 1);
      const y = (nyPx << 16) - (ch >> 1);
      if (!circleContainsQ16(x, y, cx, cy, RADIUS << 16) ||
          !circleContainsQ16(x + cw, y, cx, cy, RADIUS << 16) ||
          !circleContainsQ16(x, y + ch, cx, cy, RADIUS << 16) ||
          !circleContainsQ16(x + cw, y + ch, cx, cy, RADIUS << 16))
        cache.fail(LAYOUT_OUTSIDE_CIRCLE);
      const rr = cache.acquireRect();
      rr.set(x, y, cw, ch);
      placeNode(subviews.pool, childId, rr, proposal, subviews.env, cache);
      cache.releaseRect();
    }
  }
}


/* ── polar-native protocol (§10) ─────────────────────────────────────── */

export interface PolarLayout {
  sizeThatFits(proposal: PolarProposal, subviews: LayoutSubviews,
               cache: LayoutCache): PolarSize;
  placeSubviews(bounds: PolarRegion, proposal: PolarProposal,
                subviews: LayoutSubviews, cache: LayoutCache): void;
}

export function writeNodeRegion(n: ViewNode, region: PolarRegion): void {
  if (region.kind == REGION_BOX) {
    n.hitKind = <u8>HIT_RECT;
    n.ha = region.x; n.hb = region.y; n.hc = region.w; n.hd = region.h;
    n.he = 0; n.hf = 0; n.hitSector = -1; n.hitAction = 0;
    return;
  }
  if (isPolarRegionKind(region.kind)) {
    n.hitKind = <u8>region.kind;
    n.ha = region.r_in; n.hb = region.r_out;
    n.hc = region.a0; n.hd = region.a1;
    n.he = 0; n.hf = 0;
    n.hitSector = <i16>region.sector;
    n.hitAction = 0;
  }
}

function skipPolarRegion(tag: U8): bool {
  return tag == TAG_PAGE_WASH || tag == TAG_PAGE_CLEAR || tag == TAG_TEXT ||
         tag == TAG_LABEL || tag == TAG_HUB_LABEL || tag == TAG_PROGRESS_RING ||
         tag == TAG_SPACER || tag == TAG_DIVIDER || tag == TAG_BEZEL;
}

export function measurePolarNode(pool: NodePool, nodeId: i16,
                                 proposal: PolarProposal,
                                 env: EnvironmentStack,
                                 cache: LayoutCache): PolarSize {
  const out = cache.acquirePolarSize();
  const n = pool.nodeAt(nodeId);
  const pushed = pushNodeEnv(n, env, cache);
  if (isPolarLayoutId(n.layoutId)) {
    const l = polarLayoutFor(n.layoutId);
    const sub = cache.acquireSubviews(pool, nodeId, env);
    const s = l.sizeThatFits(proposal, sub, cache);
    out.radial = s.radial;
    out.span = s.span;
    cache.releaseSubviews();
  } else {
    const p = cache.acquireProposal(UNSPECIFIED, UNSPECIFIED, proposal.safeRadius);
    const s = measureNode(pool, nodeId, p, env, cache);
    cache.releaseProposal();
    const span: I32 = proposal.a1 - proposal.a0;
    out.radial = s.height > 0 ? s.height : (proposal.r_out - proposal.r_in);
    out.span = span > 0 ? span : BAM_TURN;
  }
  popNodeEnv(env, pushed);
  cache.releasePolarSize();
  return out;
}

export function placePolarNode(pool: NodePool, nodeId: i16,
                               region: PolarRegion, proposal: PolarProposal,
                               env: EnvironmentStack, cache: LayoutCache): void {
  const n = pool.nodeAt(nodeId);
  const pushed = pushNodeEnv(n, env, cache);
  if (isPolarLayoutId(n.layoutId)) {
    const box = regionToBox(region);
    n.bx = box.x; n.by = box.y; n.bw = box.w; n.bh = box.h;
    /* A container's PolarRegion is the region it offers its children, not a
     * hit target of its own; the leaf children carry the hit records. */
    const l = polarLayoutFor(n.layoutId);
    const sub = cache.acquireSubviews(pool, nodeId, env);
    l.placeSubviews(region, proposal, sub, cache);
    cache.releaseSubviews();
  } else {
    const box = regionToBox(region);
    const rr = cache.acquireRect();
    rr.set(box.x, box.y, box.w, box.h);
    const p = cache.acquireProposal(box.w, box.h, proposal.safeRadius);
    placeNode(pool, nodeId, rr, p, env, cache);
    cache.releaseProposal();
    cache.releaseRect();
    if (isPolarRegionKind(region.kind) && !skipPolarRegion(n.tag)) {
      writeNodeRegion(n, region);
    }
  }
  popNodeEnv(env, pushed);
}

/* Ring band values for a node: declared p0/p1, .preferredRing override, or
 * the Environment ring keys. Radii are returned in px. */
function ringInPx(n: ViewNode, env: Environment): I32 {
  for (let i = 0; i < <i32>n.modCount; i++) {
    if (n.mods[i].kind == MOD_PREFERRED_RING) return n.mods[i].a;
  }
  return n.p0 > 0 ? n.p0 : env.ringInner;
}
function ringOutPx(n: ViewNode, env: Environment): I32 {
  for (let i = 0; i < <i32>n.modCount; i++) {
    if (n.mods[i].kind == MOD_PREFERRED_RING) return n.mods[i].b;
  }
  return n.p1 > 0 ? n.p1 : env.ringOuter;
}

export class PolarRingLayout implements PolarLayout {
  sizeThatFits(proposal: PolarProposal, subviews: LayoutSubviews,
               cache: LayoutCache): PolarSize {
    const out = cache.acquirePolarSize();
    const n = subviews.parent();
    const env = subviews.env.current();
    const rIn = ringInPx(n, env);
    const rOut = ringOutPx(n, env);
    out.radial = (rOut - rIn) << 16;
    out.span = BAM_TURN;
    cache.releasePolarSize();
    return out;
  }
  placeSubviews(bounds: PolarRegion, proposal: PolarProposal,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const node = subviews.parent();
    const env = subviews.env.current();
    const count = subviews.count();
    if (count <= 0) return;
    let bandIn = bounds.kind != REGION_BOX ? bounds.r_in : 0;
    let bandOut = bounds.kind != REGION_BOX ? bounds.r_out : 0;
    if (bandOut <= bandIn) {
      bandIn = ringInPx(node, env) << 16;
      bandOut = ringOutPx(node, env) << 16;
    }
    /* Ring(n): fixed sectors by default (declared child p0 degrees, or equal
     * divisions when all are zero). Cartoon rotation is an explicit
     * Environment opt-in: ENV_RING_STYLE = RING_STYLE_CAROUSEL rotates equal
     * sectors by node.aux; fixed mode never moves a sector. */
    const carousel = env.ringStyle == RING_STYLE_CAROUSEL;
    const offset = carousel ? node.aux : 0;
    let equal = count > 1;
    if (equal) {
      let c = subviews.childId(0);
      let c2 = subviews.childId(1);
      if (c != NO_NODE && c2 != NO_NODE) {
        const a0 = subviews.pool.nodeAt(c).p0;
        const a1 = subviews.pool.nodeAt(c2).p0;
        if (a0 != 0 || a1 != 0) equal = false;
      }
    }
    for (let i = 0; i < count; i++) {
      const childId = subviews.childId(i);
      if (childId == NO_NODE) continue;
      const child = subviews.pool.nodeAt(childId);
      let degHere = child.p0;
      let prevDeg = degHere, nextDeg = degHere;
      if (carousel) {
        degHere = ((360 * i) / count + offset) % 360;
        prevDeg = ((360 * (i == 0 ? count - 1 : i - 1)) / count + offset) % 360;
        nextDeg = ((360 * (i + 1 == count ? 0 : i + 1)) / count + offset) % 360;
      } else if (equal) {
        degHere = (360 * i) / count;
        prevDeg = i == 0 ? (360 * (count - 1)) / count : (360 * (i - 1)) / count;
        nextDeg = i + 1 == count ? 0 : (360 * (i + 1)) / count;
      } else {
        const prevId = subviews.childId((i + count - 1) % count);
        const nextId = subviews.childId((i + 1) % count);
        if (prevId != NO_NODE) prevDeg = subviews.pool.nodeAt(prevId).p0;
        if (nextId != NO_NODE) nextDeg = subviews.pool.nodeAt(nextId).p0;
      }
      const start = ringMidpointBam(prevDeg, degHere);
      const stop = ringMidpointBam(degHere, nextDeg);
      let span = (stop - start) & 0xffff;
      if (count == 1 || span == 0) span = BAM_TURN;
      const reg = cache.acquirePolarRegion();
      reg.setSector(bandIn, bandOut, start, span);
      reg.sector = i;
      placePolarNode(subviews.pool, childId, reg, proposal, subviews.env, cache);
      cache.releasePolarRegion();
      child.layer = node.layer;
      child.hitSector = <i16>i;
    }
  }
}

export class PolarRadialLayout implements PolarLayout {
  sizeThatFits(proposal: PolarProposal, subviews: LayoutSubviews,
               cache: LayoutCache): PolarSize {
    const out = cache.acquirePolarSize();
    out.radial = proposal.r_out - proposal.r_in;
    out.span = proposal.a1 - proposal.a0;
    if (out.radial <= 0) out.radial = PANEL << 16;
    if (out.span <= 0) out.span = BAM_TURN;
    cache.releasePolarSize();
    return out;
  }
  placeSubviews(bounds: PolarRegion, proposal: PolarProposal,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const node = subviews.parent();
    const env = subviews.env;
    const e = env.current();
    const count = subviews.count();
    for (let i = 0; i < count; i++) {
      const childId = subviews.childId(i);
      if (childId == NO_NODE) continue;
      const child = subviews.pool.nodeAt(childId);
      const ly = radialLayerFor(child.tag);
      if (ly >= 0) child.layer = <u8>ly;
      const reg = cache.acquirePolarRegion();
      if (child.tag == TAG_PAGE_WASH || child.tag == TAG_PAGE_CLEAR) {
        reg.setBox(0, 0, PANEL << 16, PANEL << 16);
        placePolarNode(subviews.pool, childId, reg, proposal, env, cache);
      } else if (child.tag == TAG_RING || child.tag == TAG_RING_HIT) {
        const rIn = ringInPx(child, e);
        const rOut = ringOutPx(child, e);
        reg.setAnnulus(rIn << 16, rOut << 16);
        placePolarNode(subviews.pool, childId, reg, proposal, env, cache);
      } else if (child.tag == TAG_BEZEL) {
        reg.setAnnulus(e.ringOuter << 16, (e.ringOuter + e.bezel) << 16);
        placePolarNode(subviews.pool, childId, reg, proposal, env, cache);
      } else if (child.tag == TAG_COVER) {
        let cw = child.iw > 0 ? child.iw : (e.hubRadius * 2) << 16;
        let ch = child.ih > 0 ? child.ih : (e.hubRadius * 2) << 16;
        reg.setBox((PANEL << 16) / 2 - (cw >> 1), (PANEL << 16) / 2 - (ch >> 1), cw, ch);
        placePolarNode(subviews.pool, childId, reg, proposal, env, cache);
      } else if (child.tag == TAG_HUB || child.tag == TAG_MEDALLION) {
        reg.setDisc(e.hubRadius << 16);
        placePolarNode(subviews.pool, childId, reg, proposal, env, cache);
      } else if (child.tag == TAG_TEXT || child.tag == TAG_LABEL ||
                 child.tag == TAG_HUB_LABEL || child.tag == TAG_PROGRESS_RING ||
                 child.tag == TAG_CUSTOM) {
        /* Full-panel disc projection keeps the shipped label/progress
         * coordinates; the polar region is still the node's geometry. */
        reg.setDisc(e.radius << 16);
        placePolarNode(subviews.pool, childId, reg, proposal, env, cache);
      } else {
        reg.setBox(0, 0, PANEL << 16, PANEL << 16);
        placePolarNode(subviews.pool, childId, reg, proposal, env, cache);
      }
      cache.releasePolarRegion();
    }
  }
}

export class PolarGridLayout implements PolarLayout {
  sizeThatFits(proposal: PolarProposal, subviews: LayoutSubviews,
               cache: LayoutCache): PolarSize {
    const out = cache.acquirePolarSize();
    const n = subviews.parent();
    const specId = subviews.env.current().gridRings != 0
      ? subviews.env.current().gridRings : n.aux;
    const spec = polarGridById(specId);
    if (spec != null && spec.count > 0) {
      let lo = spec.ringAt(0).r_in;
      let hi = spec.ringAt(0).r_out;
      for (let i = 1; i < spec.count; i++) {
        const r = spec.ringAt(i);
        if (r.r_in < lo) lo = r.r_in;
        if (r.r_out > hi) hi = r.r_out;
      }
      out.radial = hi - lo;
    } else {
      out.radial = proposal.r_out - proposal.r_in;
    }
    out.span = BAM_TURN;
    cache.releasePolarSize();
    return out;
  }
  placeSubviews(bounds: PolarRegion, proposal: PolarProposal,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const node = subviews.parent();
    const env = subviews.env.current();
    const count = subviews.count();
    if (count <= 0) return;
    const specId = env.gridRings != 0 ? env.gridRings : node.aux;
    const spec = polarGridById(specId);
    const fallbackSectors = node.p1 > 0 ? node.p1 : count;
    const fallbackOffset = node.p2;
    let ringIdx = 0;
    let sectorIdx = 0;
    for (let i = 0; i < count; i++) {
      const childId = subviews.childId(i);
      if (childId == NO_NODE) continue;
      const child = subviews.pool.nodeAt(childId);
      let rIn: I32, rOut: I32, sectors: I32, offset: I32;
      if (spec != null && spec.count > 0) {
        if (ringIdx >= spec.count) ringIdx = spec.count - 1;
        const ring = spec.ringAt(ringIdx);
        rIn = ring.r_in; rOut = ring.r_out;
        sectors = ring.sectors; offset = ring.offset;
      } else {
        rIn = bounds.kind != REGION_BOX ? bounds.r_in : (node.p0 > 0 ? node.p0 << 16 : 0);
        rOut = bounds.kind != REGION_BOX ? bounds.r_out : (node.p0 > 0 ? node.p0 << 16 : (PANEL << 16));
        sectors = fallbackSectors;
        offset = fallbackOffset;
      }
      while (sectorIdx >= sectors && ringIdx + 1 < (spec != null ? spec.count : 1)) {
        ringIdx += 1; sectorIdx = 0;
        if (spec != null) {
          const ring = spec.ringAt(ringIdx);
          rIn = ring.r_in; rOut = ring.r_out; sectors = ring.sectors; offset = ring.offset;
        }
      }
      let spanCells = child.p0 > 0 ? child.p0 : 1;
      if (spanCells > sectors - sectorIdx) spanCells = sectors - sectorIdx;
      if (spanCells < 1) spanCells = 1;
      const step: I32 = sectors > 0 ? BAM_TURN / sectors : BAM_TURN;
      const a0: I32 = offset + sectorIdx * step - (step >> 1);
      let spanA: I32 = spanCells * step;
      if (spanA > BAM_TURN) spanA = BAM_TURN;
      const reg = cache.acquirePolarRegion();
      reg.setCell(rIn, rOut, a0, spanA, ringIdx, sectorIdx);
      reg.sector = sectorIdx;
      placePolarNode(subviews.pool, childId, reg, proposal, subviews.env, cache);
      cache.releasePolarRegion();
      child.layer = node.layer;
      child.hitSector = <i16>sectorIdx;
      sectorIdx += spanCells;
      if (sectorIdx >= sectors) {
        if (spec != null && ringIdx + 1 < spec.count) { ringIdx += 1; sectorIdx = 0; }
        else sectorIdx = 0;
      }
    }
  }
}

export class PolarSectorLayout implements PolarLayout {
  sizeThatFits(proposal: PolarProposal, subviews: LayoutSubviews,
               cache: LayoutCache): PolarSize {
    const out = cache.acquirePolarSize();
    out.radial = proposal.r_out - proposal.r_in;
    out.span = proposal.a1 - proposal.a0;
    cache.releasePolarSize();
    return out;
  }
  placeSubviews(bounds: PolarRegion, proposal: PolarProposal,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const count = subviews.count();
    if (count <= 0) return;
    const rIn = bounds.r_in;
    const rOut = bounds.r_out;
    const thickness = (rOut - rIn) / count;
    const a0 = bounds.a0;
    const span = bounds.a1 - bounds.a0;
    for (let i = 0; i < count; i++) {
      const childId = subviews.childId(i);
      if (childId == NO_NODE) continue;
      const reg = cache.acquirePolarRegion();
      reg.setSector(rIn + thickness * i, rIn + thickness * (i + 1), a0, span);
      reg.sector = i;
      placePolarNode(subviews.pool, childId, reg, proposal, subviews.env, cache);
      cache.releasePolarRegion();
      subviews.pool.nodeAt(childId).layer = subviews.parent().layer;
    }
  }
}

export class ArcListLayout implements PolarLayout {
  sizeThatFits(proposal: PolarProposal, subviews: LayoutSubviews,
               cache: LayoutCache): PolarSize {
    const out = cache.acquirePolarSize();
    const n = subviews.parent();
    const rIn = n.p0 > 0 ? n.p0 << 16 : proposal.r_in;
    const rOut = n.p1 > 0 ? n.p1 << 16 : proposal.r_out;
    out.radial = rOut - rIn;
    out.span = proposal.a1 - proposal.a0;
    if (out.span <= 0) out.span = BAM_TURN;
    cache.releasePolarSize();
    return out;
  }
  placeSubviews(bounds: PolarRegion, proposal: PolarProposal,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const node = subviews.parent();
    const count = subviews.count();
    if (count <= 0) return;
    const a0 = bounds.a0;
    const span: I32 = bounds.a1 - bounds.a0 > 0 ? bounds.a1 - bounds.a0 : BAM_TURN;
    const step: I32 = span / count;
    /* An explicit band on the ArcList node (p0 inner, p1 outer in px) lets a
     * Radial parent offer a box bounds without collapsing the annular rows. */
    const rIn: I32 = node.p0 > 0 ? node.p0 << 16 : bounds.r_in;
    const rOut: I32 = node.p1 > 0 ? node.p1 << 16 : bounds.r_out;
    for (let i = 0; i < count; i++) {
      const childId = subviews.childId(i);
      if (childId == NO_NODE) continue;
      const reg = cache.acquirePolarRegion();
      reg.setSector(rIn, rOut, a0 + i * step, step);
      reg.sector = i;
      placePolarNode(subviews.pool, childId, reg, proposal, subviews.env, cache);
      cache.releasePolarRegion();
      subviews.pool.nodeAt(childId).layer = node.layer;
      subviews.pool.nodeAt(childId).hitSector = <i16>i;
    }
  }
}

const POLAR_ALONG_POINT: PolarPoint = new PolarPoint();

export class PolarAlongArcLayout implements PolarLayout {
  sizeThatFits(proposal: PolarProposal, subviews: LayoutSubviews,
               cache: LayoutCache): PolarSize {
    const out = cache.acquirePolarSize();
    const n = subviews.parent();
    const r: I32 = (n.p0 > 0 ? n.p0 : CENTER_X) << 16;
    out.radial = r * 2;
    out.span = (n.p2 > 0 ? n.p2 : 4096) * (subviews.count() > 0 ? subviews.count() : 1);
    cache.releasePolarSize();
    return out;
  }
  placeSubviews(bounds: PolarRegion, proposal: PolarProposal,
                subviews: LayoutSubviews, cache: LayoutCache): void {
    const node = subviews.parent();
    const count = subviews.count();
    const radiusPx: I32 = node.p0 > 0 ? node.p0 : CENTER_X;
    const rQ16: I32 = radiusPx << 16;
    const start: I32 = node.p1;
    const step: I32 = node.p2 > 0 ? node.p2 : (BAM_TURN / (count > 0 ? count : 1));
    const limit: I32 = chord(rQ16, step);
    const pt: PolarPoint = POLAR_ALONG_POINT;
    for (let i = 0; i < count; i++) {
      const childId = subviews.childId(i);
      if (childId == NO_NODE) continue;
      const child = subviews.pool.nodeAt(childId);
      let w = child.iw, h = child.ih;
      if (w <= 0 || h <= 0) {
        const p = cache.acquireProposal(UNSPECIFIED, UNSPECIFIED, proposal.safeRadius);
        const s = measureNode(subviews.pool, childId, p, subviews.env, cache);
        cache.releaseProposal();
        w = s.width; h = s.height;
      }
      if (w > limit) cache.fail(LAYOUT_ARC_TOO_WIDE);
      polarToXYInto(rQ16, start + step * i, pt);
      const reg = cache.acquirePolarRegion();
      reg.setBox(pt.x - (w >> 1), pt.y - (h >> 1), w, h);
      placePolarNode(subviews.pool, childId, reg, proposal, subviews.env, cache);
      cache.releasePolarRegion();
      child.layer = node.layer;
    }
  }
}

const POLARGRID_LAYOUT: PolarGridLayout = new PolarGridLayout();
const POLAR_RING_LAYOUT: PolarRingLayout = new PolarRingLayout();
const POLAR_RADIAL_LAYOUT: PolarRadialLayout = new PolarRadialLayout();
const POLAR_SECTOR_LAYOUT: PolarSectorLayout = new PolarSectorLayout();
const ARCLIST_LAYOUT: ArcListLayout = new ArcListLayout();
const POLAR_ALONGARC_LAYOUT: PolarAlongArcLayout = new PolarAlongArcLayout();

export function polarLayoutFor(id: U8): PolarLayout {
  switch (id) {
    case LAYOUT_POLAR_RING: return POLAR_RING_LAYOUT;
    case LAYOUT_POLAR_RADIAL: return POLAR_RADIAL_LAYOUT;
    case LAYOUT_POLARGRID: return POLARGRID_LAYOUT;
    case LAYOUT_POLAR_SECTOR: return POLAR_SECTOR_LAYOUT;
    case LAYOUT_ARCLIST: return ARCLIST_LAYOUT;
    case LAYOUT_POLAR_ALONGARC: return POLAR_ALONGARC_LAYOUT;
    default: return POLAR_RADIAL_LAYOUT;
  }
}

export function layoutPolarView(pool: NodePool, root: i16,
                                proposal: PolarProposal,
                                env: EnvironmentStack, cache: LayoutCache,
                                epoch: u32 = 0): I32 {
  if (epoch != 0 && cache.hasLayout && cache.epoch == epoch) {
    pool.layoutReuses += 1;
    return cache.refusal;
  }
  cache.reset();
  measurePolarNode(pool, root, proposal, env, cache);
  const region = cache.acquirePolarRegion();
  const span = proposal.a1 - proposal.a0;
  if (span >= BAM_TURN) region.setAnnulus(proposal.r_in, proposal.r_out);
  else region.setSector(proposal.r_in, proposal.r_out, proposal.a0, span);
  placePolarNode(pool, root, region, proposal, env, cache);
  cache.releasePolarRegion();
  pool.layoutRuns += 1;
  cache.epoch = epoch;
  cache.hasLayout = true;
  return cache.refusal;
}

/* ── layout registry ─────────────────────────────────────────────────── */

const VSTACK_LAYOUT: VStackLayout = new VStackLayout();
const HSTACK_LAYOUT: HStackLayout = new HStackLayout();
const ZSTACK_LAYOUT: ZStackLayout = new ZStackLayout();
const SAFECIRCLE_LAYOUT: SafeCircleLayout = new SafeCircleLayout();
const RING_LAYOUT: RingLayout = new RingLayout();
const RADIAL_LAYOUT: RadialLayout = new RadialLayout();
const LIST_LAYOUT: ListLayout = new ListLayout();
const GRID_LAYOUT: GridLayout = new GridLayout();
const ALONGARC_LAYOUT: AlongArcLayout = new AlongArcLayout();

export function layoutFor(id: U8): Layout {
  switch (id) {
    case LAYOUT_VSTACK: return VSTACK_LAYOUT;
    case LAYOUT_HSTACK: return HSTACK_LAYOUT;
    case LAYOUT_ZSTACK: return ZSTACK_LAYOUT;
    case LAYOUT_SAFECIRCLE: return SAFECIRCLE_LAYOUT;
    case LAYOUT_RING: return RING_LAYOUT;
    case LAYOUT_RADIAL: return RADIAL_LAYOUT;
    case LAYOUT_LIST: return LIST_LAYOUT;
    case LAYOUT_GRID: return GRID_LAYOUT;
    case LAYOUT_ALONG_ARC: return ALONGARC_LAYOUT;
    default: return VSTACK_LAYOUT;
  }
}

/* One shared scratch cache: each ViewSpec has a unique epoch, so a reuse
 * check is still exact and six views do not each carry duplicate scratch. */
export const LAYOUT_CACHE: LayoutCache = new LayoutCache();

/* One entry for a whole tree: resets the scratch depths/refusal, measures
 * the root, places it at (0,0,size), and records the epoch. Same epoch again
 * reuses the cached layout (pool.layoutReuses increments, no node touched). */
export function layoutView(pool: NodePool, root: i16, proposal: ProposedViewSize,
                           env: EnvironmentStack, cache: LayoutCache,
                           epoch: u32 = 0): I32 {
  if (epoch != 0 && cache.hasLayout && cache.epoch == epoch) {
    pool.layoutReuses += 1;
    return cache.refusal;
  }
  cache.reset();
  const n = pool.nodeAt(root);
  const s = measureNode(pool, root, proposal, env, cache);
  const exactW = proposal.width >= 0 && proposal.width != MAX_SIZE;
  const exactH = proposal.height >= 0 && proposal.height != MAX_SIZE;
  const w = exactW ? proposal.width : (s.width > 0 ? s.width : (PANEL << 16));
  const h = exactH ? proposal.height : (s.height > 0 ? s.height : (PANEL << 16));
  const r = cache.acquireRect();
  r.set(0, 0, w, h);
  placeNode(pool, root, r, proposal, env, cache);
  cache.releaseRect();
  pool.layoutRuns += 1;
  cache.epoch = epoch;
  cache.hasLayout = true;
  return cache.refusal;
}

/* Place a single child tree (used by tests and custom hosts). */
export function layoutSubtree(pool: NodePool, nodeId: i16, rect: Rect,
                              proposal: ProposedViewSize,
                              env: EnvironmentStack, cache: LayoutCache): I32 {
  cache.reset();
  placeNode(pool, nodeId, rect, proposal, env, cache);
  return cache.refusal;
}
