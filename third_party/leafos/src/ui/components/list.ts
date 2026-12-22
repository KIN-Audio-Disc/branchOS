/* list.ts — List and Row.
 *
 * List
 *   Owns: the fixed list modes (playlist, history, settings), placing each
 *         declared row at its own band centre/radius inside the panel, and
 *         painting rows in order (same op order as the shipped loops).
 *   Does not own: the row declarations (pages keep ROWS as the single source),
 *         the selection/nav decision (core state), or the shell gates.
 *   States: none; selection/pack count/gates are read from World.
 *   Hit region: each child row gets HIT_ROW with |y - cy| <= r from ListLayout;
 *         no second geometry pass.
 *   Layer slot: page (rows inherit the list's page layer).
 *   Environment keys: accent, bg, fg, radiusCorner; node p0 = mode,
 *         p1..p6 = mode geometry (see ListLayout).
 *
 * Row
 *   Owns: one painted band/marker/toggle row. It is a child of List and is
 *   marked NF_NO_PAINT; List paints it through paintRow so the op order stays
 *   one loop. Hit region: the row band. Layer: page.
 */
import { Graphics } from "../../graphics";
import { World, TOKEN_SELECTION } from "../../world";
import { I32, Slot } from "../../types";
import { ViewNode, NodePool, NO_NODE, NF_NO_PAINT } from "../node";
import { Environment, envR, envG, envB } from "../env";
import {
  LIST_MODE_PLAYLIST, LIST_MODE_HISTORY, LIST_MODE_SETTINGS
} from "../layout";

function fillPacked(g: Graphics, env: Environment, packed: I32, alpha: I32): void {
  g.fill(g.color(envR(packed), envG(packed), envB(packed), alpha));
}

/* Paint one row of a List. The row's declared geometry is in the laid-out
 * bounds; p0 is the cy or gate slot the mode uses. */
export function paintRow(g: Graphics, world: World, env: Environment,
                         list: ViewNode, row: ViewNode, index: I32): void {
  const mode = list.p0;
  const bx = row.bx >> 16;
  const by = row.by >> 16;
  const bw = row.bw >> 16;
  const bh = row.bh >> 16;
  if (mode == LIST_MODE_PLAYLIST) {
    const selected = index == <i32>world.selection;
    const c = selected ? env.accent : env.fg;
    fillPacked(g, env, c, 255);
    g.rect(bx, by, bw, bh, list.p3);
    return;
  }
  if (mode == LIST_MODE_HISTORY) {
    const packs: I32 = <i32>world.packCount;
    const shown: I32 = packs < list.childCount ? packs : <i32>list.childCount;
    if (index >= shown) return;
    fillPacked(g, env, env.accent, 255);
    const cx = bx + (bw >> 1);
    const cy = by + (bh >> 1);
    g.circle(cx, cy, bw);
    return;
  }
  /* SETTINGS: one Toggle row per layer gate; the on state adds the pip. */
  const gate: Slot = <Slot>row.p0;
  const on: bool = world.layer(gate) != 0;
  fillPacked(g, env, on ? env.accent : env.bg, 255);
  g.rect(bx, by, bw, bh, list.p3);
  if (on) {
    fillPacked(g, env, env.fg, 255);
    const pipX = bx + bw - 20;
    const pipY = by + (bh >> 1);
    g.circle(pipX, pipY, 14);
  }
}

export function paintList(g: Graphics, world: World, tick: I32,
                          pool: NodePool, node: ViewNode,
                          env: Environment): void {
  let childId = node.firstChild;
  let i = 0;
  while (childId != NO_NODE) {
    const child = pool.nodeAt(childId);
    paintRow(g, world, env, node, child, i);
    childId = child.nextSibling;
    i += 1;
  }
}

/* List children are painted by their list; this keeps the flag explicit at
 * the place the child is created. */
export function markRowChild(row: ViewNode): void {
  row.flags |= NF_NO_PAINT;
}
