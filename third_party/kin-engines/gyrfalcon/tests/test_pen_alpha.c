/* test_pen_alpha.c — gate `pen-alpha-state` (wire opcode 80).
 *
 * THE GAP THIS GATE CLOSES, stated as measured fact: the pen had NO ALPHA. The
 * wire's `stroke` is (u16 colour, u8 weight) and `fill` is (u16 colour), and
 * the engine's only 565->888 widening (gfx_rgb565_to_rgba, src/ops_wire.c)
 * answers a = 255 for every word — so a pen-driven draw could paint OPAQUE AND
 * NOTHING ELSE, and leafOS's actual visual language (a half-covered ring, ink
 * that composites over a backdrop) was unreachable from it.
 *
 * Claims gated here, quoted from ops/ops.json `pen_alpha`, `no_stroke` and
 * include/gyrfalcon_color.h (`lk_pen`, `c_pen_set_alpha`, `c_pen_alpha`):
 *
 *  1. "DEFAULT 255, and an explicit pen_alpha of 255 is a NO-OP: it is
 *     byte-identical to a frame that never emits the op, which is what makes
 *     the default cost nothing." A frame with pen_alpha(255) and a frame with
 *     no alpha op at all are compared by WORK-BUFFER memcmp and by frame hash,
 *     and the op is still counted as DRAWN (a state op is never a skip) — the
 *     default is free in PIXELS, not invisible in the result.
 *
 *  2. "ONE field for BOTH halves of the pen" — the alpha changes what a
 *     STROKE draw paints (ring, arc) and what a FILL draw paints (ellipse,
 *     polygon, curve), each proved against the OLD PATH: the same verb called
 *     directly with lk_cpaint_solid at the same alpha. That is the comparison
 *     that matters; proving the new path against itself would prove a
 *     round trip.
 *
 *  3. "pen_paint ... is the SINGLE place a pen becomes a paint" — all seven
 *     pen-consuming draws (ring, arc, ellipse, polygon, curve, fill_rect,
 *     circle) are each drawn through the wire at alpha 128 and compared to
 *     the direct verb with ink at 128. A draw that read the pen by its own
 *     path would drop the alpha and fail here on its own line. The last two
 *     are the WIRE v4 SURVIVORS of pen_rect and pen_disc: the retirement moved
 *     the alpha onto fill_rect (0x02) and circle (0x04) rather than deleting
 *     the claim, so what these rows prove now is that a colour-bearing p5 rect
 *     and disc still take their COVERAGE from the pen. That is the whole point
 *     of the merge — one opcode per p5 primitive must not mean one behaviour
 *     per opcode.
 *
 *  4. "a ring at alpha 128 is identical to the same ring drawn today" — the
 *     leafOS case, named as its own case with its own numbers, and paired with
 *     the negative control that a ring at 255 DOES differ from a ring at 128
 *     (so the equality above cannot be satisfied by an alpha that is ignored).
 *
 *  5. "The alpha lives in lk_pen, so c_state_push/c_state_pop carry it with
 *     the rest of the pen" — push/modify/pop is byte-identical to the same
 *     frame drawn without the scope, and the state INSIDE the scope really did
 *     change the pixels (otherwise the restore would be proved by a scope that
 *     did nothing).
 *
 *  6. "THIS OP ENABLES NOTHING" (ops.json `pen_alpha`, `no_stroke`) — after
 *     no_stroke, pen_alpha(128) + ring draws NOTHING, is counted, and is named
 *     with a non-empty reason: the alpha is coverage, not an enable bit.
 *
 *  7. "ALPHA 0 IS LEGAL STATE" — a frame with alpha 0 renders exactly its
 *     clear, is NOT skipped, and does not flake between drawn and refused.
 *
 *  8. Determinism (README.md, kin-engines/AGENTS.md §2): the same ops twice,
 *     the same hash, and the hash is not the empty canvas' one.
 *
 * Every claim above is a frame comparison (memcmp of the work buffer and/or
 * gfx_hash_frame) plus the cost record, never an assertion about a field.
 *
 * Hosted test code: stdio is allowed here and nowhere in src/. No float, no
 * heap, no RNG, no clock.
 */
#include <stdio.h>
#include <string.h>

#include "gate.h"
#include "gyrfalcon_ops.h"

#define FRAME_CAP 4096

/* Every pen-consuming draw this build has, all in the fill pen's ink. */
#define C_INK 0x07E0U   /* RGB565 pure green */
#define C_BACK 0x8410U  /* mid grey: neither the clear-only frame's nor the ink's */

static uint8_t g_work_a[LK_COLOR_WORK_BYTES];
static uint8_t g_work_b[LK_COLOR_WORK_BYTES];
static uint8_t g_frame[FRAME_CAP];
static uint8_t g_frame_b[FRAME_CAP];

static void fresh(lk_ccanvas *c, uint8_t *work) {
  memset(work, 0, LK_COLOR_WORK_BYTES);
  c_init(c, work, NULL, LK_COLOR_W, LK_COLOR_H);
}

static uint64_t hash_of(const uint8_t *work) {
  return gfx_hash_frame(work, LK_COLOR_WORK_BYTES);
}

/* The ink the OLD path produces today, at an explicit alpha: gfx_rgb565_to_rgba
 * widens the colour and answers 255, and a caller wanting coverage overwrote
 * that 255 itself. This is the reference every alpha claim below is measured
 * against — not another copy of the new path. */
static lk_cpaint legacy_paint(uint16_t colour565, uint8_t alpha) {
  lk_rgba ink = gfx_rgb565_to_rgba(colour565);
  ink.a = alpha;
  return lk_cpaint_solid(ink);
}

/* The four-vertex square and the four control points the polygon/curve cases
 * share, as the wire's own 4-byte records (i16 x + i16 y, little-endian). */
static const int16_t k_square[8] = {80, 80, 160, 80, 160, 160, 80, 160};
static const int16_t k_curve[8] = {70, 70, 100, 40, 140, 170, 170, 130};

static void pack_pts(uint8_t *dst, const int16_t *xy, int n) {
  int i;
  for (i = 0; i < n; ++i) {
    gfxi_put_i16(dst + 4 * i, xy[2 * i]);
    gfxi_put_i16(dst + 4 * i + 2, xy[2 * i + 1]);
  }
}

/* ---- 0. the wire row exists, is state, and is ONE u8 ------------------- */

static void test_wire_row(void) {
  const gfx_op_layout *layout = gfx_op_layout_find((uint8_t)GFX_OP_PEN_ALPHA);

  CHECK((unsigned)GFX_OP_PEN_ALPHA == 80U,
        "pen_alpha is wire opcode 80: the next free number after curve (79), "
        "which is why this is additive and no existing row moved");
  CHECK(layout != NULL, "the generated layout table carries the pen_alpha row");
  CHECK((unsigned)GFX_OP_PEN_ALPHA_PAYLOAD == 1U,
        "the row is ONE u8 — the whole alpha domain — and nothing else: no "
        "colour, no enable bit, one number");
  CHECK((unsigned)GFX_OP_PEN_ALPHA_ALPHA_OFF == 0U,
        "the decoder's field offset follows the table");
  CHECK(gfx_op_supported((uint8_t)GFX_OP_PEN_ALPHA) == 1,
        "the executor classifies pen_alpha as SUPPORTED: the canvas state "
        "exists and is wired");
  CHECK(gfx_op_unsupported_reason((uint8_t)GFX_OP_PEN_ALPHA) == NULL,
        "a supported opcode carries no reason string");
}

/* ---- 1. the default is free: alpha 255 == no alpha op at all ---------- */

/* clear, fill, [maybe pen_alpha], fill_rect — the trailing draw is the probe.
 * fill_rect is the wire v4 survivor of pen_rect: it carries its own ink (the
 * pen's fill colour, C_INK, is what the retired op painted) and takes its
 * COVERAGE from the pen, so this pair still measures whether an alpha op costs
 * a pixel. */
static void build_default_pair(gfx_op_writer *w, int with_alpha) {
  CHECK(gfx_emit_clear(w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(w, C_INK) == GFX_OP_OK, "fill emitted");
  if (with_alpha != 0) {
    CHECK(gfx_emit_pen_alpha(w, 255U) == GFX_OP_OK, "pen_alpha 255 emitted");
  }
  CHECK(gfx_emit_fill_rect(w, 60, 60, 120, 120, C_INK) == GFX_OP_OK,
        "the probe rect emitted");
}

static void test_default_is_free(void) {
  lk_ccanvas without;
  lk_ccanvas with;
  gfx_op_writer w;
  gfx_exec_result r_plain;
  gfx_exec_result r_alpha;
  uint64_t h_plain;

  /* The c_init default, stated as a measured value and not as prose. */
  fresh(&without, g_work_a);
  CHECK(c_pen_alpha(&without) == 255,
        "c_init starts the pen's ALPHA at 255 (opaque) — the default that "
        "leaves every frame drawn before the alpha existed byte-identical");

  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 1U) == GFX_OP_OK,
        "the no-alpha frame opens");
  build_default_pair(&w, 0);
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the no-alpha frame closes");
  r_plain = gfx_exec_frame(&without, g_frame, gfx_op_frame_len(&w));
  CHECK(r_plain.status == GFX_EXEC_OK && r_plain.ops_skipped == 0,
        "the no-alpha frame executes and skips nothing");
  h_plain = hash_of(g_work_a);

  fresh(&with, g_work_b);
  CHECK(gfx_op_begin(&w, g_frame_b, FRAME_CAP, 2U) == GFX_OP_OK,
        "the alpha-255 frame opens");
  build_default_pair(&w, 1);
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the alpha-255 frame closes");
  r_alpha = gfx_exec_frame(&with, g_frame_b, gfx_op_frame_len(&w));
  CHECK(r_alpha.status == GFX_EXEC_OK && r_alpha.ops_skipped == 0,
        "the alpha-255 frame executes and skips nothing");

  /* THE CLAIM: the default costs no pixel. */
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "pen_alpha 255 is BYTE-IDENTICAL to never emitting the op: the "
        "default costs nothing");
  CHECK(hash_of(g_work_b) == h_plain, "... and therefore hashes the same");
  CHECK(h_plain != hash_of((memset(g_work_a, 0, LK_COLOR_WORK_BYTES),
                            g_work_a)),
        "the hash is not the empty canvas' (a comparison of two blank buffers "
        "would prove nothing)");
  CHECK(c_pen_alpha(&with) == 255, "the op wrote 255 over the default 255");

  /* ... and it is not free in the RESULT: it counted as drawn, because a state
   * op is never a skip (and a producer reading ops_skipped must not learn that
   * its alpha was dropped). */
  CHECK(r_alpha.ops_drawn == r_plain.ops_drawn + 1,
        "the alpha op is counted as DRAWN, not skipped: it reached the canvas");
  CHECK(r_alpha.ops_skipped == 0, "and it is named in no skip reason");
  CHECK(r_alpha.stats.touched_pixels == r_plain.stats.touched_pixels &&
            r_alpha.stats.gfx_ops == r_plain.stats.gfx_ops,
        "the cost record is identical either way: the op is state, not a draw");
}

/* ---- 2. the alpha reaches the STROKE half, against the old path ------- */

static void test_stroke_alpha(void) {
  lk_ccanvas via_ops;
  lk_ccanvas direct;
  gfx_op_writer w;
  gfx_exec_result result;

  /* --- the ring at 128: THE leafOS CASE, proved against c_ring today --- */
  fresh(&via_ops, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 3U) == GFX_OP_OK,
        "the alpha-128 ring frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_stroke(&w, C_INK, 6) == GFX_OP_OK, "stroke emitted");
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "pen_alpha 128 emitted");
  CHECK(gfx_emit_ring(&w, 120, 120, 60) == GFX_OP_OK, "ring emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the alpha-128 ring frame closes");
  result = gfx_exec_frame(&via_ops, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK && result.ops_skipped == 0,
        "the alpha-128 ring frame executes and skips nothing");

  fresh(&direct, g_work_b);
  c_clear(&direct, gfx_rgb565_to_rgba(C_BACK));
  c_ring(&direct, 120, 120, 60, 6, legacy_paint(C_INK, 128U));
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "a ring at pen alpha 128 is BYTE-IDENTICAL to the same ring drawn today "
        "with lk_cpaint_solid at 128 — the comparison leafOS actually needs, "
        "against the old path and not against itself");
  CHECK(result.stats.touched_pixels == c_stats_get(&direct).touched_pixels,
        "... and the accepted-pixel count is identical too");

  /* Negative control: 128 is not 255, so the equality above cannot hold by an
   * alpha that is being ignored. */
  fresh(&via_ops, g_work_b);
  CHECK(gfx_op_begin(&w, g_frame_b, FRAME_CAP, 4U) == GFX_OP_OK,
        "the opaque ring frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_stroke(&w, C_INK, 6) == GFX_OP_OK, "stroke emitted");
  CHECK(gfx_emit_pen_alpha(&w, 255U) == GFX_OP_OK, "pen_alpha 255 emitted");
  CHECK(gfx_emit_ring(&w, 120, 120, 60) == GFX_OP_OK, "ring emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the opaque ring frame closes");
  result = gfx_exec_frame(&via_ops, g_frame_b, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "the opaque ring frame executes");
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) != 0,
        "an opaque ring DIFFERS from the alpha-128 ring: the alpha reached the "
        "rasteriser, it was not dropped on the way");

  /* --- the arc, same pair, so the stroke half is not one draw's luck --- */
  fresh(&via_ops, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 5U) == GFX_OP_OK,
        "the alpha-128 arc frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_stroke(&w, C_INK, 5) == GFX_OP_OK, "stroke emitted");
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "pen_alpha 128 emitted");
  CHECK(gfx_emit_arc(&w, 120, 120, 60, 0x1000, 0x6000) == GFX_OP_OK,
        "arc emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the alpha-128 arc frame closes");
  result = gfx_exec_frame(&via_ops, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK && result.ops_skipped == 0,
        "the alpha-128 arc frame executes and skips nothing");

  fresh(&direct, g_work_b);
  c_clear(&direct, gfx_rgb565_to_rgba(C_BACK));
  c_arc(&direct, 120, 120, 60, 5, 0x1000, 0x6000, legacy_paint(C_INK, 128U));
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "an arc at pen alpha 128 is byte-identical to c_arc at 128: the stroke "
        "half of the pen reads ONE alpha, not a per-draw one");
}

/* ---- 3. every pen-consuming draw picks it up, through one path -------- */

/* Draw ONE pen-consuming op at alpha 128 through the wire. */
static void build_one_draw(gfx_op_writer *w, uint8_t opcode) {
  uint8_t blob[4 * 8];
  CHECK(gfx_emit_clear(w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_stroke(w, C_INK, 5) == GFX_OP_OK, "stroke emitted");
  CHECK(gfx_emit_fill(w, C_INK) == GFX_OP_OK, "fill emitted");
  CHECK(gfx_emit_pen_alpha(w, 128U) == GFX_OP_OK, "pen_alpha 128 emitted");
  switch (opcode) {
  case GFX_OP_RING:
    CHECK(gfx_emit_ring(w, 120, 120, 60) == GFX_OP_OK, "ring emitted");
    break;
  case GFX_OP_ARC:
    CHECK(gfx_emit_arc(w, 120, 120, 60, 0x1000, 0x6000) == GFX_OP_OK,
          "arc emitted");
    break;
  case GFX_OP_ELLIPSE:
    CHECK(gfx_emit_ellipse(w, 120, 120, 70, 30) == GFX_OP_OK, "ellipse emitted");
    break;
  case GFX_OP_POLYGON:
    pack_pts(blob, k_square, 4);
    CHECK(gfx_emit_polygon(w, 4U, blob) == GFX_OP_OK, "polygon emitted");
    break;
  case GFX_OP_CURVE:
    pack_pts(blob, k_curve, 4);
    CHECK(gfx_emit_curve(w, 0U, 0U, 1U, 4U, blob) == GFX_OP_OK,
          "curve emitted");
    break;
  case GFX_OP_FILL_RECT:
    /* The survivor of pen_rect: same verb (c_rect), same box, and the ink is
     * now the wire's own field — which is set to the pen's fill colour here so
     * the frame still paints exactly the pixels the retired op painted. */
    CHECK(gfx_emit_fill_rect(w, 60, 60, 120, 120, C_INK) == GFX_OP_OK,
          "fill_rect emitted");
    break;
  case GFX_OP_CIRCLE:
    CHECK(gfx_emit_circle(w, 120, 120, 70, C_INK) == GFX_OP_OK,
          "circle emitted");
    break;
  default:
    CHECK(0, "build_one_draw was handed an opcode it does not know");
    break;
  }
}

/* The SAME draw, straight at the engine with ink at 128: the old path. */
static void draw_one_direct(lk_ccanvas *c, uint8_t opcode) {
  lk_cpaint ink = legacy_paint(C_INK, 128U);
  uint8_t blob[4 * 8];
  int i;

  c_clear(c, gfx_rgb565_to_rgba(C_BACK));
  switch (opcode) {
  case GFX_OP_RING:
    c_ring(c, 120, 120, 60, 5, ink);
    break;
  case GFX_OP_ARC:
    c_arc(c, 120, 120, 60, 5, 0x1000, 0x6000, ink);
    break;
  case GFX_OP_ELLIPSE:
    c_ellipse(c, 120, 120, 70, 30, ink);
    break;
  case GFX_OP_POLYGON:
    pack_pts(blob, k_square, 4);
    {
      int16_t xy[8];
      for (i = 0; i < 4; ++i) {
        xy[2 * i] = gfxi_get_i16(blob + 4 * i);
        xy[2 * i + 1] = gfxi_get_i16(blob + 4 * i + 2);
      }
      c_polygon(c, xy, 4, ink);
    }
    break;
  case GFX_OP_CURVE:
    pack_pts(blob, k_curve, 4);
    {
      int16_t pts[8];
      for (i = 0; i < 4; ++i) {
        pts[2 * i] = gfxi_get_i16(blob + 4 * i);
        pts[2 * i + 1] = gfxi_get_i16(blob + 4 * i + 2);
      }
      c_curve(c, 0, pts, 4, 1, 0, ink);
    }
    break;
  case GFX_OP_FILL_RECT:
    c_rect(c, 60, 60, 120, 120, ink);
    break;
  case GFX_OP_CIRCLE:
    c_disc(c, 120, 120, 70, ink);
    break;
  default:
    break;
  }
}

static void test_every_draw_reads_it(void) {
  static const uint8_t k_draws[] = {GFX_OP_RING,   GFX_OP_ARC, GFX_OP_ELLIPSE,
                                    GFX_OP_POLYGON, GFX_OP_CURVE,
                                    GFX_OP_FILL_RECT, GFX_OP_CIRCLE};
  size_t k;

  for (k = 0U; k < sizeof(k_draws) / sizeof(k_draws[0]); ++k) {
    lk_ccanvas via_ops;
    lk_ccanvas direct;
    gfx_op_writer w;
    gfx_exec_result result;
    uint8_t opcode = k_draws[k];

    fresh(&via_ops, g_work_a);
    CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, (uint8_t)(10U + k)) == GFX_OP_OK,
          "the one-draw frame opens");
    build_one_draw(&w, opcode);
    CHECK(gfx_op_end(&w) == GFX_OP_OK, "the one-draw frame closes");
    result = gfx_exec_frame(&via_ops, g_frame, gfx_op_frame_len(&w));
    CHECK(result.status == GFX_EXEC_OK && result.ops_skipped == 0,
          "the one-draw frame executes and skips nothing (a fill pen and a "
          "stroke pen are both set, so no pen-driven op refuses)");

    fresh(&direct, g_work_b);
    draw_one_direct(&direct, opcode);
    CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
          "this pen-consuming draw at alpha 128 is byte-identical to the verb "
          "called directly at 128: the alpha arrives through pen_paint, the "
          "one place the pen becomes a paint, and no draw reads it by a second "
          "path");
    CHECK(result.stats.touched_pixels == c_stats_get(&direct).touched_pixels,
          "... and it accepted the same pixels");
  }
}

/* ---- 4. push/pop restores the alpha ---------------------------------- */

static void test_push_pop_restores_alpha(void) {
  lk_ccanvas flat;
  lk_ccanvas scoped;
  gfx_op_writer w;
  gfx_exec_result result;
  lk_rgba half;
  lk_rgba full;

  /* The flat reference: one alpha (128) in force from the pen_alpha op on. */
  fresh(&flat, g_work_b);
  CHECK(gfx_op_begin(&w, g_frame_b, FRAME_CAP, 20U) == GFX_OP_OK,
        "the flat frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "fill emitted");
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "pen_alpha 128 emitted");
  CHECK(gfx_emit_fill_rect(&w, 60, 60, 120, 120, C_INK) == GFX_OP_OK,
        "the probe rect emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the flat frame closes");
  result = gfx_exec_frame(&flat, g_frame_b, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK && result.ops_skipped == 0,
        "the flat frame executes");

  /* The scoped twin: the alpha is changed INSIDE the scope and must come back
   * out of it before the probe is drawn. */
  fresh(&scoped, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 21U) == GFX_OP_OK,
        "the scoped frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "fill emitted");
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "pen_alpha 128 emitted");
  CHECK(gfx_emit_push(&w) == GFX_OP_OK, "push emitted");
  CHECK(gfx_emit_pen_alpha(&w, 255U) == GFX_OP_OK,
        "the in-scope pen_alpha 255 emitted");
  CHECK(gfx_emit_fill(&w, C_BACK) == GFX_OP_OK, "the in-scope fill emitted");
  CHECK(gfx_emit_clip(&w, 0, 0, 8, 8) == GFX_OP_OK,
        "the in-scope draws clipped where they cannot reach the probe");
  CHECK(gfx_emit_fill_rect(&w, 0, 0, 8, 8, C_INK) == GFX_OP_OK,
        "the in-scope rect emitted (opaque, and clipped away)");
  CHECK(gfx_emit_pop(&w) == GFX_OP_OK, "pop emitted");
  CHECK(gfx_emit_fill_rect(&w, 60, 60, 120, 120, C_INK) == GFX_OP_OK,
        "the probe rect emitted after the pop");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the scoped frame closes");
  result = gfx_exec_frame(&scoped, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK && result.ops_skipped == 0,
        "the scoped frame executes and skips nothing");
  CHECK(result.state_unwound == 0, "the balanced pop left nothing to unwind");

  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "push then modify the alpha then pop restores EXACTLY: the frame is "
        "byte-identical to the same frame drawn without the scope, because "
        "lk_pen carries the alpha and c_state_push copies lk_pen verbatim");
  CHECK(c_pen_alpha(&scoped) == 128,
        "... and the pen's alpha is 128 after the frame, the value the pop "
        "restored (the 255 written inside the scope is gone)");

  /* And the state inside the scope really did TAKE EFFECT — otherwise the
   * restore above would be proved by a scope that did nothing. Both rects sit
   * near the panel centre, inside the round aperture, so the probes are about
   * the alpha and not about the panel's rim. */
  fresh(&scoped, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 22U) == GFX_OP_OK,
        "the in-scope probe frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "fill emitted");
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "outer pen_alpha emitted");
  CHECK(gfx_emit_push(&w) == GFX_OP_OK, "push emitted");
  CHECK(gfx_emit_pen_alpha(&w, 255U) == GFX_OP_OK, "inner pen_alpha emitted");
  CHECK(gfx_emit_fill_rect(&w, 100, 100, 20, 20, C_INK) == GFX_OP_OK,
        "the in-scope rect emitted");
  CHECK(gfx_emit_pop(&w) == GFX_OP_OK, "pop emitted");
  CHECK(gfx_emit_fill_rect(&w, 140, 140, 20, 20, C_INK) == GFX_OP_OK,
        "the post-pop rect emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the in-scope probe frame closes");
  result = gfx_exec_frame(&scoped, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "the in-scope probe frame executes");

  half = c_get(&scoped, 150, 150);
  full = gfx_rgb565_to_rgba(C_INK);
  CHECK(full.r == 0U && full.g == 255U && full.b == 0U,
        "the probe colour is pure green in RGB565's own widening");
  CHECK(c_get(&scoped, 110, 110).g == 255U,
        "the rect drawn INSIDE the scope is OPAQUE (alpha 255 took effect)");
  CHECK(half.g < 255U,
        "the rect drawn after the POP is half-covered: the alpha 128 the pop "
        "restored is the one the draw used");
}

/* ---- 5. an alpha op enables NOTHING ---------------------------------- */

static void test_alpha_enables_nothing(void) {
  lk_ccanvas c;
  gfx_op_writer w;
  gfx_exec_result result;
  lk_ccanvas reference;

  /* The stroke is OFF by default and no_stroke keeps it off. A pen_alpha in
   * between must not be read as "there is ink now". */
  fresh(&c, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 30U) == GFX_OP_OK,
        "the no-stroke frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK,
        "the fill is set, so only the STROKE can be what is missing");
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "pen_alpha emitted");
  CHECK(gfx_emit_ring(&w, 120, 120, 60) == GFX_OP_OK, "ring emitted");
  CHECK(gfx_emit_no_fill(&w) == GFX_OP_OK, "no_fill emitted");
  CHECK(gfx_emit_pen_alpha(&w, 64U) == GFX_OP_OK,
        "a second pen_alpha emitted");
  /* The fill-off probe is a COLOURLESS fill draw (ellipse), not the retired
   * pen_disc: wire v4 moved the disc onto circle (0x04), which carries its own
   * ink and therefore DRAWS after no_fill (checked separately below). The
   * claim here — "no_fill still means no fill" — is true of the draws that
   * read the pen's fill for their colour, and ellipse is one of them. */
  CHECK(gfx_emit_ellipse(&w, 120, 120, 60, 40) == GFX_OP_OK,
        "ellipse emitted (the fill-off probe)");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the no-stroke frame closes");
  result = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "the no-stroke frame executes");
  CHECK(result.ops_skipped == 2,
        "BOTH pen-driven draws are skipped: setting alpha does not turn the "
        "stroke on, and no_fill still means no fill");
  CHECK(result.first_skipped_opcode == (uint8_t)GFX_OP_RING,
        "the first refusal is the ring, named by its own opcode");
  CHECK(result.first_skipped_reason != NULL &&
            result.first_skipped_reason[0] != '\0',
        "... and it carries a non-empty reason (nothing is skipped silently)");

  fresh(&reference, g_work_b);
  c_clear(&reference, gfx_rgb565_to_rgba(C_BACK));
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "neither draw moved a pixel: the frame is still exactly its clear");
  CHECK(c_pen_alpha(&c) == 64,
        "the alpha VALUE was stored anyway — no_stroke keeps the state for the "
        "next enable, exactly as it keeps the colours");
  CHECK(c_pen_stroke_enabled(&c) == 0,
        "... and the stroke is still disabled: the alpha op enabled nothing");
}

/* ---- 5b. no_fill does NOT gate a colour-bearing survivor ------------- */

/* The other half of the retirement, and the reason fill_rect/circle were not
 * given pen_rect/pen_disc's `no_fill` gate: they carry their own ink, so the
 * pen's fill ENABLE bit must not be allowed to veto a colour the wire stated.
 * v3 behaved this way for fill_rect and circle; a merge that inherited the
 * gate would have silently stopped drawing every p5 rect() that follows a
 * no_fill(). This is the negative control for the case above. */
static void test_no_fill_does_not_gate_the_survivors(void) {
  lk_ccanvas c;
  lk_ccanvas reference;
  gfx_op_writer w;
  gfx_exec_result result;

  fresh(&c, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 31U) == GFX_OP_OK,
        "the no-fill survivor frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_no_fill(&w) == GFX_OP_OK,
        "no_fill emitted, so the pen has no fill to lend");
  CHECK(gfx_emit_ellipse(&w, 120, 120, 60, 40) == GFX_OP_OK,
        "a colourless fill draw emitted (it must be skipped)");
  CHECK(gfx_emit_fill_rect(&w, 60, 60, 120, 120, C_INK) == GFX_OP_OK,
        "a colour-bearing rect emitted (it must DRAW)");
  CHECK(gfx_emit_circle(&w, 120, 120, 20, C_INK) == GFX_OP_OK,
        "a colour-bearing disc emitted (it must DRAW)");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the frame closes");
  result = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "the frame executes");
  CHECK(result.ops_skipped == 1,
        "exactly ONE skip: the colourless ellipse. fill_rect and circle read "
        "their ink from the wire, so no_fill is not a gate for them");
  CHECK(result.first_skipped_opcode == (uint8_t)GFX_OP_ELLIPSE,
        "and the one skip is the ellipse, named by its own opcode");

  fresh(&reference, g_work_b);
  c_clear(&reference, gfx_rgb565_to_rgba(C_BACK));
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) != 0,
        "the survivors really painted: the frame is NOT its clear");
  CHECK(c_get(&c, 70, 70).g == 255U,
        "the fill_rect's own colour is opaque at the pen's default alpha");
  CHECK(c_get(&c, 120, 120).g == 255U,
        "... and so is the circle's, at its centre");
}

/* ---- 6. alpha 0 is legal state, not a refusal ------------------------ */

static void test_alpha_zero(void) {
  lk_ccanvas c;
  lk_ccanvas reference;
  gfx_op_writer w;
  gfx_exec_result result;

  fresh(&c, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 40U) == GFX_OP_OK,
        "the alpha-0 frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "fill emitted");
  CHECK(gfx_emit_pen_alpha(&w, 0U) == GFX_OP_OK, "pen_alpha 0 emitted");
  CHECK(gfx_emit_fill_rect(&w, 20, 20, 200, 200, C_INK) == GFX_OP_OK,
        "a large rect emitted");
  CHECK(gfx_emit_circle(&w, 120, 120, 90, C_INK) == GFX_OP_OK,
        "a large disc emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the alpha-0 frame closes");
  result = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "the alpha-0 frame executes");
  CHECK(result.ops_skipped == 0,
        "alpha 0 is LEGAL STATE: the draws are not refused, they composite zero "
        "coverage — 'drawn transparent' and 'not drawn' are the same pixels, "
        "and a producer animating alpha through 0 must not see the op flap "
        "between drawn and skipped");
  CHECK(c_pen_alpha(&c) == 0, "the value stored is 0, not a clamped 1");

  fresh(&reference, g_work_b);
  c_clear(&reference, gfx_rgb565_to_rgba(C_BACK));
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "and the frame is byte-identical to its clear: zero coverage is the "
        "composite rule, applied by the one pixel writer, not a special case");
}

/* ---- 7. determinism -------------------------------------------------- */

static void test_determinism(void) {
  lk_ccanvas a;
  lk_ccanvas b;
  gfx_op_writer w;
  gfx_exec_result result;
  uint64_t first;

  fresh(&a, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 50U) == GFX_OP_OK,
        "the determinism frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_stroke(&w, C_INK, 5) == GFX_OP_OK, "stroke emitted");
  CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "fill emitted");
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "pen_alpha emitted");
  CHECK(gfx_emit_ring(&w, 120, 120, 60) == GFX_OP_OK, "ring emitted");
  CHECK(gfx_emit_fill_rect(&w, 40, 40, 60, 60, C_INK) == GFX_OP_OK,
        "fill_rect emitted");
  CHECK(gfx_emit_circle(&w, 180, 180, 40, C_INK) == GFX_OP_OK,
        "circle emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the determinism frame closes");
  result = gfx_exec_frame(&a, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK && result.ops_skipped == 0,
        "the determinism frame executes cleanly");
  first = hash_of(g_work_a);

  fresh(&b, g_work_b);
  result = gfx_exec_frame(&b, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "the same bytes execute again");
  CHECK(hash_of(g_work_b) == first,
        "the same ops twice produce the same frame hash (kin-engines/AGENTS.md "
        "section 2)");
  CHECK(first != hash_of((memset(g_work_b, 0, LK_COLOR_WORK_BYTES), g_work_b)),
        "... and it is not the empty canvas' hash");
}

int main(void) {
  test_wire_row();
  test_default_is_free();
  test_stroke_alpha();
  test_every_draw_reads_it();
  test_push_pop_restores_alpha();
  test_alpha_enables_nothing();
  test_no_fill_does_not_gate_the_survivors();
  test_alpha_zero();
  test_determinism();
  return gate_finish("pen-alpha-state");
}
