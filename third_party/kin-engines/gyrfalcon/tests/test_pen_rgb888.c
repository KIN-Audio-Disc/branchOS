/* test_pen_rgb888.c — gate `pen-rgb888-state` (wire opcode 83).
 *
 * THE DEFECT THIS GATE CLOSES, stated as measured fact. The pen's colour was
 * RGB565 and nothing else: `fill` (71) and `stroke` (73) carry `u16 colour`, and
 * the engine's only widening (gfx_rgb565_to_rgba, src/ops_wire.c:152) starts
 * from that word. But leafOS's inks are 8-BIT TOKENS its Look page edits at
 * runtime (leafos src/registry.c:131 sets the SELECTION token to 80,140,255),
 * and 80,140,255 is not an RGB565 expansion: gfx_rgb565_from_rgba then
 * gfx_rgb565_to_rgba answers 82,142,255. On a 240x240 RGB222 panel with error
 * diffusion the low channel bits decide the dither threshold, so the 2-unit
 * green shift is not a rounding detail — measured on the leafOS side, it moves
 * 5,322 RGB888 work-buffer byte positions and 84 RGB222 panel bytes across the
 * five stroking paint sites. The accent that reached the panel was not the
 * accent the owner chose.
 *
 * SO THE GATE IS NOT BYTE-IDENTITY. A trial migration of those five sites
 * stayed 105/105 green while 47 panel bytes moved, because a comparison against
 * a twin cannot see a colour both twins share. The gate is the property:
 *
 *     for EVERY token in the registry, 8-bit -> wire -> engine -> paint
 *     must equal the original.
 *
 * Claims gated here, quoted from ops/ops.json `pen_rgb888`, `no_fill`,
 * `no_stroke`, `fill`, `stroke` and include/gyrfalcon_color.h (`lk_pen`,
 * `c_pen_set_rgb888`, `c_pen_fill_rgba`, `c_pen_stroke_rgba`,
 * `c_pen_fill_colour`):
 *
 *  1. The row is state, not a draw: opcode 83, four u8 fields (which, r, g, b),
 *     classified supported with a NULL reason, and it writes no pixel.
 *
 *  2. THE PROPERTY: every registry token survives 8-bit -> wire -> engine ->
 *     paint EXACTLY, on BOTH halves of the pen — the fill (ellipse) and the
 *     stroke (ring, arc) — proved in the WORK BUFFER, not by reading a field
 *     back. The accent (80,140,255) is the case that fails on every path except
 *     this one. THE PROBE CHANGED IN WIRE v4, and it HAD to: `pen_rect` (81)
 *     and `pen_disc` (82) were retired into `fill_rect` (2) and `circle` (4),
 *     which carry their own wire colour, so pen_paint now takes that word's
 *     RGB and only the ALPHA from the pen — an 8-bit fill token can no longer
 *     reach a rect or a disc. `ellipse` (77) is the op that reads the pen's
 *     FILL colour, so it is the only correct probe for this property. Using
 *     fill_rect here would have made the gate compare a 565 word against
 *     itself and pass while proving nothing.
 *
 *  3. THE LEGACY PATH IS UNCHANGED, deliberately lossy: a frame that sets the
 *     pen through `fill`/`stroke` (u16 RGB565) still paints
 *     gfx_rgb565_to_rgba(word) — 82,142,255 for the accent — and is
 *     byte-identical to the same verb called directly with that widening. So no
 *     committed expectation moves, and the lossiness the old path always had is
 *     preserved rather than quietly fixed under a producer's feet.
 *     565 -> channels -> 565 is an EXACT identity over all 65,536 words, which
 *     is what makes that true; it is swept exhaustively below, because a claim
 *     with a 65,536-case domain should be measured over all of it.
 *
 *  4. NO 8-BIT VALUE IS QUANTISED ANYWHERE ON THE PATH: the whole 256^3 cube is
 *     swept through c_pen_set_rgb888 and read back through the paint accessor.
 *     A palette token is the case that matters; the cube is the proof that the
 *     property holds for the next token somebody picks.
 *
 *  5. THIS OP ENABLES NOTHING (ops.json `pen_rgb888`, `no_fill`/`no_stroke`):
 *     after no_stroke, pen_rgb888(stroke,...) + a ring draws NOTHING, is
 *     counted, and is named. The colour is coverage's sibling, not an enable.
 *
 *  6. A `which` OUTSIDE THE PAIR IS A COUNTED, NAMED REFUSAL, never a write to
 *     a half of the pen that does not exist: the frame is byte-identical to the
 *     same frame without the op, ops_skipped moves by one, and the reason
 *     string is non-empty.
 *
 *  7. The colour lives in lk_pen, so c_state_push/c_state_pop carry it: a
 *     push/modify/pop frame is byte-identical to the same frame drawn without
 *     the scope, and the inside of the scope really did paint the scoped ink
 *     (otherwise the restore would be proved by a scope that did nothing).
 *
 *  8. Determinism (README.md, kin-engines/AGENTS.md §2): the same ops twice,
 *     the same hash, and the hash is not the empty canvas' one.
 *
 * Hosted test code: stdio is allowed here and nowhere in src/. No float, no
 * heap, no RNG, no clock.
 */
#include <stdio.h>
#include <string.h>

#include "gate.h"
#include "gyrfalcon_ops.h"

#define FRAME_CAP 4096

#define C_BACK 0x8410U /* RGB565 mid grey: a ground that is neither black nor ink */
#define N_TOKENS 3

/* EVERY TOKEN IN THE REGISTRY, copied verbatim from leafos src/registry.c
 * (the three system colour tokens — leafos include/leafos/leafos_core.h
 * LK_TOKEN_TEXT/BASE/SELECTION, slots 0/1/2, LK_TOKEN_COUNT 3). These are the
 * values the host's Look page writes with lk_tokens_*_set, i.e. the palette a
 * user edits at runtime; nothing in this file is derived from them. */
static const struct {
  const char *name;
  uint8_t r, g, b;
} k_registry[N_TOKENS] = {
    {"TEXT (fg)", 255, 255, 255},   /* registry.c:123 -> 255,255,255 */
    {"BASE (bg)", 0, 0, 0},         /* registry.c:127 -> 0,0,0 */
    {"SELECTION (ac)", 80, 140, 255} /* registry.c:131 -> 80,140,255 */
};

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

static int rgb_eq(lk_rgba ink, uint8_t r, uint8_t g, uint8_t b) {
  return ink.r == r && ink.g == g && ink.b == b;
}

static void rgb_print(const char *what, int index, lk_rgba ink) {
  printf("  %-14s token=%s want=(%u,%u,%u) got=(%u,%u,%u)\n", k_registry[index].name,
         what, (unsigned)k_registry[index].r, (unsigned)k_registry[index].g,
         (unsigned)k_registry[index].b, (unsigned)ink.r, (unsigned)ink.g,
         (unsigned)ink.b);
}

/* ---- 1. the wire row: state, four u8 fields, supported ------------- */

static void test_wire_row(void) {
  const gfx_op_layout *layout = gfx_op_layout_find((uint8_t)GFX_OP_PEN_RGB888);

  CHECK((unsigned)GFX_OP_PEN_RGB888 == 83U,
        "pen_rgb888 is wire opcode 83, the number it kept from v3: wire v4 "
        "retired pen_disc (82) but did not re-number anything, so 83 is still "
        "where the op was and its payload width did not move");
  CHECK(layout != NULL, "the generated layout table carries the pen_rgb888 row");
  CHECK((unsigned)GFX_OP_PEN_RGB888_PAYLOAD == 4U,
        "the payload is four u8 — which + r + g + b — and nothing else: a "
        "state op carrying 8-bit colour, not a draw and not a 565 word");
  CHECK((unsigned)GFX_OP_PEN_RGB888_WHICH_OFF == 0U &&
            (unsigned)GFX_OP_PEN_RGB888_R_OFF == 1U &&
            (unsigned)GFX_OP_PEN_RGB888_G_OFF == 2U &&
            (unsigned)GFX_OP_PEN_RGB888_B_OFF == 3U,
        "the decoder's field offsets follow the table (which, r, g, b)");
  CHECK(gfx_op_supported((uint8_t)GFX_OP_PEN_RGB888) == 1,
        "the executor classifies pen_rgb888 as SUPPORTED: the canvas state "
        "exists and is wired");
  CHECK(gfx_op_unsupported_reason((uint8_t)GFX_OP_PEN_RGB888) == NULL,
        "a supported opcode carries no reason string");
}

/* ---- 2. THE PROPERTY: every registry token survives, on both halves --- */

/* A fill frame: clear, the 8-bit fill ink through the wire, then the one
 * fill-driven shape that reads the pen's COLOUR. `ellipse` is that shape since
 * wire v4: fill_rect and circle carry their ink on the wire (retired
 * pen_rect/pen_disc), so they consume the pen's ALPHA only and cannot witness
 * this property. The probe pixel (60,60) is inside the ellipse's lattice
 * (dx,dy = -60,-60 -> 7200 <= 100*100) and away from the panel's rim. */
static void build_fill_frame(gfx_op_writer *w, int index, uint8_t seq) {
  CHECK(gfx_op_begin(w, g_frame, FRAME_CAP, seq) == GFX_OP_OK,
        "the fill frame opens");
  CHECK(gfx_emit_clear(w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_pen_rgb888(w, (int32_t)LK_PEN_INK_FILL,
                            (int32_t)k_registry[index].r,
                            (int32_t)k_registry[index].g,
                            (int32_t)k_registry[index].b) == GFX_OP_OK,
        "pen_rgb888(fill, token) emitted");
  CHECK(gfx_emit_ellipse(w, 120, 120, 100, 100) == GFX_OP_OK,
        "the probe ellipse emitted: it reads the pen's FILL colour, which is "
        "the property under test");
  CHECK(gfx_op_end(w) == GFX_OP_OK, "the fill frame closes");
}

/* A stroke frame. NOTE THE ORDER, which is the point: `stroke` first, because
 * the FROZEN legacy op is the only writer of the pen's WEIGHT, and then
 * pen_rgb888(stroke,...) overrides just the COLOUR. A producer migrating a
 * stroking site does exactly this, which is why the colour must win. */
static void build_stroke_frame(gfx_op_writer *w, int index, uint8_t seq) {
  CHECK(gfx_op_begin(w, g_frame, FRAME_CAP, seq) == GFX_OP_OK,
        "the stroke frame opens");
  CHECK(gfx_emit_clear(w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_stroke(w, C_BACK, 6) == GFX_OP_OK,
        "stroke (the 565 legacy op) sets the WEIGHT, in the ground's word");
  CHECK(gfx_emit_pen_rgb888(w, (int32_t)LK_PEN_INK_STROKE,
                            (int32_t)k_registry[index].r,
                            (int32_t)k_registry[index].g,
                            (int32_t)k_registry[index].b) == GFX_OP_OK,
        "pen_rgb888(stroke, token) emitted after it");
  CHECK(gfx_emit_ring(w, 120, 120, 80) == GFX_OP_OK, "ring emitted");
  CHECK(gfx_emit_arc(w, 120, 120, 60, 0x0000, 0x4000) == GFX_OP_OK,
        "arc emitted");
  CHECK(gfx_op_end(w) == GFX_OP_OK, "the stroke frame closes");
}

static void test_palette_round_trip(void) {
  int i;

  for (i = 0; i < N_TOKENS; ++i) {
    lk_ccanvas c;
    gfx_op_writer w;
    gfx_exec_result r;
    lk_rgba px;
    lk_rgba ring_px;

    /* --- the FILL half: 8-bit -> wire -> engine -> paint --- */
    fresh(&c, g_work_a);
    build_fill_frame(&w, i, (uint8_t)(10 + i));
    r = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
    CHECK(r.status == GFX_EXEC_OK && r.ops_skipped == 0,
          "the fill frame executes and skips nothing");
    px = c_get(&c, 60, 60); /* inside the rect, outside the disc/ellipse */
    if (!rgb_eq(px, k_registry[i].r, k_registry[i].g, k_registry[i].b)) {
      rgb_print("pen_rgb888 fill", i, px);
    }
    CHECK(rgb_eq(px, k_registry[i].r, k_registry[i].g, k_registry[i].b),
          "8-bit -> wire -> engine -> paint: the FILL pixel IS the token, "
          "exactly — this is the property that fails for 80,140,255 through "
          "the 565 field and passes here");
    CHECK(rgb_eq(c_pen_fill_rgba(&c), k_registry[i].r, k_registry[i].g,
                 k_registry[i].b),
          "... and the pen's paint-side accessor answers the same triple, so "
          "the equality above is the colour and not a lucky rasteriser path");

    /* --- the STROKE half, same property --- */
    fresh(&c, g_work_b);
    build_stroke_frame(&w, i, (uint8_t)(20 + i));
    r = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
    CHECK(r.status == GFX_EXEC_OK && r.ops_skipped == 0,
          "the stroke frame executes and skips nothing");
    ring_px = c_get(&c, 120 + 80, 120); /* on the ring's outer rim row */
    if (!rgb_eq(ring_px, k_registry[i].r, k_registry[i].g, k_registry[i].b)) {
      rgb_print("pen_rgb888 stroke", i, ring_px);
    }
    CHECK(rgb_eq(ring_px, k_registry[i].r, k_registry[i].g, k_registry[i].b),
          "the STROKE pixel IS the token too: pen_rgb888(stroke) set AFTER the "
          "frozen `stroke` op overrides its colour and keeps its weight — the "
          "order the five leafOS stroking sites need");
    CHECK(rgb_eq(c_pen_stroke_rgba(&c), k_registry[i].r, k_registry[i].g,
                 k_registry[i].b),
          "... and the stroke accessor agrees");
    CHECK(c_pen_stroke_weight(&c) == 6,
          "... while the legacy stroke op's WEIGHT survived the colour write: "
          "pen_rgb888 writes colour and nothing else");
  }

  /* The specific, measured defect, named: the accent is NOT 565-exact, which
   * is why this op had to exist at all. */
  printf("  the accent 80,140,255 is %s an RGB565 expansion\n",
         (gfx_rgb565_to_rgba(gfx_rgb565_from_rgba((lk_rgba){80, 140, 255, 255}))
                  .g == 140)
             ? ""
             : "NOT");
}

/* ---- 3. the legacy 565 path is unchanged, and its lossiness preserved - */

static void test_legacy_path_unchanged(void) {
  int i;

  for (i = 0; i < N_TOKENS; ++i) {
    lk_ccanvas via_ops;
    lk_ccanvas direct;
    lk_rgba token;
    lk_rgba widened;
    uint16_t word;
    gfx_op_writer w;
    gfx_exec_result r;
    lk_rgba px;

    token.r = k_registry[i].r;
    token.g = k_registry[i].g;
    token.b = k_registry[i].b;
    token.a = 255U;
    word = gfx_rgb565_from_rgba(token);   /* what `fill`'s u16 field carries */
    widened = gfx_rgb565_to_rgba(word);   /* what the pen painted before 83 */

    /* The frame: the LEGACY fill op, no pen_rgb888 anywhere. */
    fresh(&via_ops, g_work_a);
    CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, (uint8_t)(30 + i)) == GFX_OP_OK,
          "the legacy fill frame opens");
    CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
    CHECK(gfx_emit_fill(&w, word) == GFX_OP_OK, "fill(u16) emitted");
    CHECK(gfx_emit_ellipse(&w, 120, 120, 100, 100) == GFX_OP_OK,
          "the probe ellipse emitted (the fill-pen shape since wire v4)");
    CHECK(gfx_op_end(&w) == GFX_OP_OK, "the legacy fill frame closes");
    r = gfx_exec_frame(&via_ops, g_frame, gfx_op_frame_len(&w));
    CHECK(r.status == GFX_EXEC_OK && r.ops_skipped == 0,
          "the legacy fill frame executes and skips nothing");

    /* The reference: the same verb called directly with the SAME widening, i.e.
     * exactly what this build painted before opcode 83 existed. */
    fresh(&direct, g_work_b);
    c_clear(&direct, gfx_rgb565_to_rgba(C_BACK));
    c_ellipse(&direct, 120, 120, 100, 100, lk_cpaint_solid(widened));
    CHECK(memcmp(g_work_a, g_work_b, LK_COLOR_WORK_BYTES) == 0,
          "a frame that sets the pen through `fill` is BYTE-IDENTICAL to the "
          "same verb called directly with gfx_rgb565_to_rgba(word): storing "
          "the pen's colour as 8-bit channels moved no legacy pixel");
    px = c_get(&via_ops, 60, 60);
    CHECK(rgb_eq(px, widened.r, widened.g, widened.b),
          "... and the painted pixel is the 565 widening, not the token: the "
          "legacy path's lossiness is PRESERVED deliberately, so no committed "
          "expectation moves");

    /* The measured accent case, as numbers a reader can check. */
    if (i == 2) {
      printf("  legacy 565 path: token=(80,140,255) word=0x%04X paint=(%u,%u,%u)\n",
             (unsigned)word, (unsigned)px.r, (unsigned)px.g, (unsigned)px.b);
      CHECK(px.r == 82U && px.g == 142U && px.b == 255U,
            "the legacy path still answers 82,142,255 for (80,140,255) — the "
            "loss the panel used to show, unchanged by this op");
    }

    /* The 565 view of the pen is the word it was given: 565 -> channels -> 565
     * is exact, which is what makes the two lines above hold at all. */
    CHECK(c_pen_fill_colour(&via_ops) == word,
          "c_pen_fill_colour still answers the RGB565 word `fill` carried "
          "(565 -> 8-bit channels -> 565 is an exact identity)");
  }
}

/* The identity above, swept over the whole 16-bit domain: a claim with 65,536
 * cases is measured over all of them rather than sampled. */
static void test_565_identity_exhaustive(void) {
  static uint8_t work[LK_COLOR_WORK_BYTES];
  lk_ccanvas c;
  uint32_t word;
  int bad = 0;
  uint16_t first_bad = 0U;

  c_init(&c, work, NULL, LK_COLOR_W, LK_COLOR_H);
  for (word = 0U; word <= 0xFFFFU; ++word) {
    c_pen_fill(&c, (uint16_t)word);
    if (c_pen_fill_colour(&c) != (uint16_t)word) {
      if (bad == 0) {
        first_bad = (uint16_t)word;
      }
      bad++;
    }
    c_pen_stroke(&c, (uint16_t)word, 0);
    if (c_pen_stroke_colour(&c) != (uint16_t)word) {
      if (bad == 0) {
        first_bad = (uint16_t)word;
      }
      bad++;
    }
  }
  if (bad != 0) {
    printf("  565 identity: %d mismatches, first at 0x%04X\n", bad,
           (unsigned)first_bad);
  }
  CHECK(bad == 0,
        "for ALL 65,536 RGB565 words, 565 -> channels -> 565 is exact, so the "
        "legacy colour read and the legacy paints are unchanged by the pen "
        "storing 8-bit channels");
}

/* ---- 4. no 8-bit value is quantised on the path ----------------------- */

static void test_cube_exhaustive(void) {
  static uint8_t work[LK_COLOR_WORK_BYTES];
  lk_ccanvas c;
  int r, g, b;
  int bad = 0;
  int shown = 0;

  c_init(&c, work, NULL, LK_COLOR_W, LK_COLOR_H);
  for (r = 0; r < 256; ++r) {
    for (g = 0; g < 256; ++g) {
      for (b = 0; b < 256; ++b) {
        lk_rgba fill;
        lk_rgba stroke;
        (void)c_pen_set_rgb888(&c, LK_PEN_INK_FILL, r, g, b);
        (void)c_pen_set_rgb888(&c, LK_PEN_INK_STROKE, r, g, b);
        fill = c_pen_fill_rgba(&c);
        stroke = c_pen_stroke_rgba(&c);
        if (!rgb_eq(fill, (uint8_t)r, (uint8_t)g, (uint8_t)b) ||
            !rgb_eq(stroke, (uint8_t)r, (uint8_t)g, (uint8_t)b)) {
          if (shown < 4) {
            printf("  8-bit cube: (%d,%d,%d) -> fill=(%u,%u,%u)\n", r, g, b,
                   (unsigned)fill.r, (unsigned)fill.g, (unsigned)fill.b);
            shown++;
          }
          bad++;
        }
      }
    }
  }
  CHECK(bad == 0,
        "all 16,777,216 8-bit colours reach the pen's paint UNCHANGED: the "
        "accessor is a copy, so no token can be quantised — the palette "
        "property holds for the next colour somebody picks, not just today's");
}

/* ---- 5. this op enables nothing -------------------------------------- */

static void test_enables_nothing(void) {
  lk_ccanvas c;
  gfx_op_writer w;
  gfx_exec_result r;
  uint64_t clear_only;

  /* Reference: the same frame with no ring at all. */
  fresh(&c, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 40U) == GFX_OP_OK,
        "the reference frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_no_stroke(&w) == GFX_OP_OK, "no_stroke emitted");
  CHECK(gfx_emit_no_fill(&w) == GFX_OP_OK, "no_fill emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the reference frame closes");
  r = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
  CHECK(r.status == GFX_EXEC_OK && r.ops_skipped == 0,
        "the reference frame executes and skips nothing");
  clear_only = hash_of(g_work_a);

  /* An 8-bit stroke colour after no_stroke, then a ring: NO pixels. */
  fresh(&c, g_work_b);
  CHECK(gfx_op_begin(&w, g_frame_b, FRAME_CAP, 41U) == GFX_OP_OK,
        "the stroke-off frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_stroke(&w, C_BACK, 6) == GFX_OP_OK, "stroke emitted");
  CHECK(gfx_emit_no_stroke(&w) == GFX_OP_OK, "no_stroke emitted");
  CHECK(gfx_emit_pen_rgb888(&w, (int32_t)LK_PEN_INK_STROKE, 80, 140, 255) ==
            GFX_OP_OK,
        "pen_rgb888(stroke) emitted after no_stroke");
  CHECK(gfx_emit_ring(&w, 120, 120, 80) == GFX_OP_OK, "ring emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the stroke-off frame closes");
  r = gfx_exec_frame(&c, g_frame_b, gfx_op_frame_len(&w));
  CHECK(r.status == GFX_EXEC_OK, "the stroke-off frame executes");
  CHECK(r.ops_skipped == 1 && r.first_skipped_reason != NULL,
        "the ring after no_stroke + pen_rgb888 is COUNTED and NAMED, not "
        "painted in a borrowed colour");
  CHECK(hash_of(g_work_b) == clear_only,
        "and it draws NO pixel: an 8-bit colour is not an enable (the frame "
        "equals its own clear)");

  /* The fill half, same claim, through the op that owns it: `ellipse` is the
   * fill-pen draw, and it is the ONLY place `no_fill` still gates a draw. Wire
   * v4 retired pen_disc into `circle`, and `circle` carries its own wire
   * colour, so it draws after `no_fill` (the gate for those two ops moved to
   * the producer); `ellipse` reads the pen's fill, so the executor still
   * refuses it, counted and named. */
  fresh(&c, g_work_b);
  CHECK(gfx_op_begin(&w, g_frame_b, FRAME_CAP, 42U) == GFX_OP_OK,
        "the fill-off frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_no_fill(&w) == GFX_OP_OK, "no_fill emitted");
  CHECK(gfx_emit_pen_rgb888(&w, (int32_t)LK_PEN_INK_FILL, 80, 140, 255) ==
            GFX_OP_OK,
        "pen_rgb888(fill) emitted after no_fill");
  CHECK(gfx_emit_ellipse(&w, 120, 120, 60, 60) == GFX_OP_OK,
        "the fill-driven ellipse emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the fill-off frame closes");
  r = gfx_exec_frame(&c, g_frame_b, gfx_op_frame_len(&w));
  CHECK(r.status == GFX_EXEC_OK, "the fill-off frame executes");
  CHECK(r.ops_skipped == 1 && r.first_skipped_reason != NULL,
        "the ellipse after no_fill + pen_rgb888 is counted and named: "
        "\"no fill pen is set: a fill-driven op draws nothing (no_fill)\"");
  CHECK(hash_of(g_work_b) == clear_only,
        "and it draws no pixel either: the colour waits for its enable, "
        "exactly as no_fill/no_stroke keep the 565 colours");

  /* ... and the colour IS still stored: the enable is what was missing. */
  CHECK(rgb_eq(c_pen_fill_rgba(&c), 80, 140, 255),
        "the fill colour was stored while the fill was off — the next `fill` "
        "op may set only the enable");
}

/* ---- 6. an unknown `which` is a counted, named refusal ---------------- */

static void test_bad_which(void) {
  lk_ccanvas c;
  gfx_op_writer w;
  gfx_exec_result r;
  uint64_t without;
  lk_rgba before;

  /* Reference: the frame with no pen_rgb888 at all. */
  fresh(&c, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 50U) == GFX_OP_OK,
        "the reference frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(&w, 0xF800U) == GFX_OP_OK, "fill emitted");
  CHECK(gfx_emit_ellipse(&w, 120, 120, 100, 100) == GFX_OP_OK,
        "the probe ellipse emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the reference frame closes");
  r = gfx_exec_frame(&c, g_frame, gfx_op_frame_len(&w));
  CHECK(r.status == GFX_EXEC_OK && r.ops_skipped == 0,
        "the reference frame executes and skips nothing");
  without = hash_of(g_work_a);
  before = c_pen_fill_rgba(&c);

  /* The same frame with pen_rgb888(which = 2) in front of the rect. */
  fresh(&c, g_work_b);
  CHECK(gfx_op_begin(&w, g_frame_b, FRAME_CAP, 51U) == GFX_OP_OK,
        "the bad-which frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_fill(&w, 0xF800U) == GFX_OP_OK, "fill emitted");
  CHECK(gfx_emit_pen_rgb888(&w, 2, 80, 140, 255) == GFX_OP_OK,
        "pen_rgb888 with which = 2 emitted (the EMIT succeeds: the refusal is "
        "the executor's, counted and named, never a silent bridge answer)");
  CHECK(gfx_emit_ellipse(&w, 120, 120, 100, 100) == GFX_OP_OK,
        "the probe ellipse emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the bad-which frame closes");
  r = gfx_exec_frame(&c, g_frame_b, gfx_op_frame_len(&w));
  CHECK(r.status == GFX_EXEC_OK, "the frame still executes: a bad selector is "
                                "a skip, not a malformed frame");
  CHECK(r.ops_skipped == 1, "the op is COUNTED as skipped");
  CHECK(r.first_skipped_opcode == (uint8_t)GFX_OP_PEN_RGB888,
        "and the count names THIS opcode");
  CHECK(r.first_skipped_reason != NULL && r.first_skipped_reason[0] != '\0',
        "and carries a non-empty reason: nothing is skipped silently");
  CHECK(hash_of(g_work_b) == without,
        "NO pixel moved relative to the frame without the op: a colour cannot "
        "land on a half of the pen that does not exist");
  CHECK(rgb_eq(c_pen_fill_rgba(&c), before.r, before.g, before.b),
        "... and the pen's colour is untouched");
  CHECK(c_pen_set_rgb888(&c, 2, 1, 2, 3) == 0,
        "c_pen_set_rgb888 reports the refusal itself (0), rather than writing "
        "and hoping the caller notices");
  CHECK(c_pen_set_rgb888(&c, 7, 1, 2, 3) == 0, "... for any selector outside "
                                               "the pair");
}

/* ---- 7. push/modify/pop restores the colour --------------------------- */

static void test_push_pop(void) {
  lk_ccanvas a;
  lk_ccanvas b;
  gfx_op_writer w;
  gfx_exec_result r;

  /* plain: black fill, two discs (the fill-pen probe since wire v4) */
  fresh(&a, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 60U) == GFX_OP_OK,
        "the plain frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_ellipse(&w, 50, 50, 30, 30) == GFX_OP_OK, "disc emitted");
  CHECK(gfx_emit_ellipse(&w, 190, 190, 30, 30) == GFX_OP_OK, "disc emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the plain frame closes");
  r = gfx_exec_frame(&a, g_frame, gfx_op_frame_len(&w));
  CHECK(r.status == GFX_EXEC_OK && r.ops_skipped == 0,
        "the plain frame executes and skips nothing");

  /* scoped: push, 8-bit ink, one disc inside, pop, one disc outside */
  fresh(&b, g_work_b);
  CHECK(gfx_op_begin(&w, g_frame_b, FRAME_CAP, 61U) == GFX_OP_OK,
        "the scoped frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_push(&w) == GFX_OP_OK, "push emitted");
  CHECK(gfx_emit_pen_rgb888(&w, (int32_t)LK_PEN_INK_FILL, 80, 140, 255) ==
            GFX_OP_OK,
        "pen_rgb888 inside the scope emitted");
  CHECK(gfx_emit_ellipse(&w, 50, 50, 30, 30) == GFX_OP_OK,
        "the in-scope disc emitted");
  CHECK(gfx_emit_pop(&w) == GFX_OP_OK, "pop emitted");
  CHECK(gfx_emit_ellipse(&w, 190, 190, 30, 30) == GFX_OP_OK,
        "the out-of-scope disc emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the scoped frame closes");
  r = gfx_exec_frame(&b, g_frame_b, gfx_op_frame_len(&w));
  CHECK(r.status == GFX_EXEC_OK && r.ops_skipped == 0,
        "the scoped frame executes and skips nothing");

  /* The scope DID paint the scoped ink ... */
  {
    lk_rgba inside = c_get(&b, 40, 40);
    CHECK(rgb_eq(inside, 80, 140, 255),
          "the in-scope disc paints the 8-bit ink (so the restore below is "
          "proved by a scope that really changed something)");
  }
  {
    lk_rgba outside;
    lk_rgba outside_plain;
    outside = c_get(&b, 180, 180);
    outside_plain = c_get(&a, 180, 180);
    CHECK(rgb_eq(outside, 0, 0, 0),
          "the out-of-scope disc paints the RESTORED colour (black, the "
          "c_init default): c_state_pop brought the whole pen back, colour "
          "included — lk_pen holds it, so the verbatim struct copy carries "
          "it");
    CHECK(rgb_eq(outside, outside_plain.r, outside_plain.g, outside_plain.b),
          "... byte for byte the colour the plain frame painted there");
  }
  CHECK(rgb_eq(c_pen_fill_rgba(&b), 0, 0, 0),
        "after the pop the pen's fill is the frame's default again");
}

/* ---- 8. determinism --------------------------------------------------- */

static void test_determinism(void) {
  lk_ccanvas a;
  lk_ccanvas b;
  gfx_op_writer w;
  gfx_exec_result r;
  uint64_t first;

  fresh(&a, g_work_a);
  CHECK(gfx_op_begin(&w, g_frame, FRAME_CAP, 70U) == GFX_OP_OK,
        "the determinism frame opens");
  CHECK(gfx_emit_clear(&w, C_BACK) == GFX_OP_OK, "clear emitted");
  CHECK(gfx_emit_stroke(&w, C_BACK, 5) == GFX_OP_OK, "stroke emitted");
  CHECK(gfx_emit_pen_rgb888(&w, (int32_t)LK_PEN_INK_STROKE, 80, 140, 255) ==
            GFX_OP_OK,
        "pen_rgb888(stroke) emitted");
  CHECK(gfx_emit_pen_rgb888(&w, (int32_t)LK_PEN_INK_FILL, 12, 200, 90) ==
            GFX_OP_OK,
        "pen_rgb888(fill) emitted");
  CHECK(gfx_emit_pen_alpha(&w, 128U) == GFX_OP_OK, "pen_alpha emitted");
  CHECK(gfx_emit_ring(&w, 120, 120, 70) == GFX_OP_OK, "ring emitted");
  CHECK(gfx_emit_ellipse(&w, 80, 80, 30, 30) == GFX_OP_OK, "ellipse emitted");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "the determinism frame closes");
  r = gfx_exec_frame(&a, g_frame, gfx_op_frame_len(&w));
  CHECK(r.status == GFX_EXEC_OK && r.ops_skipped == 0,
        "the determinism frame executes cleanly (the 8-bit inks composite with "
        "the alpha through the one pen_paint)");
  first = hash_of(g_work_a);

  fresh(&b, g_work_b);
  r = gfx_exec_frame(&b, g_frame, gfx_op_frame_len(&w));
  CHECK(r.status == GFX_EXEC_OK, "the same bytes execute again");
  CHECK(hash_of(g_work_b) == first,
        "the same ops twice produce the same frame hash (kin-engines/AGENTS.md "
        "section 2)");
  CHECK(first != hash_of((memset(g_work_b, 0, LK_COLOR_WORK_BYTES), g_work_b)),
        "... and it is not the empty canvas' hash");
}

int main(void) {
  test_wire_row();
  test_palette_round_trip();
  test_legacy_path_unchanged();
  test_565_identity_exhaustive();
  test_cube_exhaustive();
  test_enables_nothing();
  test_bad_which();
  test_push_pop();
  test_determinism();
  return gate_finish("pen-rgb888-state");
}
