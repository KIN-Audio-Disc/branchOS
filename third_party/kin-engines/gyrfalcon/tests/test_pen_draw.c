/* test_pen_draw.c — gate `pen-draw-rect-and-disc` (wire v4: the pen's alpha
 * reaches the rect and the disc through fill_rect and circle).
 *
 * WHAT THIS GATE IS NOW, and why it is not the v3 gate. Wire v3 added two
 * dedicated pen ops — `pen_rect` (81) and `pen_disc` (82) — that carried their
 * geometry and no colour, reading the pen's fill for their ink. Wire v4 RETIRED
 * both into the survivors that already had a wire colour: `pen_rect` became
 * `fill_rect` (2) and `pen_disc` became `circle` (4), exactly as `blit` became
 * `image`, `text`/`text_angle`/`text_styled` became `text_run`. ops/ops.json no
 * longer holds rows 81 or 82 and the generated layout table does not publish
 * them, so the claim this file proves is the merged one: ONE rect op and ONE
 * disc op, each carrying its own ink, each passing that ink through the
 * executor's single pen-to-paint helper (pen_paint, src/ops_exec.c) so the
 * pen's alpha is honoured on the path every consumer already emits.
 *
 * Claims gated here, quoted from ops/ops.json `fill_rect`, `circle`,
 * `no_fill`, `pen_alpha` and include/gyrfalcon_color.h:
 *
 *  1. The retirement left nothing behind: opcodes 81 and 82 have no generated
 *     layout row, are classified unsupported, and are refused by name with
 *     KDP's GFX_EXEC_RETIRED_REASON; fill_rect and circle keep v3's field
 *     offsets byte for byte, so
 *     a producer that already emitted them is unaffected by the merge.
 *
 *  2. "at the default alpha 255 this op produces exactly" the direct engine
 *     call — five rect geometries (a 1x1, an ordinary box, a negative origin, a
 *     box past the panel edge, a box larger than the panel) and circle at
 *     r = 0, 1, 2, 37, 120 with an off-panel centre are drawn both ways and the
 *     WORK BUFFERS memcmp'd, plus the cost record. In v3 this compared
 *     pen_rect to fill_rect; the two are one opcode now, so the reference is
 *     what it always was underneath: c_rect and c_disc with an opaque
 *     lk_cpaint_solid.
 *
 *  3. "and at alpha 128 exactly" that reference "at half coverage - which is
 *     the case that proves the alpha is wired through instead of dropped" — the
 *     128 frame is compared to the verb with ink at 128 AND asserted to DIFFER
 *     from the 255 frame, so the equality cannot hold by an alpha that is being
 *     ignored.
 *
 *  4. "ONE rect rasteriser, one edge rule, no second place for coverage to
 *     drift" — beyond the memcmp, the near edge pixel (x+w-1) is inked and the
 *     far edge pixel (x+w) is not, and the same on the row axis, in both ops.
 *
 *  5. The wire colour is the ink, and the pen does not override it: a fill pen
 *     of a DIFFERENT colour set before the op changes no pixel, because
 *     pen_paint takes the fill's ALPHA and the op's own colour. This is the
 *     assertion that replaced v3's "with the fill OFF it draws NOTHING".
 *     THE no_fill GATE MOVED TO THE PRODUCER, and that is a deliberate wire-v4
 *     decision, not a test rewrite: `pen_rect`/`pen_disc` carried no colour, so
 *     "fill off" was the only thing that could stop them painting and the
 *     executor had to consult c_pen_fill_enabled. `fill_rect`/`circle` carry
 *     their ink on the wire, so `no_fill` cannot mute them without the executor
 *     second-guessing a payload that names its colour — and v3 already drew a
 *     fill_rect after `no_fill`, so muting it now would be a silent behaviour
 *     change dressed up as a consolidation. The producer (the leafOS sketch
 *     builder) therefore does not emit a fill_rect while its pen's fill is off;
 *     the executor draws what it is told. Section 5 proves exactly that,
 *     because a gate that asserted "fill_rect with no_fill draws nothing" would
 *     be asserting something FALSE.
 *
 *  6. "r 0 is NOT a skip: the op reached the verb and the verb drew nothing"
 *     for an empty shape — here, byte-identical to c_disc at r 0, whose rule
 *     keeps the lattice's single centre pixel, so the op does not get to invent
 *     a different answer for r 0.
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
#define C_OTHER 0x07E0U /* RGB565 green: a pen colour the op must NOT take */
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

/* The ink at an explicit alpha: widen the 565 word (which answers a = 255) and
 * overwrite the coverage. This is what a caller had to do before the pen
 * carried an alpha, and it is the reference BOTH the op and pen_paint are
 * measured against. */
static lk_cpaint legacy_paint(uint16_t colour565, uint8_t alpha) {
  lk_rgba ink = gfx_rgb565_to_rgba(colour565);
  ink.a = alpha;
  return lk_cpaint_solid(ink);
}

/* ---- 0. the retirement left no row behind ----------------------------- */

static void test_wire_rows(void) {
  /* Wire v4 retired pen_rect and pen_disc; wire v5 RESERVES their numbers.
   * The generated retired macros name them now, so the check is against those
   * rows and the active layout table, not against numbers retyped here. */
  CHECK(gfx_op_layout_find(GFX_RETIRED_OP_PEN_RECT) == NULL &&
            gfx_op_layout_find(GFX_RETIRED_OP_PEN_DISC) == NULL,
        "the generated layout table publishes no row for the retired pen_rect "
        "and pen_disc: they were folded into fill_rect and circle by wire v4");
  CHECK(gfx_op_supported(GFX_RETIRED_OP_PEN_RECT) == 0 &&
            gfx_op_supported(GFX_RETIRED_OP_PEN_DISC) == 0,
        "the executor classifies neither retired opcode as supported");
  CHECK(strcmp(gfx_op_retired_name(GFX_RETIRED_OP_PEN_RECT),
               GFX_RETIRED_OP_PEN_RECT_NAME) == 0 &&
            strcmp(gfx_op_retired_name(GFX_RETIRED_OP_PEN_DISC),
                   GFX_RETIRED_OP_PEN_DISC_NAME) == 0,
        "and both retired ids are named from the generated catalogue");
  CHECK(strcmp(gfx_op_unsupported_reason(GFX_RETIRED_OP_PEN_RECT),
               GFX_EXEC_RETIRED_REASON) == 0 &&
            strcmp(gfx_op_unsupported_reason(GFX_RETIRED_OP_PEN_DISC),
                   GFX_EXEC_RETIRED_REASON) == 0,
        "their reason is KDP's own KDP_RETIRED_OPCODE, not an unknown-op skip");

  /* The survivors keep v3's geometry byte for byte, so a producer that already
   * emitted fill_rect or circle is untouched by the merge. */
  CHECK((unsigned)GFX_OP_FILL_RECT_X_OFF == 0U &&
            (unsigned)GFX_OP_FILL_RECT_Y_OFF == 2U &&
            (unsigned)GFX_OP_FILL_RECT_W_OFF == 4U &&
            (unsigned)GFX_OP_FILL_RECT_H_OFF == 6U &&
            (unsigned)GFX_OP_FILL_RECT_COLOUR_OFF == 8U,
        "fill_rect's payload is unchanged: i16 x at 0, i16 y at 2, u16 w at 4, "
        "u16 h at 6, u16 colour at 8 - the geometry pen_rect inherited sits "
        "exactly where it always did");
  CHECK((unsigned)GFX_OP_CIRCLE_CX_OFF == 0U &&
            (unsigned)GFX_OP_CIRCLE_CY_OFF == 2U &&
            (unsigned)GFX_OP_CIRCLE_R_OFF == 4U &&
            (unsigned)GFX_OP_CIRCLE_COLOUR_OFF == 6U,
        "circle's payload is unchanged: i16 cx at 0, i16 cy at 2, u16 r at 4, "
        "u16 colour at 6");
  CHECK((unsigned)GFX_OP_FILL_RECT_PAYLOAD == 10U &&
            (unsigned)GFX_OP_CIRCLE_PAYLOAD == 8U,
        "and the fixed payloads are the ten and eight bytes v3 had: the merge "
        "DELETED two rows, it did not widen two others");

  CHECK(gfx_op_supported((uint8_t)GFX_OP_FILL_RECT) == 1 &&
            gfx_op_supported((uint8_t)GFX_OP_CIRCLE) == 1,
        "the executor classifies BOTH survivors as SUPPORTED: c_rect and c_disc "
        "exist and are wired");
  CHECK(gfx_op_unsupported_reason((uint8_t)GFX_OP_FILL_RECT) == NULL &&
            gfx_op_unsupported_reason((uint8_t)GFX_OP_CIRCLE) == NULL,
        "a supported opcode carries no reason string");
}

/* ---- 1. fill_rect against the verb, at the default alpha --------------- */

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
  size_t k;

  for (k = 0U; k < sizeof(k_rects) / sizeof(k_rects[0]); ++k) {
    const rect_case *rc = &k_rects[k];
    lk_ccanvas via_ops;
    lk_ccanvas via_verb;
    gfx_op_writer w;
    gfx_exec_result r_ops;
    gfx_stats r_verb;

    fresh(&via_ops, g_work_a);
    CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, (uint8_t)(k + 1U)) == GFX_OP_OK,
          "the fill_rect frame opens");
    CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
    CHECK(gfx_emit_fill_rect(&w, rc->x, rc->y, rc->w, rc->h, C_INK) ==
              GFX_OP_OK,
          "fill_rect emitted with the ink on the wire");
    CHECK(gfx_op_end(&w) == GFX_OP_OK, "the fill_rect frame closes");
    r_ops = gfx_exec_frame(&via_ops, g_frame, gfx_op_frame_len(&w));
    CHECK(r_ops.status == GFX_EXEC_OK && r_ops.ops_skipped == 0,
          "the fill_rect frame executes and skips nothing");

    fresh(&via_verb, g_work_b);
    c_clear(&via_verb, gfx_rgb565_to_rgba(C_BACK));
    c_rect(&via_verb, rc->x, rc->y, rc->w, rc->h,
           lk_cpaint_solid(gfx_rgb565_to_rgba(C_INK)));
    r_verb = c_stats_get(&via_verb);

    CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
          "fill_rect produces EXACTLY c_rect's frame at the default alpha 255: "
          "one rect rasteriser, one edge rule, no second span loop to drift");
    CHECK(hash_of(g_work_a) == hash_of(g_work_b), "... and hashes the same");
    CHECK(r_ops.stats.touched_pixels == r_verb.touched_pixels &&
              r_ops.stats.dirty_lines == r_verb.dirty_lines,
          "... and the cost record is identical: a verb that reached the same "
          "pixels by visiting different ones would not be the same rule");
  }

  /* The edge, stated arithmetically rather than only as a hash: for a box near
   * the panel centre (where the round aperture lets every column through, so
   * the probe is about the RECT and not about the panel's rim), the last inside
   * column is inked and the first outside column is the backdrop. */
  {
    lk_ccanvas via_ops;
    gfx_op_writer w;
    const lk_rgba ink = gfx_rgb565_to_rgba(C_INK);

    fresh(&via_ops, g_work_a);
    CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 20U) == GFX_OP_OK,
          "the edge frame opens");
    CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
    CHECK(gfx_emit_fill_rect(&w, 100, 100, 30, 20, C_INK) == GFX_OP_OK,
          "fill_rect emitted");
    CHECK(gfx_op_end(&w) == GFX_OP_OK, "the edge frame closes");
    CHECK(gfx_exec_frame(&via_ops, g_frame, gfx_op_frame_len(&w)).status ==
              GFX_EXEC_OK,
          "the edge frame executes");
    CHECK(rgb_is(c_get(&via_ops, 100, 100), ink),
          "fill_rect inks its near edge (x = 100)");
    CHECK(rgb_is(c_get(&via_ops, 129, 100), ink),
          "... and its last inside column (x + w - 1 = 129)");
    CHECK(rgb_is(c_get(&via_ops, 130, 100), gfx_rgb565_to_rgba(C_BACK)),
          "... and NOT the far edge (x + w = 130): inclusive near, exclusive "
          "far, exactly the coverage fill_rect documents");
    CHECK(rgb_is(c_get(&via_ops, 100, 119), ink) &&
              rgb_is(c_get(&via_ops, 100, 120), gfx_rgb565_to_rgba(C_BACK)),
          "... and the same on the row axis: inclusive near, exclusive far");
  }
}

/* ---- 2. circle against the verb, at the default alpha ----------------- */

static void test_disc_parity(void) {
  static const int radii[] = {0, 1, 2, 37, 120};
  static const int16_t centres[][2] = {{120, 120}, {0, 0}, {239, 239}, {300, 300}};
  size_t k;
  size_t j;

  for (j = 0U; j < sizeof(centres) / sizeof(centres[0]); ++j) {
    for (k = 0U; k < sizeof(radii) / sizeof(radii[0]); ++k) {
      lk_ccanvas via_ops;
      lk_ccanvas via_verb;
      gfx_op_writer w;
      gfx_exec_result r_ops;
      gfx_stats r_verb;

      fresh(&via_ops, g_work_a);
      CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, (uint8_t)(30U + k)) ==
                GFX_OP_OK,
            "the circle frame opens");
      CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
      CHECK(gfx_emit_circle(&w, centres[j][0], centres[j][1],
                            (uint16_t)radii[k], C_INK) == GFX_OP_OK,
            "circle emitted with the ink on the wire");
      CHECK(gfx_op_end(&w) == GFX_OP_OK, "the circle frame closes");
      r_ops = gfx_exec_frame(&via_ops, g_frame, gfx_op_frame_len(&w));
      CHECK(r_ops.status == GFX_EXEC_OK && r_ops.ops_skipped == 0,
            "the circle frame executes and skips nothing (r 0 included: the op "
            "reached the verb, it was not refused)");

      fresh(&via_verb, g_work_b);
      c_clear(&via_verb, gfx_rgb565_to_rgba(C_BACK));
      c_disc(&via_verb, centres[j][0], centres[j][1], radii[k],
             lk_cpaint_solid(gfx_rgb565_to_rgba(C_INK)));
      r_verb = c_stats_get(&via_verb);

      CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
            "circle produces EXACTLY c_disc's frame: the engine's one integer "
            "lattice, reached through the same c_disc and not a span walk of "
            "its own");
      CHECK(r_ops.stats.touched_pixels == r_verb.touched_pixels,
            "... and accepted exactly the same pixels");
    }
  }

  /* The rim, arithmetically: at (120,120) r = 40 the 0-degree lattice point is
   * inked and the pixel past it is not - the predicate circle documents, so it
   * cannot be off by one at the rim. */
  {
    lk_ccanvas via_ops;
    gfx_op_writer w;
    const lk_rgba ink = gfx_rgb565_to_rgba(C_INK);

    fresh(&via_ops, g_work_a);
    CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 50U) == GFX_OP_OK,
          "the rim frame opens");
    CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
    CHECK(gfx_emit_circle(&w, 120, 120, 40, C_INK) == GFX_OP_OK,
          "circle emitted");
    CHECK(gfx_op_end(&w) == GFX_OP_OK, "the rim frame closes");
    CHECK(gfx_exec_frame(&via_ops, g_frame, gfx_op_frame_len(&w)).status ==
              GFX_EXEC_OK,
          "the rim frame executes");
    CHECK(rgb_is(c_get(&via_ops, 160, 120), ink),
          "circle inks the lattice point at 0 degrees (cx + r = 160)");
    CHECK(rgb_is(c_get(&via_ops, 161, 120), gfx_rgb565_to_rgba(C_BACK)),
          "... and NOT the pixel past it: the lattice rule, not a second span "
          "walk with its own idea of the rim");
  }
}

/* ---- 3. the alpha is wired through, not dropped (128) ---------------- */

/* The same geometry at alpha 128, compared to the verb at 128 - the only
 * comparison that distinguishes "the alpha reached the rasteriser" (through
 * pen_paint) from "the op happens to be opaque everywhere". */
static void test_alpha_reaches_rect_and_disc(void) {
  lk_ccanvas via_ops;
  lk_ccanvas direct;
  lk_ccanvas opaque;
  gfx_op_writer w;
  gfx_exec_result result;

  /* --- the rect --- */
  fresh(&via_ops, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 51U) == GFX_OP_OK,
        "the alpha-128 fill_rect frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "pen_alpha 128 emitted");
  CHECK(gfx_emit_fill_rect(&w, 60, 60, 90, 90, C_INK) == GFX_OP_OK,
        "fill_rect emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the alpha-128 fill_rect frame closes");
  result = gfx_exec_frame(&via_ops, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK && result.ops_skipped == 0,
        "the alpha-128 fill_rect frame executes and skips nothing");

  fresh(&direct, g_work_b);
  c_clear(&direct, gfx_rgb565_to_rgba(C_BACK));
  c_rect(&direct, 60, 60, 90, 90, legacy_paint(C_INK, 128U));
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "fill_rect at alpha 128 is BYTE-IDENTICAL to the same rect drawn with "
        "lk_cpaint_solid at 128: pen_paint overwrites the coverage with the "
        "pen's alpha and the coverage rule stays c_rect's");
  CHECK(result.stats.touched_pixels == c_stats_get(&direct).touched_pixels,
        "... and it accepted the same pixels");

  /* The negative control: 128 is not 255, so the equality above cannot hold by
   * an alpha that is being ignored. */
  fresh(&opaque, g_work_b);
  CHECK(gfx_op_begin(&w, g_frame_b, FRAME_CAP, 52U) == GFX_OP_OK,
        "the opaque fill_rect frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_pen_alpha(&w, 255U) == GFX_OP_OK, "pen_alpha 255 emitted");
  CHECK(gfx_emit_fill_rect(&w, 60, 60, 90, 90, C_INK) == GFX_OP_OK,
        "the same fill_rect emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the opaque fill_rect frame closes");
  CHECK(gfx_exec_frame(&opaque, g_frame_b, gfx_op_frame_len(&w)).status ==
            GFX_EXEC_OK,
        "the opaque fill_rect executes");
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) != 0,
        "an OPAQUE fill_rect differs from the alpha-128 one: the alpha reached "
        "the rasteriser instead of being dropped on the way");

  /* --- the disc, same pair --- */
  fresh(&via_ops, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 53U) == GFX_OP_OK,
        "the alpha-128 circle frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "pen_alpha 128 emitted");
  CHECK(gfx_emit_circle(&w, 120, 120, 70, C_INK) == GFX_OP_OK, "circle emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the alpha-128 circle frame closes");
  result = gfx_exec_frame(&via_ops, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK && result.ops_skipped == 0,
        "the alpha-128 circle frame executes and skips nothing");

  fresh(&direct, g_work_b);
  c_clear(&direct, gfx_rgb565_to_rgba(C_BACK));
  c_disc(&direct, 120, 120, 70, legacy_paint(C_INK, 128U));
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "circle at alpha 128 is byte-identical to c_disc at 128: the lattice is "
        "c_disc's and the coverage is the pen's");
  CHECK(result.stats.touched_pixels == c_stats_get(&direct).touched_pixels,
        "... and it accepted the same pixels");
}

/* ---- 4. the pen's alpha modulates the ink, and the pen's colour does not
 *         replace it (v4: the no_fill gate lives in the producer) --------- */

static void test_pen_modulates_but_does_not_recolour(void) {
  lk_ccanvas c;
  lk_ccanvas reference;
  gfx_op_writer w;
  gfx_exec_result result;
  const lk_rgba ink = gfx_rgb565_to_rgba(C_INK);

  /* A fill pen of a DIFFERENT colour, and no_fill, both set before the two
   * draws. Neither may change a pixel: the ink is the wire's, the pen supplies
   * the alpha only. THE no_fill GATE MOVED TO THE PRODUCER — see the file
   * header, claim 5. In v3 this frame drew nothing and skipped two ops; the
   * survivors carry their own colour, so they draw, and asserting otherwise
   * would be asserting something false. */
  fresh(&c, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 60U) == GFX_OP_OK,
        "the pen-state frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(&w, C_OTHER) == GFX_OP_OK,
        "a fill pen of a DIFFERENT colour is set: the recolour a sloppy "
        "implementation would take");
  CHECK(gfx_emit_stroke(&w, C_OTHER, 4) == GFX_OP_OK,
        "a stroke pen is set too: the borrow a sloppy implementation makes");
  CHECK(gfx_emit_no_fill(&w) == GFX_OP_OK, "no_fill emitted");
  CHECK(gfx_emit_fill_rect(&w, 10, 10, 60, 60, C_INK) == GFX_OP_OK,
        "fill_rect emitted");
  CHECK(gfx_emit_circle(&w, 180, 180, 50, C_INK) == GFX_OP_OK, "circle emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the pen-state frame closes");
  result = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "the pen-state frame executes");
  CHECK(result.ops_skipped == 0,
        "neither survivor is skipped with the fill off: fill_rect and circle "
        "carry their own ink, so the no_fill gate lives in the producer and the "
        "executor draws what it is told");
  /* Sampled at the rect's MIDDLE, not its corner: this canvas carries the
   * panel's round aperture, so a corner pixel can be outside the circle for a
   * reason that has nothing to do with the op. */
  CHECK(rgb_is(c_get(&c, 40, 40), ink) && rgb_is(c_get(&c, 180, 180), ink),
        "both shapes are inked in the WIRE's colour: the pen's fill colour is "
        "not the rect's ink and the pen's stroke colour is not the disc's");
  /* The state the frame left behind belongs to THIS frame, not the next one. */
  CHECK(c_pen_stroke_enabled(&c) == 1 && c_pen_fill_enabled(&c) == 0,
        "the pen state is exactly what this frame said: stroke on, fill off");

  /* ... and the alpha is what the pen DOES contribute. */
  fresh(&reference, g_work_b);
  c_clear(&reference, gfx_rgb565_to_rgba(C_BACK));
  c_rect(&reference, 10, 10, 60, 60, legacy_paint(C_INK, 128U));
  c_disc(&reference, 180, 180, 50, legacy_paint(C_INK, 128U));

  fresh(&c, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 61U) == GFX_OP_OK,
        "the alpha-128 pair frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "pen_alpha 128 emitted");
  CHECK(gfx_emit_fill_rect(&w, 10, 10, 60, 60, C_INK) == GFX_OP_OK,
        "fill_rect emitted");
  CHECK(gfx_emit_circle(&w, 180, 180, 50, C_INK) == GFX_OP_OK, "circle emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the alpha-128 pair frame closes");
  CHECK(gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w)).status == GFX_EXEC_OK,
        "the alpha-128 pair frame executes");
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "at alpha 128 both survivors are byte-identical to the verbs drawn at "
        "half coverage: the pen's one contribution to the ink is its alpha, and "
        "it reaches both");
}

/* ---- 5. r 0 is the lattice's unit pixel, exactly as c_disc's ------------ */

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
  CHECK(gfx_emit_fill(&w, C_INK) == GFX_OP_OK, "the fill pen emitted");
  CHECK(gfx_emit_circle(&w, 120, 120, 0, C_INK) == GFX_OP_OK,
        "a r-0 circle emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the r-0 frame closes");
  result = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
  CHECK(result.status == GFX_EXEC_OK, "the r-0 frame executes");
  CHECK(result.ops_drawn == 3 && result.ops_skipped == 0,
        "r 0 is NOT a skip: the op reached the verb and the verb applied its "
        "own rule — the executor does not second-guess a radius the verb owns");

  /* What that rule IS: dx*dx + dy*dy <= r*r at r = 0 keeps exactly the centre
   * pixel (the lattice's unit pixel, gyrfalcon_color.h c_ellipse names it).
   * Proving the op agrees with c_disc here is the point; inventing a different
   * answer for r = 0 in the executor is the drift this gate exists to stop. */
  fresh(&direct, g_work_b);
  c_clear(&direct, gfx_rgb565_to_rgba(C_BACK));
  c_disc(&direct, 120, 120, 0, lk_cpaint_solid(ink));
  CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
        "a r-0 circle is byte-identical to c_disc at r 0: one lattice, one "
        "answer, no special case in the op");
  CHECK(rgb_is(c_get(&c, 120, 120), ink),
        "... and that answer is the single centre pixel, inked");
  CHECK(result.stats.touched_pixels == c_stats_get(&direct).touched_pixels,
        "... exactly the pixels the direct verb accepted, and no more: the unit "
        "pixel, not an empty shape and not a wider one");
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
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "pen_alpha emitted");
  CHECK(gfx_emit_fill_rect(&w, 20, 30, 80, 60, C_INK) == GFX_OP_OK,
        "fill_rect emitted");
  CHECK(gfx_emit_circle(&w, 160, 150, 55, C_INK) == GFX_OP_OK, "circle emitted");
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
  test_pen_modulates_but_does_not_recolour();
  test_zero_radius();
  test_determinism();
  return gate_finish("pen-draw-rect-and-disc");
}
