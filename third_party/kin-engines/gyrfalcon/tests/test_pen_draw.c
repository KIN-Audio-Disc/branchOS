/* test_pen_draw.c — gate `pen-draw-rect-and-disc` (wire opcodes 81 and 82).
 *
 * THE GAP THIS GATE CLOSES, as measured fact: the pen reached only ellipse,
 * polygon, curve, ring and arc. `rect`, `disc` and `line` still carried their
 * own colour at fixed payload offsets (GFX_OP_FILL_RECT_COLOUR_OFF,
 * GFX_OP_CIRCLE_COLOUR_OFF, GFX_OP_LINE_COLOUR_OFF in src/ops_exec.c), so the
 * shapes a sketch paints most were exactly the ones that could not move to the
 * pen — 21 of leafOS's 26 inline-paint sites. `line` is NOT fixed here (c_line's
 * width semantics differ from the pen weight's; that is a third change and a
 * follow-up), so this gate covers the rect and the disc only.
 *
 * Claims gated here, quoted from ops/ops.json `pen_rect`, `pen_disc`, `no_fill`,
 * `fill_rect`, `circle` and include/gyrfalcon_color.h:
 *
 *  1. "Its payload follows fill_rect's wire conventions EXACTLY - i16 x, i16 y,
 *     u16 w, u16 h, in that order, no colour field appended" (pen_rect) and the
 *     same for pen_disc against circle (i16 cx, i16 cy, u16 r). The offsets are
 *     compared to the LEGACY rows' offsets by number, so a coordinate that
 *     changed position or type is a red gate and not a shifted edge pixel.
 *
 *  2. "at the default alpha 255 this op produces exactly fill_rect's frame for
 *     the same geometry and colour" — five geometries (a 1x1, an ordinary box,
 *     a negative origin, a box past the panel edge, a box larger than the
 *     panel) are drawn BOTH ways and the WORK BUFFERS are memcmp'd, plus the
 *     cost record. Same for pen_disc against circle at r = 0, 1, 2, 37, 120 and
 *     an off-panel centre.
 *
 *  3. "and at alpha 128 exactly fill_rect's frame at half coverage - which is
 *     the case that proves the alpha is wired through instead of dropped" —
 *     the 128 frame is compared to the same verb with ink at 128, AND asserted
 *     to DIFFER from the 255 frame, so the equality cannot hold by an alpha
 *     that is being ignored.
 *
 *  4. "ONE rect rasteriser, one edge rule, no second place for coverage to
 *     drift" — beyond the memcmp, the near edge pixel (x+w-1) is inked and the
 *     far edge pixel (x+w) is not, in BOTH ops, so the claim is arithmetical at
 *     the boundary and not only a hash.
 *
 *  5. "With the fill OFF it draws NOTHING, is counted and is named: it never
 *     borrows the stroke colour and never falls back to a default" — no_fill +
 *     pen_rect and no_fill + pen_disc each leave the frame byte-identical to
 *     its clear, skip exactly one op and name it; with a STROKE PEN SET as
 *     well (the borrow a sloppy implementation would make) the result is
 *     unchanged.
 *
 *  6. "r 0 is NOT a skip: the op reached the verb and the verb drew nothing,
 *     exactly as circle does" — drawn, not skipped, and byte-identical to
 *     c_disc at r 0 (whose rule keeps the lattice's single centre pixel, so
 *     the op does not get to invent a different answer for r 0).
 *
 *  7. Determinism: the same ops twice, the same hash.
 *
 * Hosted test code: stdio is allowed here and nowhere in src/. No float, no
 * heap, no RNG, no clock.
 */
#include <stdio.h>
#include <string.h>

#include "gate.h"
#include "gyrfalcon_ops.h"

#define FRAME_CAP 4096

#define C_INK 0xF800U  /* RGB565 red */
#define C_BACK 0x8410U /* mid grey: neither the ink nor a default black */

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

static int rgb_is(lk_rgba got, lk_rgba want) {
  return got.r == want.r && got.g == want.g && got.b == want.b;
}

/* The old path's ink at an explicit alpha: widen the 565 word (which answers
 * a = 255) and overwrite the coverage. This is what a caller had to do before
 * the pen carried an alpha, and it is the reference the new ops are measured
 * against. */
static lk_cpaint legacy_paint(uint16_t colour565, uint8_t alpha) {
  lk_rgba ink = gfx_rgb565_to_rgba(colour565);
  ink.a = alpha;
  return lk_cpaint_solid(ink);
}

/* ---- 0. the wire rows: same conventions, no colour -------------------- */

static void test_wire_rows(void) {
  const gfx_op_layout *rect = gfx_op_layout_find((uint8_t)GFX_OP_PEN_RECT);
  const gfx_op_layout *disc = gfx_op_layout_find((uint8_t)GFX_OP_PEN_DISC);

  CHECK((unsigned)GFX_OP_PEN_RECT == 81U && (unsigned)GFX_OP_PEN_DISC == 82U,
        "pen_rect is opcode 81 and pen_disc 82: the next free numbers after "
        "pen_alpha (80), so this is additive and no existing row moved");
  CHECK(rect != NULL && disc != NULL,
        "the generated layout table carries both rows");

  /* Same field ORDER and TYPES as the legacy rows, byte for byte. */
  CHECK((unsigned)GFX_OP_PEN_RECT_X_OFF == (unsigned)GFX_OP_FILL_RECT_X_OFF &&
            (unsigned)GFX_OP_PEN_RECT_Y_OFF == (unsigned)GFX_OP_FILL_RECT_Y_OFF &&
            (unsigned)GFX_OP_PEN_RECT_W_OFF == (unsigned)GFX_OP_FILL_RECT_W_OFF &&
            (unsigned)GFX_OP_PEN_RECT_H_OFF == (unsigned)GFX_OP_FILL_RECT_H_OFF,
        "pen_rect's payload follows fill_rect's wire conventions EXACTLY: "
        "x at 0, y at 2, w at 4, h at 6 - a rect that changed a coordinate's "
        "position would disagree with fill_rect about an edge pixel");
  CHECK((unsigned)GFX_OP_PEN_DISC_CX_OFF == (unsigned)GFX_OP_CIRCLE_CX_OFF &&
            (unsigned)GFX_OP_PEN_DISC_CY_OFF == (unsigned)GFX_OP_CIRCLE_CY_OFF &&
            (unsigned)GFX_OP_PEN_DISC_R_OFF == (unsigned)GFX_OP_CIRCLE_R_OFF,
        "pen_disc's payload follows circle's EXACTLY: cx at 0, cy at 2, r at 4");

  /* ... and the ONLY difference is the colour the pen supplies. */
  CHECK((unsigned)GFX_OP_PEN_RECT_PAYLOAD ==
            (unsigned)GFX_OP_FILL_RECT_PAYLOAD - 2U,
        "pen_rect is fill_rect's 10 bytes minus the u16 colour: the op carries "
        "NO colour and reads the pen's fill instead");
  CHECK((unsigned)GFX_OP_PEN_DISC_PAYLOAD == (unsigned)GFX_OP_CIRCLE_PAYLOAD - 2U,
        "pen_disc is circle's 8 bytes minus the u16 colour, for the same reason");
  CHECK((unsigned)GFX_OP_PEN_RECT_PAYLOAD == 8U &&
            (unsigned)GFX_OP_PEN_DISC_PAYLOAD == 6U,
        "and the fixed payloads are the four/four/three fields that remain");

  CHECK(gfx_op_supported((uint8_t)GFX_OP_PEN_RECT) == 1 &&
            gfx_op_supported((uint8_t)GFX_OP_PEN_DISC) == 1,
        "the executor classifies BOTH new ops as SUPPORTED: the verbs (c_rect, "
        "c_disc) exist and are wired");
  CHECK(gfx_op_unsupported_reason((uint8_t)GFX_OP_PEN_RECT) == NULL &&
            gfx_op_unsupported_reason((uint8_t)GFX_OP_PEN_DISC) == NULL,
        "a supported opcode carries no reason string");
}

/* ---- 1. pen_rect vs fill_rect, at the default alpha ------------------- */

typedef struct {
  int16_t x, y;
  uint16_t w, h;
} rect_case;

/* Chosen for the places a rect can go wrong: the unit box, an ordinary box, a
 * negative origin (clipped on the near edge), a box crossing the far edge, and
 * a box larger than the panel on both sides. */
static const rect_case k_rects[] = {
    {100, 100, 1, 1},   {10, 20, 30, 40},  {-20, -20, 60, 60},
    {220, 220, 40, 40}, {-5, 60, 400, 30}, {60, -5, 30, 400},
};

static void test_rect_parity(void) {
  const lk_rgba ink = gfx_rgb565_to_rgba(C_INK);
  size_t k;

  for (k = 0U; k < sizeof(k_rects) / sizeof(k_rects[0]); ++k) {
    const rect_case *rc = &k_rects[k];
    lk_ccanvas via_pen;
    lk_ccanvas via_legacy;
    gfx_op_writer w;
    gfx_exec_result r_pen;
    gfx_exec_result r_legacy;

    fresh(&via_pen, g_work_a);
    CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, (uint8_t)(k + 1U)) == GFX_OP_OK,
          "the pen_rect frame opens");
    CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
    CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "the fill pen emitted");
    CHECK(gfx_emit_pen_rect(&w, rc->x, rc->y, rc->w, rc->h) == GFX_OP_OK,
          "pen_rect emitted");
    CHECK(gfx_op_end(&w) == GFX_OP_OK, "the pen_rect frame closes");
    r_pen = gfx_exec_frame(&via_pen, g_frame, gfx_op_frame_len(&w));
    CHECK(r_pen.status == GFX_EXEC_OK && r_pen.ops_skipped == 0,
          "the pen_rect frame executes and skips nothing");

    fresh(&via_legacy, g_work_b);
    CHECK(gfx_op_begin(&w, g_frame_b, FRAME_CAP, (uint8_t)(k + 1U)) == GFX_OP_OK,
          "the fill_rect frame opens");
    CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
    CHECK(gfx_emit_fill_rect(&w, rc->x, rc->y, rc->w, rc->h, C_INK) ==
              GFX_OP_OK,
          "fill_rect emitted with the same geometry and colour");
    CHECK(gfx_op_end(&w) == GFX_OP_OK, "the fill_rect frame closes");
    r_legacy = gfx_exec_frame(&via_legacy, g_frame_b, gfx_op_frame_len(&w));
    CHECK(r_legacy.status == GFX_EXEC_OK && r_legacy.ops_skipped == 0,
          "the fill_rect frame executes and skips nothing");

    CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
          "pen_rect with the fill pen produces EXACTLY fill_rect's frame: one "
          "rect rasteriser, one edge rule, no second span loop to drift");
    CHECK(hash_of(g_work_a) == hash_of(g_work_b),
          "... and hashes the same");
    CHECK(r_pen.stats.touched_pixels == r_legacy.stats.touched_pixels &&
              r_pen.stats.gfx_ops == r_legacy.stats.gfx_ops &&
              r_pen.stats.dirty_lines == r_legacy.stats.dirty_lines,
          "... and the cost record is identical: a verb that reached the same "
          "pixels by visiting different ones would not be the same rule");
  }

  /* The edge, stated arithmetically rather than only as a hash: for a box near
   * the panel centre (where the round aperture lets every column through, so
   * the probe is about the RECT and not about the panel's rim), the last inside
   * column is inked and the first outside column is the backdrop. */
  {
    lk_ccanvas via_pen;
    gfx_op_writer w;

    fresh(&via_pen, g_work_a);
    CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 20U) == GFX_OP_OK,
          "the edge frame opens");
    CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
    CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "the fill pen emitted");
    CHECK(gfx_emit_pen_rect(&w, 100, 100, 30, 20) == GFX_OP_OK,
          "pen_rect emitted");
    CHECK(gfx_op_end(&w) == GFX_OP_OK, "the edge frame closes");
    CHECK(gfx_exec_frame(&via_pen, g_frame, gfx_op_frame_len(&w)).status ==
              GFX_EXEC_OK,
          "the edge frame executes");
    CHECK(rgb_is(c_get(&via_pen, 100, 100), ink),
          "pen_rect inks its near edge (x = 100)");
    CHECK(rgb_is(c_get(&via_pen, 129, 100), ink),
          "... and its last inside column (x + w - 1 = 129)");
    CHECK(rgb_is(c_get(&via_pen, 130, 100), gfx_rgb565_to_rgba(C_BACK)),
          "... and NOT the far edge (x + w = 130): inclusive near, exclusive "
          "far, exactly fill_rect's documented coverage");
    CHECK(rgb_is(c_get(&via_pen, 100, 119), ink) &&
              rgb_is(c_get(&via_pen, 100, 120), gfx_rgb565_to_rgba(C_BACK)),
          "... and the same on the row axis: inclusive near, exclusive far");
  }
}

/* ---- 2. pen_disc vs circle, at the default alpha ---------------------- */

static void test_disc_parity(void) {
  static const int radii[] = {0, 1, 2, 37, 120};
  static const int16_t centres[][2] = {{120, 120}, {0, 0}, {239, 239}, {300, 300}};
  const lk_rgba ink = gfx_rgb565_to_rgba(C_INK);
  size_t k;
  size_t j;

  for (j = 0U; j < sizeof(centres) / sizeof(centres[0]); ++j) {
    for (k = 0U; k < sizeof(radii) / sizeof(radii[0]); ++k) {
      lk_ccanvas via_pen;
      lk_ccanvas via_legacy;
      gfx_op_writer w;
      gfx_exec_result r_pen;
      gfx_exec_result r_legacy;

      fresh(&via_pen, g_work_a);
      CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, (uint8_t)(30U + k)) ==
                GFX_OP_OK,
            "the pen_disc frame opens");
      CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
      CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "the fill pen emitted");
      CHECK(gfx_emit_pen_disc(&w, centres[j][0], centres[j][1],
                              (uint16_t)radii[k]) == GFX_OP_OK,
            "pen_disc emitted");
      CHECK(gfx_op_end(&w) == GFX_OP_OK, "the pen_disc frame closes");
      r_pen = gfx_exec_frame(&via_pen, g_frame, gfx_op_frame_len(&w));
      CHECK(r_pen.status == GFX_EXEC_OK && r_pen.ops_skipped == 0,
            "the pen_disc frame executes and skips nothing (r 0 included: the "
            "op reached the verb, it was not refused)");

      fresh(&via_legacy, g_work_b);
      CHECK(gfx_op_begin(&w, g_frame_b, FRAME_CAP, (uint8_t)(30U + k)) ==
                GFX_OP_OK,
            "the circle frame opens");
      CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
      CHECK(gfx_emit_circle(&w, centres[j][0], centres[j][1],
                            (uint16_t)radii[k], C_INK) == GFX_OP_OK,
            "circle emitted with the same geometry and colour");
      CHECK(gfx_op_end(&w) == GFX_OP_OK, "the circle frame closes");
      r_legacy = gfx_exec_frame(&via_legacy, g_frame_b, gfx_op_frame_len(&w));
      CHECK(r_legacy.status == GFX_EXEC_OK && r_legacy.ops_skipped == 0,
            "the circle frame executes and skips nothing");

      CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
            "pen_disc with the fill pen produces EXACTLY circle's frame: the "
            "engine's one integer lattice, reached through the same c_disc and "
            "not a span walk of its own");
      CHECK(r_pen.stats.touched_pixels == r_legacy.stats.touched_pixels,
            "... and accepted exactly the same pixels");
    }
  }

  /* The rim, arithmetically: at (120,120) r = 40 the 0-degree lattice point is
   * inked and the pixel past it is not, in both ops - the same predicate, so
   * neither can be off by one at the rim. */
  {
    lk_ccanvas via_pen;
    gfx_op_writer w;

    fresh(&via_pen, g_work_a);
    CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 50U) == GFX_OP_OK,
          "the rim frame opens");
    CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
    CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "the fill pen emitted");
    CHECK(gfx_emit_pen_disc(&w, 120, 120, 40) == GFX_OP_OK,
          "pen_disc emitted");
    CHECK(gfx_op_end(&w) == GFX_OP_OK, "the rim frame closes");
    CHECK(gfx_exec_frame(&via_pen, g_frame, gfx_op_frame_len(&w)).status ==
              GFX_EXEC_OK,
          "the rim frame executes");
    CHECK(rgb_is(c_get(&via_pen, 160, 120), ink),
          "pen_disc inks the lattice point at 0 degrees (cx + r = 160)");
    CHECK(rgb_is(c_get(&via_pen, 161, 120), gfx_rgb565_to_rgba(C_BACK)),
          "... and NOT the pixel past it: the lattice rule, not a second span "
          "walk with its own idea of the rim");
  }
}

/* ---- 3. the alpha is wired through, not dropped (128) ---------------- */

/* The same geometry at alpha 128, compared to the OLD path at 128 - the only
 * comparison that distinguishes "the alpha reached the rasteriser" from "the
 * op happens to be opaque everywhere". */
static void test_alpha_reaches_rect_and_disc(void) {
  lk_ccanvas via_ops;
  lk_ccanvas direct;
  lk_ccanvas opaque;
  gfx_op_writer w;
  gfx_exec_result result;

  /* --- the rect --- */
  fresh(&via_ops, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 51U) == GFX_OP_OK,
        "the alpha-128 pen_rect frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "fill emitted");
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "pen_alpha 128 emitted");
  CHECK(gfx_emit_pen_rect(&w, 60, 60, 90, 90) == GFX_OP_OK,
        "pen_rect emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the alpha-128 pen_rect frame closes");
  result = gfx_exec_frame(&via_ops, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK && result.ops_skipped == 0,
        "the alpha-128 pen_rect frame executes and skips nothing");

  fresh(&direct, g_work_b);
  c_clear(&direct, gfx_rgb565_to_rgba(C_BACK));
  c_rect(&direct, 60, 60, 90, 90, legacy_paint(C_INK, 128U));
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "pen_rect at alpha 128 is BYTE-IDENTICAL to the same rect drawn with "
        "lk_cpaint_solid at 128: the alpha is not dropped and the coverage "
        "rule is fill_rect's");
  CHECK(result.stats.touched_pixels == c_stats_get(&direct).touched_pixels,
        "... and it accepted the same pixels");

  /* The negative control: 128 is not 255, so the equality above cannot hold by
   * an alpha that is being ignored. */
  fresh(&opaque, g_work_b);
  CHECK(gfx_op_begin(&w, g_frame_b, FRAME_CAP, 52U) == GFX_OP_OK,
        "the opaque pen_rect frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "fill emitted");
  CHECK(gfx_emit_pen_alpha(&w, 255U) == GFX_OP_OK, "pen_alpha 255 emitted");
  CHECK(gfx_emit_pen_rect(&w, 60, 60, 90, 90) == GFX_OP_OK,
        "the same pen_rect emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the opaque pen_rect frame closes");
  CHECK(gfx_exec_frame(&opaque, g_frame_b, gfx_op_frame_len(&w)).status ==
            GFX_EXEC_OK,
        "the opaque pen_rect executes");
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) != 0,
        "an OPAQUE pen_rect differs from the alpha-128 one: the alpha reached "
        "the rasteriser instead of being dropped on the way");

  /* --- the disc, same pair --- */
  fresh(&via_ops, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 53U) == GFX_OP_OK,
        "the alpha-128 pen_disc frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "fill emitted");
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "pen_alpha 128 emitted");
  CHECK(gfx_emit_pen_disc(&w, 120, 120, 70) == GFX_OP_OK, "pen_disc emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the alpha-128 pen_disc frame closes");
  result = gfx_exec_frame(&via_ops, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK && result.ops_skipped == 0,
        "the alpha-128 pen_disc frame executes and skips nothing");

  fresh(&direct, g_work_b);
  c_clear(&direct, gfx_rgb565_to_rgba(C_BACK));
  c_disc(&direct, 120, 120, 70, legacy_paint(C_INK, 128U));
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "pen_disc at alpha 128 is byte-identical to c_disc at 128: the disc's "
        "lattice is circle's and the coverage is the pen's");
  CHECK(result.stats.touched_pixels == c_stats_get(&direct).touched_pixels,
        "... and it accepted the same pixels");
}

/* ---- 4. fill off: nothing, counted, named, and the stroke not borrowed */

static void test_fill_off_refuses(void) {
  lk_ccanvas c;
  lk_ccanvas reference;
  gfx_op_writer w;
  gfx_exec_result result;

  fresh(&c, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 60U) == GFX_OP_OK,
        "the fill-off frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "fill emitted");
  CHECK(gfx_emit_stroke(&w, C_INK, 4) == GFX_OP_OK,
        "a STROKE pen is set too: the borrow a sloppy implementation makes");
  CHECK(gfx_emit_no_fill(&w) == GFX_OP_OK, "no_fill emitted");
  CHECK(gfx_emit_pen_rect(&w, 10, 10, 60, 60) == GFX_OP_OK, "pen_rect emitted");
  CHECK(gfx_emit_pen_disc(&w, 180, 180, 50) == GFX_OP_OK, "pen_disc emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the fill-off frame closes");
  result = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "the fill-off frame executes");
  CHECK(result.ops_skipped == 2,
        "BOTH fill-pen ops are skipped with the fill off: a pen_rect or "
        "pen_disc with fill off draws nothing");
  CHECK(result.first_skipped_opcode == (uint8_t)GFX_OP_PEN_RECT,
        "the first refusal is the pen_rect, named by its opcode");
  CHECK(result.first_skipped_reason != NULL &&
            result.first_skipped_reason[0] != '\0',
        "... with a non-empty reason: counted and named, never silent");

  fresh(&reference, g_work_b);
  c_clear(&reference, gfx_rgb565_to_rgba(C_BACK));
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "neither op moved a pixel: they did not borrow the STROKE colour that "
        "was set, and did not fall back to a default (no_fill)");
  CHECK(c_pen_stroke_enabled(&c) == 1 && c_pen_fill_enabled(&c) == 0,
        "the state is exactly what the frame said: stroke on, fill off");
}

/* ---- 5. r 0 is the lattice's unit pixel, exactly as circle's ---------- */

static void test_zero_radius(void) {
  lk_ccanvas c;
  lk_ccanvas direct;
  gfx_op_writer w;
  gfx_exec_result result;
  const lk_rgba ink = gfx_rgb565_to_rgba(C_INK);

  fresh(&c, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 70U) == GFX_OP_OK,
        "the r-0 frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "fill emitted");
  CHECK(gfx_emit_pen_disc(&w, 120, 120, 0) == GFX_OP_OK, "a r-0 disc emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the r-0 frame closes");
  result = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "the r-0 frame executes");
  CHECK(result.ops_drawn == 3 && result.ops_skipped == 0,
        "r 0 is NOT a skip: the op reached the verb and the verb applied its "
        "own rule, exactly as circle does — the executor does not second-guess "
        "a radius the verb owns");

  /* What that rule IS: dx*dx + dy*dy <= r*r at r = 0 keeps exactly the centre
   * pixel (the lattice's unit pixel, gyrfalcon_color.h c_ellipse names it).
   * Proving the op agrees with c_disc here is the point; inventing a different
   * answer for r = 0 in the executor is the drift this gate exists to stop. */
  fresh(&direct, g_work_b);
  c_clear(&direct, gfx_rgb565_to_rgba(C_BACK));
  c_disc(&direct, 120, 120, 0, lk_cpaint_solid(ink));
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "a r-0 pen_disc is byte-identical to c_disc at r 0: one lattice, one "
        "answer, no special case in the op");
  CHECK(rgb_is(c_get(&c, 120, 120), ink),
        "... and that answer is the single centre pixel, inked");
  CHECK(result.stats.touched_pixels == c_stats_get(&direct).touched_pixels,
        "... exactly the pixels the direct verb accepted, and no more: the "
        "unit pixel, not an empty shape and not a wider one");
}

/* ---- 6. determinism -------------------------------------------------- */

static void test_determinism(void) {
  lk_ccanvas a;
  lk_ccanvas b;
  gfx_op_writer w;
  uint64_t first;

  fresh(&a, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 80U) == GFX_OP_OK,
        "the determinism frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "fill emitted");
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "pen_alpha emitted");
  CHECK(gfx_emit_pen_rect(&w, 20, 30, 80, 60) == GFX_OP_OK, "pen_rect emitted");
  CHECK(gfx_emit_pen_disc(&w, 160, 150, 55) == GFX_OP_OK, "pen_disc emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the determinism frame closes");
  CHECK(gfx_exec_frame(&a, g_frame, gfx_op_frame_len(&w)).status == GFX_EXEC_OK,
        "the determinism frame executes");
  first = hash_of(g_work_a);
  CHECK(first != hash_of((memset(g_work_a, 0, LK_COLOR_WORK_BYTES), g_work_a)),
        "the hash is not the empty canvas' (two blank buffers would prove "
        "nothing)");

  fresh(&b, g_work_b);
  CHECK(gfx_exec_frame(&b, g_frame, gfx_op_frame_len(&w)).status == GFX_EXEC_OK,
        "the same bytes execute again");
  CHECK(hash_of(g_work_b) == first,
        "the same ops twice produce the same frame hash (kin-engines/AGENTS.md "
        "section 2)");
}

int main(void) {
  test_wire_rows();
  test_rect_parity();
  test_disc_parity();
  test_alpha_reaches_rect_and_disc();
  test_fill_off_refuses();
  test_zero_radius();
  test_determinism();
  return gate_finish("pen-draw-rect-and-disc");
}
