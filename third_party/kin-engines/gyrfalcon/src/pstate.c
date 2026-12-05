/* pstate.c — canvas state: the pen and the bounded push/pop scope stack.
 *
 * The canvas half of the wire's pen and scope state (ops/ops.json: push, pop,
 * fill, no_fill, stroke, no_stroke, pen_alpha, pen_rgb888, and the draws that
 * CONSUME the pen, ring/arc). Mirrors clip.c deliberately: the canvas owns the
 * storage and the verbs, the executor owns the counting and the frame base,
 * and neither invents a second mechanism beside the other.
 *
 *   clip.c            pstate.c
 *   ----------------- --------------------
 *   c_clip_push       c_state_push    (save)
 *   c_clip_pop        c_state_pop     (restore)
 *   LK_COLOR_CLIP_MAX LK_COLOR_STATE_MAX   (8, both == the shared GFX_*_MAX)
 *   clip_depth        state_depth
 *   clip_unwound      state_unwound   (counted in src/ops_exec.c)
 *
 * One deliberate difference, argued at c_state_push/c_state_pop in
 * gyrfalcon_color.h: an over-deep CLIP push is accepted and stores nothing
 * (a deeper clip can only ever be looser), while an over-deep STATE push is
 * REFUSED — a scope is a pair, so an accepted ninth push is indistinguishable
 * from the eighth on the single pop that follows it.
 *
 * Not a draw: nothing here writes a pixel or touches `gfx_ops`, exactly like
 * c_clip_push/c_clip_pop/c_blend_mode. Integer-only, allocation-free,
 * freestanding (no float, no heap, no clock — kin-engines/AGENTS.md §2).
 */
#include "gyrfalcon_ops.h" /* gfx_rgb565_to_rgba/from_rgba: the ONE wire-colour
                            * conversion, used by the legacy 565 setters below
                            * and by the 565 view of the stored channels. */

/* The state stack saves the clip rect, so it can never nest deeper than the
 * clip stack it has to restore. Same shape as ccanvas.c's clip assertion. */
_Static_assert(LK_COLOR_STATE_MAX == GFX_STATE_MAX,
               "state-scope capacity must match GFX_STATE_MAX");
_Static_assert(LK_COLOR_STATE_MAX >= 1, "a zero-capacity state stack is not a stack");

/* ---- The pen -----------------------------------------------------------
 *
 * THE PEN STORES 8-BIT CHANNELS (lk_pen), so the ink a pen-consuming draw
 * paints is the colour a producer set, bit for bit. There are two ways in and
 * they are deliberately NOT two authorities:
 *
 *   `fill` / `stroke` (u16 RGB565, the frozen legacy payloads) are widened to
 *   channels ONCE, here, by the same gfx_rgb565_to_rgba the paint path called
 *   before the pen stored channels — so a legacy frame is byte-identical, and
 *   565 -> channels -> 565 is an exact identity (gfx_rgb565_to_rgba's widening
 *   reproduces its own high bits for all 65,536 words), which is why
 *   c_pen_fill_colour still answers the word it was handed.
 *
 *   `pen_rgb888` (opcode 83) writes the channels DIRECTLY, so an 8-bit palette
 *   token cannot be quantised on the way to the panel. That path exists
 *   because 565 is lossy relative to its source: leafOS's SELECTION token
 *   (80,140,255) became (82,142,255) through it, and on an RGB222 panel with
 *   error diffusion that moved 5,322 work-buffer bytes and 84 panel bytes.
 *
 * A colour is kept when its half of the pen is switched off, so a producer can
 * set the ink once and toggle the pen (ops.json `no_fill`: "The fill colour
 * itself is kept, so the next fill op may set only what changed"). */

void c_pen_fill(lk_ccanvas *c, uint16_t colour565) {
  lk_rgba ink;
  if (c == 0)
    return;
  ink = gfx_rgb565_to_rgba(colour565);
  c->pen.fill_r = ink.r;
  c->pen.fill_g = ink.g;
  c->pen.fill_b = ink.b;
  c->pen.fill_on = 1U;
}

void c_pen_no_fill(lk_ccanvas *c) {
  if (c == 0)
    return;
  c->pen.fill_on = 0U;
}

void c_pen_stroke(lk_ccanvas *c, uint16_t colour565, int weight) {
  lk_rgba ink;
  if (c == 0)
    return;
  ink = gfx_rgb565_to_rgba(colour565);
  c->pen.stroke_r = ink.r;
  c->pen.stroke_g = ink.g;
  c->pen.stroke_b = ink.b;
  /* Clamped to the u8 domain the wire carries: not a truncation (the wire's
   * weight is a u8, so nothing representable is lost) and not a "thin
   * default" — 0 stays 0 and draws nothing. */
  if (weight < 0) {
    weight = 0;
  } else if (weight > 255) {
    weight = 255;
  }
  c->pen.stroke_weight = (uint8_t)weight;
  c->pen.stroke_on = 1U;
}

void c_pen_no_stroke(lk_ccanvas *c) {
  if (c == 0)
    return;
  /* Colour and weight are kept, ready for the next stroke op (ops.json
   * `no_stroke`); only the enable bit moves. */
  c->pen.stroke_on = 0U;
}

int lk_stroke_blend_supported(int blend) {
  return blend == 0 || blend == LK_BLEND_SRC_OVER ||
         blend == LK_BLEND_LIGHTER || blend == LK_BLEND_MULTIPLY ||
         blend == LK_BLEND_SCREEN;
}

int c_pen_set_style(lk_ccanvas *c, int cap, int join, int blend) {
  if (c == 0 || cap < 0 || cap > LK_CAP_MAX || join < 0 ||
      join > LK_JOIN_MAX || !lk_stroke_blend_supported(blend))
    return 0;
  /* All-or-nothing: an invalid selector never leaves a half-applied style,
   * and a rejected op is counted and named by the caller. */
  c->pen.stroke_cap = (uint8_t)cap;
  c->pen.stroke_join = (uint8_t)join;
  c->pen.stroke_blend = (uint8_t)blend;
  return 1;
}

int c_pen_stroke_cap(const lk_ccanvas *c) {
  return c == 0 ? 0 : (int)c->pen.stroke_cap;
}

int c_pen_stroke_join(const lk_ccanvas *c) {
  return c == 0 ? 0 : (int)c->pen.stroke_join;
}

int c_pen_stroke_blend(const lk_ccanvas *c) {
  return c == 0 ? 0 : (int)c->pen.stroke_blend;
}

/* The 8-bit colour write (wire opcode 83). `which` is the wire's u8 IS the
 * engine constant (LK_PEN_INK_FILL / LK_PEN_INK_STROKE, gyrfalcon_color.h), so
 * the decode is one field and no mapping table — a second table is a second
 * place to drift. An unknown selector writes NOTHING and returns 0: the caller
 * counts and names it (src/ops_exec.c GFX_OP_PEN_RGB888) rather than letting a
 * colour land on a half of the pen that does not exist. The clamp is to the u8
 * domain the wire carries, so it is not a truncation. NOTHING else is written:
 * this op enables no pen, exactly like pen_alpha (80). */
int c_pen_set_rgb888(lk_ccanvas *c, int which, int r, int g, int b) {
  if (which != LK_PEN_INK_FILL && which != LK_PEN_INK_STROKE)
    return 0;
  if (c == 0)
    return 1; /* validation-only walk (the wire) or a caller with no canvas:
               * the selector is legal, there is simply nothing to write */
  if (r < 0) {
    r = 0;
  } else if (r > 255) {
    r = 255;
  }
  if (g < 0) {
    g = 0;
  } else if (g > 255) {
    g = 255;
  }
  if (b < 0) {
    b = 0;
  } else if (b > 255) {
    b = 255;
  }
  if (which == LK_PEN_INK_FILL) {
    c->pen.fill_r = (uint8_t)r;
    c->pen.fill_g = (uint8_t)g;
    c->pen.fill_b = (uint8_t)b;
  } else {
    c->pen.stroke_r = (uint8_t)r;
    c->pen.stroke_g = (uint8_t)g;
    c->pen.stroke_b = (uint8_t)b;
  }
  return 1;
}

int c_pen_fill_enabled(const lk_ccanvas *c) {
  return (c != 0 && c->pen.fill_on != 0U) ? 1 : 0;
}

int c_pen_stroke_enabled(const lk_ccanvas *c) {
  return (c != 0 && c->pen.stroke_on != 0U) ? 1 : 0;
}

int c_pen_stroke_weight(const lk_ccanvas *c) {
  return (c != 0) ? (int)c->pen.stroke_weight : 0;
}

/* THE PAINT-SIDE READ: the stored channels, exact, with the 255 a solid lk_rgba
 * carries. No conversion and no quantisation — that is the whole point of the
 * pen holding 8-bit colour, and it is why every pen-consuming draw reads this
 * instead of the 565 view below. */
lk_rgba c_pen_fill_rgba(const lk_ccanvas *c) {
  lk_rgba ink;
  if (c != 0) {
    ink.r = c->pen.fill_r;
    ink.g = c->pen.fill_g;
    ink.b = c->pen.fill_b;
  } else {
    ink.r = 0U;
    ink.g = 0U;
    ink.b = 0U;
  }
  ink.a = 255U;
  return ink;
}

lk_rgba c_pen_stroke_rgba(const lk_ccanvas *c) {
  lk_rgba ink;
  if (c != 0) {
    ink.r = c->pen.stroke_r;
    ink.g = c->pen.stroke_g;
    ink.b = c->pen.stroke_b;
  } else {
    ink.r = 0U;
    ink.g = 0U;
    ink.b = 0U;
  }
  ink.a = 255U;
  return ink;
}

/* THE 565 VIEW — a projection, never a paint. For a pen set through
 * `fill`/`stroke` it answers the very word it was given (the widening is
 * exactly invertible), which is what keeps the legacy read side honest; for a
 * pen set through c_pen_set_rgb888 it is LOSSY by definition and a draw must
 * not use it (see c_pen_fill_rgba above). */
uint16_t c_pen_fill_colour(const lk_ccanvas *c) {
  return gfx_rgb565_from_rgba(c_pen_fill_rgba(c));
}

uint16_t c_pen_stroke_colour(const lk_ccanvas *c) {
  return gfx_rgb565_from_rgba(c_pen_stroke_rgba(c));
}

/* ---- The pen's alpha (wire opcode 80) ----------------------------------
 *
 * ONE number for BOTH halves of the pen. It is not a fifth enable bit and it
 * is not a payload field on fill/stroke: those wire payloads are frozen, so an
 * appended byte would shift every following field of every frame that used
 * them - a version break for an additive capability. A separate state op costs
 * a decoder only the transition it already reports (the wire is closed), and
 * the value lands in lk_pen where every pen-consuming draw reads it through
 * c_pen_alpha at the one place the pen becomes a paint (src/ops_exec.c
 * pen_paint).
 *
 * The clamp is to the u8 domain the wire carries, so it is not a truncation;
 * 0 is STORED as 0 (zero coverage, which composites as nothing) rather than
 * nudged to a visible value, because a producer animating alpha through zero
 * must not see the frame flap between drawn and skipped. */
void c_pen_set_alpha(lk_ccanvas *c, int alpha) {
  if (c == 0)
    return;
  if (alpha < 0) {
    alpha = 0;
  } else if (alpha > 255) {
    alpha = 255;
  }
  c->pen.alpha = (uint8_t)alpha;
  /* Deliberately NOTHING else: this op enables no pen. no_fill/no_stroke keep
   * the alpha stored for the next enable, exactly as they keep the colours
   * (gyrfalcon_color.h c_pen_set_alpha). */
}

int c_pen_alpha(const lk_ccanvas *c) {
  return (c != 0) ? (int)c->pen.alpha : 0;
}

/* ---- The state stack --------------------------------------------------- */

int c_state_push(lk_ccanvas *c) {
  lk_cstate *scope;
  if (c == 0)
    return 0;
  if (c->state_depth >= LK_COLOR_STATE_MAX) {
    /* REFUSED: nothing written, no pixel moved. The caller counts and names
     * it (src/ops_exec.c GFX_OP_PUSH). Truncating onto the innermost scope
     * would make pop restore state that push never saved. */
    return 0;
  }
  scope = &c->state[c->state_depth];
  /* WHOLE STRUCT, not field by field: the snapshot therefore covers every
   * lk_pen field that exists or ever will - fill enable + its 8-bit colour,
   * stroke enable + its 8-bit colour + weight, and the pen's ALPHA (input to
   * pen_alpha, op 80). That is why neither pen_alpha nor pen_rgb888's colour
   * needed a separate lk_cstate field: a second copy of a field is how a
   * snapshot falls out of step with the state it claims to save.
   * tests/test_pen_alpha.c and tests/test_pen_rgb888.c prove the restore by
   * frame hash. */
  scope->pen = c->pen;
  scope->blend = c->blend;
  /* The matrix is state like the pen, so it is saved here. A scope that
   * skipped it would make push/pop silently unable to restore a transform —
   * the omission would be invisible in every frame that does not nest a
   * transform inside a scope, which is most of them. */
  scope->xform = c->xform;
  scope->clip_depth = c->clip_depth;
  if (c->clip_depth > 0) {
    scope->clip_top = c->clip[c->clip_depth - 1];
  } else {
    scope->clip_top.x = 0;
    scope->clip_top.y = 0;
    scope->clip_top.w = 0;
    scope->clip_top.h = 0;
  }
  c->state_depth++;
  return 1;
}

int c_state_pop(lk_ccanvas *c) {
  const lk_cstate *scope;
  if (c == 0)
    return 0;
  if (c->state_depth <= 0)
    return 0;
  c->state_depth--;
  scope = &c->state[c->state_depth];
  /* The whole pen comes back, alpha included - the mirror of the assignment at
   * c_state_push above (gyrfalcon_color.h lk_pen / lk_cstate). */
  c->pen = scope->pen;
  /* The saved mode came from c_blend_mode, so it is already one this build
   * composites: restoring it is a plain assignment, not a second gate that
   * could disagree with lk_blend_mode_supported. */
  c->blend = scope->blend;
  c->xform = scope->xform;
  if (c->clip_depth > scope->clip_depth) {
    /* The usual case: clips pushed inside the scope are unwound one level at a
     * time, so every level the scope did not touch is left exactly as it was. */
    while (c->clip_depth > scope->clip_depth) {
      c_clip_pop(c);
    }
  } else if (c->clip_depth < scope->clip_depth) {
    /* Defence for the DIRECT canvas API: a caller may c_clip_pop below what a
     * scope saved (the wire's clip_reset cannot — src/ops_exec.c floors it at
     * the innermost scope's depth). Re-seat the saved depth and its rect
     * verbatim: c_clip_push would INTERSECT with the current top, which is not
     * the rect push saved. One rect is all a scope stores, so levels further
     * down that a caller unwound and then re-pushed cannot be re-created here;
     * that is why the wire never lets a reset get there. */
    if (scope->clip_depth > 0) {
      c->clip[scope->clip_depth - 1] = scope->clip_top;
    }
    c->clip_depth = scope->clip_depth;
  }
  return 1;
}
