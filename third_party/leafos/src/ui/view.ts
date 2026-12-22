/* view.ts — the declarative view spec a page builds once at init.
 *
 * A ViewSpec owns one bounded NodePool, one LayoutCache, one HitTester and a
 * small painter-slot table. A page constructs its spec in its constructor
 * (built once at module init from the generated PAGES table): no node, cache
 * entry, hit record or painter slot is allocated during a presentation.
 *
 * `.environment(key, value)` is a MOD_ENVIRONMENT entry on a node: the layout
 * and render walks push it on entry to that node's subtree and pop it on exit.
 * `invalidate()` bumps the layout epoch; render reuses cached bounds when the
 * epoch is unchanged.
 */
import { I32, U8, U16 } from "../types";
import { Graphics } from "../graphics";
import { World } from "../world";
import { Environment, EnvironmentStack, ENV } from "./env";
import {
  ViewNode, NodePool, NODE_POOL_MAX, NODE_CONTAINER, TAG_NONE,
  NF_VISIBLE
} from "./node";
import { LayoutCache, LAYOUT_CACHE } from "./layout";
import { HitTester, HitMatch } from "./hit";

/* A stateful painter (ProgressRing, a page's motion bar) implements this and
 * is registered in a ViewSpec. Stateless components are dispatched by tag in
 * render.ts without a painter slot. */
export interface Painter {
  paint(g: Graphics, world: World, tick: I32, pool: NodePool,
        node: ViewNode, env: Environment): void;
}

class NoopPainter implements Painter {
  paint(g: Graphics, world: World, tick: I32, pool: NodePool,
        node: ViewNode, env: Environment): void {}
}
const NOOP_PAINTER: NoopPainter = new NoopPainter();
export const PAINTER_SLOTS: I32 = 5;
let VIEW_COUNTER: u32 = 0;

export class ViewSpec {
  readonly pool: NodePool;
  readonly cache: LayoutCache = LAYOUT_CACHE;
  readonly hit: HitTester = new HitTester();
  readonly env: EnvironmentStack = ENV;
  readonly root: i16;
  epoch: u32 = 1;
  private viewId: u32 = 0;
  private readonly painters: StaticArray<Painter>;
  private painterCount: I32 = 0;

  constructor(capacity: I32 = NODE_POOL_MAX) {
    VIEW_COUNTER += 1;
    this.viewId = VIEW_COUNTER;
    this.epoch = (VIEW_COUNTER << 8) | 1;
    this.pool = new NodePool(capacity);
    this.painters = new StaticArray<Painter>(PAINTER_SLOTS);
    for (let i = 0; i < PAINTER_SLOTS; i++) this.painters[i] = NOOP_PAINTER;
    this.root = this.pool.alloc(NODE_CONTAINER, TAG_NONE, 0);
  }

  node(id: i16): ViewNode { return this.pool.nodeAt(id); }
  alloc(kind: U8, tag: U8, layer: I32): i16 {
    return this.pool.alloc(kind, tag, layer);
  }
  addChild(parent: i16, kind: U8, tag: U8, layer: I32): i16 {
    return this.pool.addChild(parent, kind, tag, layer);
  }
  addModifier(id: i16, kind: I32, a: I32 = 0, b: I32 = 0,
              c: I32 = 0, d: I32 = 0, e: I32 = 0): i32 {
    return this.pool.addModifier(id, kind, a, b, c, d, e);
  }
  /** Register a stateful painter; returns slot 1..PAINTER_SLOTS-1, or 0 for
   * a full table (the node then draws nothing rather than allocating). */
  addPainter(p: Painter): U8 {
    if (this.painterCount + 1 >= PAINTER_SLOTS) return 0;
    this.painterCount += 1;
    this.painters[this.painterCount] = p;
    return <u8>this.painterCount;
  }
  painterAt(slot: U8): Painter {
    if (slot < 1 || <i32>slot > this.painterCount) return NOOP_PAINTER;
    return this.painters[slot];
  }

  /** Invalidate the layout cache (environment metric or declaration change). */
  invalidate(): void {
    this.cache.invalidate();
    this.epoch = (this.viewId << 8) | ((this.epoch + 1) & 0xff);
  }

  /* Convenience lookups over the recorded hit records. */
  hitTest(angleBam16: I32, radiusQ16: I32): HitMatch {
    return this.hit.hitTest(this.pool, angleBam16, radiusQ16);
  }
  hitTestRow(yQ16: I32): HitMatch {
    return this.hit.hitTestRow(this.pool, yQ16);
  }
  hitTestTile(xQ16: I32, yQ16: I32): HitMatch {
    return this.hit.hitTestTile(this.pool, xQ16, yQ16);
  }
  hitTestPoint(xQ16: I32, yQ16: I32): HitMatch {
    return this.hit.hitTestPoint(this.pool, xQ16, yQ16);
  }
}
