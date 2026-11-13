/* pen.c — lk_pen: the pen as wire state (see include/leafos/leafos_pen.h).
 *
 * One TU, and deliberately one of the smallest in the tree: every entry point
 * is a call to the generated emitter for the op that means the thing. There is
 * no geometry here, no colour conversion, no clamp, no predicate and no
 * rasterising — the executor (gyrfalcon src/ops_exec.c) is the reader of these
 * bytes, and the callers of c_ring / c_arc / c_ellipse / c_polygon it makes are
 * what produce pixels. A pen that computed anything here would be the second
 * vocabulary this item was blocked on.
 *
 * THE ONLY STATE is the stroke mirror, and its reason is written at WEIGHT in
 * the header: the wire's `stroke` carries colour AND weight, so a weight-only
 * setter has to compose one op from a remembered colour. push/pop save and
 * restore the mirror in LOCKSTEP with the ops they emit (same accept/refuse
 * rule as c_state_push / c_state_pop: past LK_COLOR_STATE_MAX the canvas
 * stores nothing, so the mirror must store nothing either).
 *
 * Determinism / hygiene (§2, I2, I4): integer only, no float, no libm, no
 * malloc, no clock, no static mutable state. The caller owns the pen, the
 * writer owns the arena, and the same sequence emits the same bytes.
 */
#include "leafos_pen.h"

#include "gyrfalcon.h" /* GFX_STATE_MAX — the canvas' scope depth */

_Static_assert(LK_PEN_SCOPE_MAX == GFX_STATE_MAX,
               "the pen's mirror must be exactly as deep as the wire's state "
               "stack: a shallower mirror would restore a stroke colour the "
               "canvas had already moved past, and a deeper one would remember "
               "a scope the canvas refused");

void lk_pen_init(lk_sketch_pen *pen, gfx_op_writer *writer) {
  int i;
  if (pen == 0)
    return;
  pen->writer = writer;
  /* THE CANVAS' DEFAULT PEN, verbatim (gyrfalcon_color.h lk_pen: "FILL ON,
   * STROKE OFF", colours RGB565 0, weight 0). No op is emitted for it: the
   * wire's reader already starts here, and a `fill 0` / `no_stroke` pair at
   * init would be bytes that say what the reader already knows. */
  pen->stroke_colour = 0u;
  pen->stroke_weight = 0u;
  pen->stroke_on = 0u;
  pen->depth = 0u;
  for (i = 0; i < LK_PEN_SCOPE_MAX; i++) {
    pen->saved[i].stroke_colour = 0u;
    pen->saved[i].stroke_weight = 0u;
    pen->saved[i].stroke_on = 0u;
  }
}

int lk_pen_fill(lk_sketch_pen *pen, uint16_t colour565) {
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  /* The fill is not mirrored: no verb in this kit reads it back, so there is
   * nothing here to keep in step with the wire. `push`/`pop` still restore it —
   * the CANVAS does that, on the reader's side of the wire. */
  return gfx_emit_fill(pen->writer, colour565);
}

int lk_pen_no_fill(lk_sketch_pen *pen) {
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  return gfx_emit_no_fill(pen->writer);
}

int lk_pen_stroke(lk_sketch_pen *pen, uint16_t colour565, uint8_t weight) {
  int rc;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  rc = gfx_emit_stroke(pen->writer, colour565, weight);
  /* Mirrored only on a committed emit: a dropped op must not move the mirror,
   * or a later weight() would compose a colour the frame does not carry. */
  if (rc == GFX_OP_OK) {
    pen->stroke_colour = colour565;
    pen->stroke_weight = weight;
    pen->stroke_on = 1u;
  }
  return rc;
}

int lk_pen_no_stroke(lk_sketch_pen *pen) {
  int rc;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  rc = gfx_emit_no_stroke(pen->writer);
  if (rc == GFX_OP_OK)
    pen->stroke_on = 0u; /* colour and weight are KEPT on the wire */
  return rc;
}

int lk_pen_rgb888(lk_sketch_pen *pen, uint8_t which, uint8_t r, uint8_t g, uint8_t b) {
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  /* Straight through, in the wire's own field order (which, r, g, b) — see the
   * declaration in leafos_pen.h for why the order is the table's. NOTHING is
   * converted here, and that is the whole reason the op exists: the pin's pen
   * stores r/g/b channels (gyrfalcon_color.h lk_pen, c_pen_set_rgb888), so an
   * 8-bit token reaches the paint with nothing rounded off it. Emitting the
   * 565 widening of a token instead would be the quantisation this exists to
   * avoid.
   *
   * NOTHING IS COMPOSED AND NOTHING IS MIRRORED, and both halves of that are
   * the wire's rule rather than a simplification here:
   *
   *  - not composed: no verb in this kit folds a colour into another op, and
   *    an arbitrary triple has no 565 word to fold it into (it is exactly the
   *    colours a 565 word cannot express that need this op).
   *  - not mirrored: the stroke mirror holds the WIRE's u16 colour (WEIGHT in
   *    the header) and a triple is not one. The consequence is real and NAMED
   *    at the declaration — a lk_pen_weight() after an 8-bit stroke ink
   *    re-emits `stroke` with the mirrored word and overwrites it — and the
   *    pen-rgb888 gate measures that overwrite instead of describing it.
   *
   * `which` is NOT checked against the LK_PEN_INK_* pair: an out-of-pair value
   * is EMITTED, then refused by the executor (counted and named), exactly as
   * every other argument in this file is treated. A wrapper that answered -1
   * without calling the core is how a refusal that did not exist once got
   * documented. */
  return gfx_emit_pen_rgb888(pen->writer, which, r, g, b);
}

int lk_pen_weight(lk_sketch_pen *pen, uint8_t weight) {
  int rc;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  /* One op, because there is no weight-only wire op: stroke(colour, w) means
   * exactly this when the stroke is already on. */
  rc = gfx_emit_stroke(pen->writer, pen->stroke_colour, weight);
  if (rc != GFX_OP_OK)
    return rc;
  pen->stroke_weight = weight;
  if (pen->stroke_on != 0u)
    return GFX_OP_OK;
  /* The stroke was OFF, and a `stroke` op turns it ON (c_pen_stroke). A weight
   * change must not do that, so the enable bit is put back. The colour and the
   * weight the stroke op just wrote are what the reader keeps — exactly the
   * "kept, ready for the next stroke op" rule of no_stroke. */
  rc = gfx_emit_no_stroke(pen->writer);
  return rc;
}

int lk_pen_alpha(lk_sketch_pen *pen, uint8_t alpha) {
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  /* Emitted as-is: the wire's field IS a u8, so the whole domain is
   * representable and there is nothing to clamp or to refuse here (unlike
   * c_pen_set_alpha, whose int argument needs one). Nothing is mirrored — no
   * verb in this kit composes an alpha into another op, so there is no
   * "next op" for it to go stale in; push/pop carry it on the canvas' side. */
  return gfx_emit_pen_alpha(pen->writer, alpha);
}

int lk_pen_push(lk_sketch_pen *pen) {
  int rc;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  /* Emitted FIRST and unconditionally: the canvas, not this kit, owns the
   * depth decision, and the executor counts a ninth push as state_refused. */
  rc = gfx_emit_push(pen->writer);
  if (rc != GFX_OP_OK)
    return rc;
  if (pen->depth < (uint8_t)LK_PEN_SCOPE_MAX) {
    pen->saved[pen->depth].stroke_colour = pen->stroke_colour;
    pen->saved[pen->depth].stroke_weight = pen->stroke_weight;
    pen->saved[pen->depth].stroke_on = pen->stroke_on;
    pen->depth++;
  }
  return GFX_OP_OK;
}

int lk_pen_pop(lk_sketch_pen *pen) {
  int rc;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  rc = gfx_emit_pop(pen->writer);
  if (rc != GFX_OP_OK)
    return rc;
  /* Below the frame base: the canvas refuses the pop and counts
   * state_underflow, and it restores nothing — so neither does the mirror. */
  if (pen->depth > 0u) {
    pen->depth--;
    pen->stroke_colour = pen->saved[pen->depth].stroke_colour;
    pen->stroke_weight = pen->saved[pen->depth].stroke_weight;
    pen->stroke_on = pen->saved[pen->depth].stroke_on;
  }
  return GFX_OP_OK;
}

int lk_pen_ring(lk_sketch_pen *pen, int16_t cx, int16_t cy, uint16_t r) {
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  return gfx_emit_ring(pen->writer, cx, cy, r);
}

int lk_pen_arc(lk_sketch_pen *pen, int16_t cx, int16_t cy, uint16_t r, uint16_t ang0_bam,
               uint16_t ang1_bam) {
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  return gfx_emit_arc(pen->writer, cx, cy, r, ang0_bam, ang1_bam);
}

int lk_pen_ellipse(lk_sketch_pen *pen, int16_t cx, int16_t cy, uint16_t rx, uint16_t ry) {
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  return gfx_emit_ellipse(pen->writer, cx, cy, rx, ry);
}

int lk_pen_polygon(lk_sketch_pen *pen, const int16_t *xy, uint8_t count) {
  /* The wire records are i16 x + i16 y, little-endian, written through
   * gfxi_put_i16 — the wire is never produced by casting a struct at a buffer
   * (gyrfalcon_ops.h), and a caller's int16 array is host-endian. The buffer is
   * exactly the count's whole domain (C_POLY_MAX_VERTICES, the u8 ceiling), so
   * no representable count overflows it and no count is truncated. Size and
   * shape match the executor's own copy (src/ops_exec.c GFX_OP_POLYGON). */
  uint8_t verts[4u * C_POLY_MAX_VERTICES];
  unsigned i;
  unsigned n;

  if (pen == 0)
    return GFX_OP_BAD_ARG;
  if (xy == 0) {
    /* The emitter's own refusal (NULL blob, nonzero length) — not a rule made
     * up here, and not a segfault either. */
    return gfx_emit_polygon(pen->writer, count, 0);
  }
  n = (unsigned)count;
  for (i = 0u; i < n; i++) {
    gfxi_put_i16(&verts[4u * i], xy[2u * i]);
    gfxi_put_i16(&verts[4u * i + 2u], xy[2u * i + 1u]);
  }
  return gfx_emit_polygon(pen->writer, count, verts);
}
