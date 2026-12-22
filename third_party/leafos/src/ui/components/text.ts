/* text.ts — Text / Label and AlongArc text.
 *
 * Text / Label
 *   Owns: a UTF-8 glyph run, its align and its ink slot; the shell label reads
 *         the generated host label bytes (world.bytes/labelLen/labelAt), a
 *         static label reads node.text.
 *   Does not own: the glyph outlines or metrics (sepia/host), layout of the
 *         run's neighbours, or a second text buffer.
 *   States: none.
 *   Hit region: none — labels are not tap targets.
 *   Layer slot: text.
 *   Environment keys: fg, accent, em, font, align, tracking. Per-view node
 *         p0 = size (em px), p1 = x px, p2 = y px, p3 = ink slot
 *         (0 TEXT, 1 BASE, 2 SELECTION).
 *   AlongArc: the same run with a BAM16 angle; layout.AlongArc verifies the
 *         label width fits its chord (LAYOUT_ARC_TOO_WIDE).
 */
import { Graphics, CENTRE, LEFT } from "../../graphics";
import { World, TOKEN_SELECTION } from "../../world";
import { I32, Angle } from "../../types";
import { ViewNode, NodePool, NF_VISIBLE } from "../node";
import { Environment, envR, envG, envB, envA } from "../env";

export const TEXT_SHELL_LABEL: I32 = 0;
export const TEXT_STATIC: I32 = 1;

function inkOf(env: Environment, slot: I32): I32 {
  if (slot == 1) return env.bg;
  if (slot == 2) return env.accent;
  return env.fg;
}

export function paintText(g: Graphics, world: World, tick: I32,
                          pool: NodePool, node: ViewNode,
                          env: Environment): void {
  if ((node.flags & NF_VISIBLE) == 0) return;
  const x: I32 = node.p1;
  const y: I32 = node.p2;
  const size: I32 = node.p0 > 0 ? node.p0 : env.em;
  if (node.tag == 14 /* TAG_LABEL */ || node.text.length == 0) {
    /* Shell label: bytes stay in the host-written buffer; a missing label or
     * a hidden MENU gate draws nothing. */
    if (world.labelLen <= 0 || world.layer(1 /* LAYER_TEXT gate */) == 0) return;
    const ink = inkOf(env, node.p3);
    g.text(world.bytes, x, y, size, world.labelLen, 0,
           g.color(envR(ink), envG(ink), envB(ink), envA(ink)), world.labelAt);
    return;
  }
  const ink = inkOf(env, node.p3);
  g.text(node.text, x, y, size, node.text.length, 0,
         g.color(envR(ink), envG(ink), envB(ink), envA(ink)));
}

export function paintLabel(g: Graphics, world: World, tick: I32,
                           pool: NodePool, node: ViewNode,
                           env: Environment): void {
  paintText(g, world, tick, pool, node, env);
}

/* AlongArc run: the node carries its BAM16 angle in p0 (rotation), and the
 * anchor in p1/p2; layout.AlongArc checked the chord width before paint. */
export function paintArcText(g: Graphics, world: World, tick: I32,
                             pool: NodePool, node: ViewNode,
                             env: Environment): void {
  if ((node.flags & NF_VISIBLE) == 0 || node.text.length == 0) return;
  const angle: Angle = node.p0;
  const x: I32 = node.p1;
  const y: I32 = node.p2;
  const size: I32 = node.p3 > 0 ? node.p3 : env.em;
  const ink = inkOf(env, node.p4);
  g.textAlign(CENTRE);
  g.text(node.text, x, y, size, node.text.length, angle,
         g.color(envR(ink), envG(ink), envB(ink), envA(ink)));
  g.textAlign(LEFT);
}
