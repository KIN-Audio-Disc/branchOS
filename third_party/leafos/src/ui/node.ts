/* node.ts — the static ViewNode pool.
 *
 * The framework tree is a fixed table per page: every node is allocated once
 * while the page constructs its view spec, and a draw allocates nothing.
 * Node id is its index in the pool (stable for the page's lifetime). Bounds
 * and content bounds are Q16.16; the hit region is written by layout from the
 * same bounds paint uses, so geometry and hit cannot disagree.
 *
 * A node's modifier chain is bounded at MODIFIER_LIMIT (8). The chain is
 * stored on the node; a ninth add returns LAYOUT_MODIFIER_LIMIT and changes
 * nothing.
 */
import { I32, U8, U16 } from "../types";
import { Modifier, MODIFIER_LIMIT, LAYOUT_MODIFIER_LIMIT, modifierPhase,
         MOD_ANIMATION, MOTION_SLOTS_MAX, LAYOUT_MOTION_SLOT_LIMIT } from "./modifiers";

export const NODE_POOL_MAX: i32 = 24;
export const NO_NODE: i16 = -1;

/* Node kinds — what role the node plays in the tree. */
export const NODE_CONTAINER: U8 = 0;
export const NODE_PRIMITIVE: U8 = 1;
export const NODE_LIST: U8 = 2;
export const NODE_SLOT: U8 = 3;
export const NODE_HIT: U8 = 4;

/* Node flags — state bits read by layout, render and components. */
export const NF_VISIBLE: U16 = 1;
export const NF_DISABLED: U16 = 2;
export const NF_SELECTED: U16 = 4;
export const NF_FOCUSED: U16 = 8;
export const NF_DIRTY: U16 = 16;
/* Painted by its container (Ring paints its sector labels, List/Grid their
 * rows/tiles); the renderer must not call a paint pass on it again. */
export const NF_NO_PAINT: U16 = 32;
export const NF_HIT_ONLY: U16 = 64;
/* A Ring paints its arc band (off for PLAYING, which owns a track/sweep). */
export const NF_RING_ARCS: U16 = 128;

/* Component tags — the paint/render switch reads these. */
export const TAG_NONE: U8 = 0;
export const TAG_PAGE_WASH: U8 = 1;
export const TAG_RING: U8 = 2;
export const TAG_RING_SECTOR: U8 = 3;
export const TAG_RING_HIT: U8 = 4;
export const TAG_HUB: U8 = 5;
export const TAG_MEDALLION: U8 = 6;
export const TAG_HUB_LABEL: U8 = 7;
export const TAG_BEZEL: U8 = 8;
export const TAG_LIST: U8 = 9;
export const TAG_ROW: U8 = 10;
export const TAG_GRID: U8 = 11;
export const TAG_TILE: U8 = 12;
export const TAG_TEXT: U8 = 13;
export const TAG_LABEL: U8 = 14;
export const TAG_COVER: U8 = 15;
export const TAG_PROGRESS_RING: U8 = 16;
export const TAG_TOGGLE: U8 = 17;
export const TAG_SLIDER: U8 = 18;
export const TAG_STEPPER: U8 = 19;
export const TAG_DIVIDER: U8 = 20;
export const TAG_SPACER: U8 = 21;
export const TAG_CUSTOM: U8 = 22;
export const TAG_PAGE_CLEAR: U8 = 23;
export const TAG_POLAR_GRID: U8 = 24;
export const TAG_ARCLIST: U8 = 25;
export const TAG_SECTOR: U8 = 26;

/* Layout ids — declared in layout.ts; kept out of node.ts so node.ts owns
 * only the record. layoutId 0 means "leaf, no container layout". */
export const NODE_LAYOUT_NONE: U8 = 0;

const EMPTY_TEXT: Uint8Array = new Uint8Array(0);
const EMPTY_MODS: StaticArray<Modifier> = new StaticArray<Modifier>(0);

export class ViewNode {
  kind: U8 = NODE_CONTAINER;
  tag: U8 = TAG_NONE;
  layer: U8 = 0;
  layoutId: U8 = NODE_LAYOUT_NONE;
  painter: U8 = 0;
  hitKind: U8 = 0;
  flags: U16 = NF_VISIBLE;

  id: U16 = 0;
  parent: i16 = NO_NODE;
  firstChild: i16 = NO_NODE;
  lastChild: i16 = NO_NODE;
  nextSibling: i16 = NO_NODE;
  childCount: i16 = 0;
  modCount: U8 = 0;
  hitSector: i16 = -1;
  hitAction: I32 = 0;

  /* Generic component parameters; the component module documents each tag's
   * words. Eight i32 words cover the widest shipped component (Ring). */
  p0: I32 = 0;
  p1: I32 = 0;
  p2: I32 = 0;
  p3: I32 = 0;
  p4: I32 = 0;
  p5: I32 = 0;
  p6: I32 = 0;
  p7: I32 = 0;
  /* Layout-private word (Ring carousel offset, container scratch). */
  aux: I32 = 0;

  /* Intrinsic size (Q16.16) — used by a leaf and by a container's proposal. */
  iw: I32 = 0;
  ih: I32 = 0;

  /* Outer bounds written by layout (Q16.16). */
  bx: I32 = 0;
  by: I32 = 0;
  bw: I32 = 0;
  bh: I32 = 0;


  /* Hit geometry written by layout from the same rect/band as paint. */
  ha: I32 = 0;
  hb: I32 = 0;
  hc: I32 = 0;
  hd: I32 = 0;
  he: I32 = 0;
  hf: I32 = 0;

  /* UTF-8 label bytes for text/ring-sector nodes; assigned once at build. */
  text: Uint8Array = EMPTY_TEXT;

  mods: StaticArray<Modifier> = EMPTY_MODS;
}

export class NodePool {
  capacity: i32 = NODE_POOL_MAX;
  nodes: StaticArray<ViewNode> = new StaticArray<ViewNode>(NODE_POOL_MAX);
  count: i32 = 0;
  /* Counters make the cache reuse observable without a hidden closure. */
  layoutRuns: i32 = 0;
  layoutReuses: i32 = 0;
  paintRuns: i32 = 0;
  paintReuses: i32 = 0;
  refusal: i32 = 0;

  constructor(capacity: i32 = NODE_POOL_MAX) {
    const cap: i32 = capacity < 1 ? 1 : capacity;
    this.capacity = cap;
    if (cap != NODE_POOL_MAX) this.nodes = new StaticArray<ViewNode>(cap);
  }

  alloc(kind: U8, tag: U8, layer: I32): i16 {
    if (this.count >= this.capacity) {
      this.refusal = -1;
      return NO_NODE;
    }
    const n = new ViewNode();
    const id = <i16>this.count;
    n.id = <u16>this.count;
    n.kind = kind;
    n.tag = tag;
    n.layer = <U8>layer;
    this.nodes[this.count] = n;
    this.count += 1;
    return id;
  }

  addChild(parent: i16, kind: U8, tag: U8, layer: I32): i16 {
    const child = this.alloc(kind, tag, layer);
    if (child < 0 || parent < 0 || parent >= this.count) return child;
    this.appendChild(parent, child);
    return child;
  }

  appendChild(parent: i16, child: i16): void {
    if (parent < 0 || parent >= this.count || child < 0 || child >= this.count) return;
    const p = this.nodes[<i32>parent];
    const c = this.nodes[<i32>child];
    c.parent = parent;
    c.nextSibling = NO_NODE;
    if (p.lastChild < 0) {
      p.firstChild = child;
      p.lastChild = child;
    } else {
      this.nodes[<i32>p.lastChild].nextSibling = child;
      p.lastChild = child;
    }
    p.childCount += 1;
  }

  nodeAt(id: i16): ViewNode {
    return this.nodes[<i32>id];
  }

  /** Add one modifier descriptor to a node's bounded chain. Returns 0 on
   * success or LAYOUT_MODIFIER_LIMIT for a ninth (the chain is unchanged). */
  addModifier(id: i16, kind: I32, a: I32 = 0, b: I32 = 0,
              c: I32 = 0, d: I32 = 0, e: I32 = 0): i32 {
    if (id < 0 || id >= this.count) return LAYOUT_MODIFIER_LIMIT;
    const n = this.nodes[<i32>id];
    if (<i32>n.modCount >= MODIFIER_LIMIT) return LAYOUT_MODIFIER_LIMIT;
    if (n.modCount == 0) n.mods = new StaticArray<Modifier>(MODIFIER_LIMIT);
    const m = new Modifier();
    m.set(kind, a, b, c, d, e);
    n.mods[<i32>n.modCount] = m;
    n.modCount += 1;
    return 0;
  }

  modifierAt(n: ViewNode, index: i32): Modifier {
    return n.mods[<i32>index];
  }

  isVisible(n: ViewNode): bool {
    return (n.flags & NF_VISIBLE) != 0;
  }

  /** Count modifiers of a given phase on a node (used by render/layout). */
  countPhase(n: ViewNode, phase: i32): i32 {
    let count = 0;
    for (let i = 0; i < <i32>n.modCount; i++) {
      if (modifierPhase(n.mods[<i32>i].kind) == phase) count++;
    }
    return count;
  }
}


/* Every .animation(curve, ticks, slot) claims one explicit core motion slot
 * (0 or 1). A slot outside 0..1, a repeated slot (a third tween) or more
 * than two simultaneous animations is the named refusal. Pure scan: the same
 * tree always answers the same code and no state is allocated. */
export function validateMotionSlots(pool: NodePool): i32 {
  let mask = 0;
  for (let i = 0; i < pool.count; i++) {
    const n = pool.nodes[i];
    for (let k = 0; k < <i32>n.modCount; k++) {
      const m = n.mods[k];
      if (m.kind != MOD_ANIMATION) continue;
      const slot = m.c;
      if (slot < 0 || slot >= MOTION_SLOTS_MAX) return LAYOUT_MOTION_SLOT_LIMIT;
      const bit = 1 << slot;
      if ((mask & bit) != 0) return LAYOUT_MOTION_SLOT_LIMIT;
      mask |= bit;
    }
  }
  return 0;
}
