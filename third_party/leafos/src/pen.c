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

static lk_pen_style_v6 pen_default(void) {
  lk_pen_style_v6 st;
  st.mask = (uint8_t)LK_STYLE_FILL_ON;
  st.fill_r = 0u; st.fill_g = 0u; st.fill_b = 0u; st.fill_a = 255u;
  st.stroke_r = 0u; st.stroke_g = 0u; st.stroke_b = 0u; st.stroke_a = 255u;
  st.text_r = 0u; st.text_g = 0u; st.text_b = 0u; st.text_a = 255u;
  st.stroke_weight = 0u;
  st.text_stroke_weight = 0u;
  st.cap = (uint8_t)LK_CAP_BUTT;
  st.join = (uint8_t)LK_JOIN_MITER;
  st.blend = (uint8_t)LK_BLEND_SRC_OVER;
  return st;
}

static int emit_style(lk_sketch_pen *pen) {
  if (pen == 0 || pen->writer == 0)
    return GFX_OP_BAD_ARG;
  if ((pen->style.mask & (uint8_t)~LK_STYLE_MASK_KNOWN) != 0u)
    return GFX_OP_BAD_ARG;
  if (pen->style.blend == (uint8_t)LK_BLEND_SRC ||
      pen->style.blend == (uint8_t)LK_BLEND_SRC_IN ||
      pen->style.blend > (uint8_t)LK_BLEND_MAX ||
      pen->style.cap > (uint8_t)LK_CAP_MAX ||
      pen->style.join > (uint8_t)LK_JOIN_MAX)
    return GFX_OP_BAD_ARG;
  return gfx_emit_style(pen->writer, pen->style.mask,
                        pen->style.fill_r, pen->style.fill_g,
                        pen->style.fill_b, pen->style.fill_a,
                        pen->style.stroke_r, pen->style.stroke_g,
                        pen->style.stroke_b, pen->style.stroke_a,
                        pen->style.text_r, pen->style.text_g,
                        pen->style.text_b, pen->style.text_a,
                        pen->style.stroke_weight, pen->style.text_stroke_weight,
                        pen->style.cap, pen->style.join, pen->style.blend);
}

void lk_pen_init(lk_sketch_pen *pen, gfx_op_writer *writer) {
  int i;
  if (pen == 0)
    return;
  pen->writer = writer;
  pen->style = pen_default();
  pen->depth = 0u;
  for (i = 0; i < LK_PEN_SCOPE_MAX; i++)
    pen->saved[i] = pen_default();
}

int lk_pen_style_apply(lk_sketch_pen *pen) { return emit_style(pen); }

int lk_pen_style_fill(lk_sketch_pen *pen, lk_rgba ink) {
  int rc;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  pen->style.fill_r = ink.r; pen->style.fill_g = ink.g;
  pen->style.fill_b = ink.b; pen->style.fill_a = ink.a;
  pen->style.mask = (uint8_t)(pen->style.mask | LK_STYLE_FILL_ON);
  rc = emit_style(pen);
  if (rc != GFX_OP_OK)
    pen->style = pen->saved[0];
  return rc;
}

int lk_pen_style_stroke(lk_sketch_pen *pen, lk_rgba ink, uint8_t weight) {
  int rc;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  pen->style.stroke_r = ink.r; pen->style.stroke_g = ink.g;
  pen->style.stroke_b = ink.b; pen->style.stroke_a = ink.a;
  pen->style.stroke_weight = weight;
  pen->style.mask = (uint8_t)(pen->style.mask | LK_STYLE_STROKE_ON);
  rc = emit_style(pen);
  if (rc != GFX_OP_OK)
    pen->style = pen_default();
  return rc;
}

int lk_pen_style_text(lk_sketch_pen *pen, lk_rgba ink) {
  int rc;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  pen->style.text_r = ink.r; pen->style.text_g = ink.g;
  pen->style.text_b = ink.b; pen->style.text_a = ink.a;
  pen->style.mask = (uint8_t)(pen->style.mask | LK_STYLE_FILL_ON);
  rc = emit_style(pen);
  if (rc != GFX_OP_OK)
    pen->style = pen_default();
  return rc;
}

int lk_pen_style_blend(lk_sketch_pen *pen, uint8_t blend) {
  int rc;
  uint8_t old;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  old = pen->style.blend;
  pen->style.blend = blend;
  rc = emit_style(pen);
  if (rc != GFX_OP_OK)
    pen->style.blend = old;
  return rc;
}

int lk_pen_style_cap_join(lk_sketch_pen *pen, uint8_t cap, uint8_t join) {
  int rc;
  uint8_t old_cap = pen->style.cap;
  uint8_t old_join = pen->style.join;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  pen->style.cap = cap;
  pen->style.join = join;
  rc = emit_style(pen);
  if (rc != GFX_OP_OK) {
    pen->style.cap = old_cap;
    pen->style.join = old_join;
  }
  return rc;
}

int lk_pen_fill(lk_sketch_pen *pen, uint16_t colour565) {
  return lk_pen_style_fill(pen, gfx_rgb565_to_rgba(colour565));
}

int lk_pen_no_fill(lk_sketch_pen *pen) {
  int rc;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  pen->style.mask = (uint8_t)(pen->style.mask & (uint8_t)~LK_STYLE_FILL_ON);
  rc = emit_style(pen);
  if (rc != GFX_OP_OK)
    pen->style.mask = (uint8_t)(pen->style.mask | LK_STYLE_FILL_ON);
  return rc;
}

int lk_pen_stroke(lk_sketch_pen *pen, uint16_t colour565, uint8_t weight) {
  return lk_pen_style_stroke(pen, gfx_rgb565_to_rgba(colour565), weight);
}

int lk_pen_no_stroke(lk_sketch_pen *pen) {
  int rc;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  pen->style.mask = (uint8_t)(pen->style.mask & (uint8_t)~LK_STYLE_STROKE_ON);
  rc = emit_style(pen);
  if (rc != GFX_OP_OK)
    pen->style.mask = (uint8_t)(pen->style.mask | LK_STYLE_STROKE_ON);
  return rc;
}

int lk_pen_rgb888(lk_sketch_pen *pen, uint8_t which, uint8_t r, uint8_t g, uint8_t b) {
  uint8_t old_r, old_g, old_b;
  int rc;
  if (pen == 0 || which > (uint8_t)LK_PEN_INK_STROKE)
    return GFX_OP_BAD_ARG;
  if (which == (uint8_t)LK_PEN_INK_FILL) {
    old_r = pen->style.fill_r; old_g = pen->style.fill_g; old_b = pen->style.fill_b;
    pen->style.fill_r = r; pen->style.fill_g = g; pen->style.fill_b = b;
    rc = emit_style(pen);
    if (rc != GFX_OP_OK) {
      pen->style.fill_r = old_r; pen->style.fill_g = old_g; pen->style.fill_b = old_b;
    }
    return rc;
  }
  old_r = pen->style.stroke_r; old_g = pen->style.stroke_g; old_b = pen->style.stroke_b;
  pen->style.stroke_r = r; pen->style.stroke_g = g; pen->style.stroke_b = b;
  rc = emit_style(pen);
  if (rc != GFX_OP_OK) {
    pen->style.stroke_r = old_r; pen->style.stroke_g = old_g; pen->style.stroke_b = old_b;
  }
  return rc;
}

int lk_pen_weight(lk_sketch_pen *pen, uint8_t weight) {
  int rc;
  uint8_t old = pen->style.stroke_weight;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  pen->style.stroke_weight = weight;
  rc = emit_style(pen);
  if (rc != GFX_OP_OK)
    pen->style.stroke_weight = old;
  return rc;
}

int lk_pen_alpha(lk_sketch_pen *pen, uint8_t alpha) {
  int rc;
  lk_pen_style_v6 old = pen->style;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  /* v6 has per-ink alpha: one setter applies the caller's coverage to all
   * three inks, never to a shared pen byte. */
  pen->style.fill_a = alpha;
  pen->style.stroke_a = alpha;
  pen->style.text_a = alpha;
  rc = emit_style(pen);
  if (rc != GFX_OP_OK)
    pen->style = old;
  return rc;
}

int lk_pen_push(lk_sketch_pen *pen) {
  int rc;
  if (pen == 0)
    return GFX_OP_BAD_ARG;
  rc = gfx_emit_push(pen->writer);
  if (rc != GFX_OP_OK)
    return rc;
  if (pen->depth < (uint8_t)LK_PEN_SCOPE_MAX) {
    pen->saved[pen->depth] = pen->style;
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
  if (pen->depth > 0u) {
    pen->depth--;
    pen->style = pen->saved[pen->depth];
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
