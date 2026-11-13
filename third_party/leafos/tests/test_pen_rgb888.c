/* test_pen_rgb888.c — pen-rgb888-identical: lk_pen_rgb888 (wire op 83) is the
 * pen's 8-BIT colour, and for any colour an RGB565 word can express it draws
 * the SAME frame the 565 setter draws — byte for byte, compared against the
 * OLD PATH and not against itself.
 *
 * WHY THAT IS THE CLAIM AND NOT A TAUTOLOGY. The pin's pen used to hold one
 * RGB565 word; gyrfalcon 0.10.0 made it hold r/g/b channels and added
 * `pen_rgb888` (op 83), which writes those channels directly, while `fill`
 * (0x47) and `stroke` (0x49) keep their frozen u16 payloads and widen them
 * ONCE with gfx_rgb565_to_rgba (the widening the paint path always did). Two
 * producers now feed one consumer, so the property that has to hold before any
 * site can migrate is exactly this: an 8-bit write of a 565-expressible colour
 * must be INDISTINGUISHABLE from the 565 write of the same colour. If it is
 * not, every frame golden in this tree is at risk the moment a site moves.
 *
 *     lk_pen_fill(pen, W); lk_pen_ellipse(pen, ...)
 *       == lk_pen_rgb888(pen, LK_PEN_INK_FILL, widen(W)); lk_pen_ellipse(...)
 *
 * (and the same pair for the stroke half: `stroke` sets the enable bit and the
 * WEIGHT, then op 83 sets the ink). Judged on both surfaces this tree calls a
 * frame — the RGB888 WORK BUFFER and the packed RGB222 PANEL BYTES — plus the
 * hash, on two independent canvases.
 *
 * THE ARGUMENT ORDER IS THE WIRE'S, not this test's convenience: the pinned
 * ops table emits `pen_rgb888` as four u8 fields in the order which, r, g, b
 * (third_party/kin-engines/gyrfalcon/ops/generated/ops_table.inc:196-199). The
 * gate reads the emitted payload back and compares it with that order, so a
 * prototype that reordered the arguments would fail here rather than ship.
 *
 * Claims, each named so a red gate says what broke:
 *
 *  1. THE OP IS THE WIRE'S: opcode 0x53 (83) in the frame, payload
 *     (which, r, g, b) in the table's order, classified SUPPORTED by this pin
 *     with a NULL reason, executing with no skips and no state refusals.
 *  2. BYTE-IDENTICAL, FILL AND STROKE, over a set of 565-expressible colours
 *     that spans the word's ends, its channel boundaries and its greys.
 *  3. THE WHOLE 565 DOMAIN, on the producer's side: all 65,536 words, the
 *     emitted triple equals gfx_rgb565_to_rgba(word) exactly. (The frame
 *     comparison in (2) is the pixel proof; this is the proof that no word
 *     anywhere is quantised on the way in, which is the failure mode an
 *     injection into lk_pen_rgb888 actually produces.)
 *  4. IT ENABLES NOTHING: after no_fill, an 8-bit fill write plus an ellipse
 *     draws NOTHING, counted and named — the ink waits for the enable, exactly
 *     as pen_alpha's coverage does.
 *  5. THE ORDER THAT DRAWS: the enable op carries a 565 word of its own, so
 *     `stroke(ground, w)` BEFORE the 8-bit write is what makes the ink the
 *     8-bit one; written the other way round the ground word draws, and the
 *     gate proves that too (it is why the order is documented at the
 *     declaration).
 *  6. THE STROKE MIRROR'S LIMIT, measured: the mirror holds the wire's u16
 *     stroke colour, so lk_pen_weight() after an 8-bit stroke ink re-emits
 *     `stroke` with that word and OVERWRITES the ink. The frame is compared
 *     with the direct path that says so.
 *  7. AN OUT-OF-PAIR `which` IS A COUNTED, NAMED REFUSAL: the frame is
 *     byte-identical to the same frame without the op, ops_skipped moves by
 *     one, and the reason is non-empty. Nothing is written to a half of the
 *     pen that does not exist.
 *  8. THE POINT OF THE OP, which no 565 path can reach: an 8-bit token that is
 *     NOT a 565 expansion (leafos' SELECTION, 80,140,255) lands in the work
 *     buffer unrounded, while the legacy path is pinned at the quantised
 *     82,142,255 it has always produced. (2) is about the colours where the
 *     two agree; (8) is about the colours where only op 83 can.
 *  9. DETERMINISM (§2 / I2, I4): the same sequence twice emits the same bytes
 *     and draws the same frame.
 *
 * Everything is measured on the real gyrfalcon pin (third_party/kin-engines).
 * No golden is re-baselined: the 565 path IS the expectation and it is
 * computed in the same run. Hosted test code — stdio is allowed here and
 * nowhere in src/. No float, no heap, no RNG, no clock.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon.h"       /* gfx_hash_frame */
#include "gyrfalcon_color.h" /* lk_ccanvas, c_* verbs, lk_cpaint_solid, LK_PEN_INK_* */
#include "gyrfalcon_ops.h"   /* gfx_op_writer, gfx_emit_*, gfx_exec_frame */
#include "leafos_pen.h"

static int failures = 0;

#define CHECK(cond, ...)                                                                           \
  do {                                                                                             \
    if (!(cond)) {                                                                                 \
      failures++;                                                                                  \
      printf("CHECK FAILED: ");                                                                    \
      printf(__VA_ARGS__);                                                                         \
      printf("\n");                                                                                \
    }                                                                                              \
  } while (0)

#define FRAME_W 240
#define FRAME_H 240
#define WORK_BYTES ((size_t)FRAME_W * FRAME_H * 3u)
#define FB_BYTES ((size_t)FRAME_W * FRAME_H)
#define OPS_BYTES 1024u

/* THE PEN FRAME and THE OLD PATH's frame, in two INDEPENDENT canvases: a
 * comparison against a reused buffer would pass while proving nothing. */
static uint8_t work_888[WORK_BYTES];
static uint8_t fb_888[FB_BYTES];
static uint8_t work_565[WORK_BYTES];
static uint8_t fb_565[FB_BYTES];
static uint8_t work_ref[WORK_BYTES];
static uint8_t fb_ref[FB_BYTES];
static lk_ccanvas canvas_888; /* built from the emitted ops (op 83 for the ink) */
static lk_ccanvas canvas_565; /* built from the emitted ops (the frozen u16 field) */
static lk_ccanvas canvas_ref; /* built by calling the verbs directly */

static uint8_t ops[OPS_BYTES];
static uint8_t ops_first[OPS_BYTES];
static gfx_op_writer writer;
static lk_sketch_pen pen;

/* A ground that is neither black nor any ink below, so "the ink drew" and "the
 * enable's word drew" cannot be confused for one another. */
#define C_BACK 0x8410u /* RGB565 mid grey */

/* The engine paint a 565 word resolves to. THIS is the legacy conversion: the
 * same one the executor performs for `fill`/`stroke`, so the reference path is
 * a measurement of drawing, not of colour maths re-implemented here. */
static lk_cpaint ink(uint16_t c565) { return lk_cpaint_solid(gfx_rgb565_to_rgba(c565)); }

/* The channels a 565 word widens to — the exact triple an 8-bit write of the
 * same colour must carry. */
static void widen(uint16_t c565, uint8_t *r, uint8_t *g, uint8_t *b) {
  const lk_rgba c = gfx_rgb565_to_rgba(c565);
  *r = c.r;
  *g = c.g;
  *b = c.b;
}

static void reset_canvas(lk_ccanvas *c, uint8_t *work, uint8_t *fb) {
  /* A DEFINED starting buffer: the scene's own clear overwrites it on every
   * path, so a leftover from the previous claim can never be read as this
   * claim's result. */
  memset(work, 0x5A, WORK_BYTES);
  memset(fb, 0xA5, FB_BYTES);
  c_init(c, work, fb, FRAME_W, FRAME_H);
}

static void begin_frame(uint8_t seq) {
  memset(ops, 0, sizeof(ops));
  CHECK(gfx_op_begin(&writer, ops, sizeof(ops), seq) == GFX_OP_OK,
        "gfx_op_begin must open the frame");
  lk_pen_init(&pen, &writer);
}

static gfx_exec_result exec_into(lk_ccanvas *c, uint8_t *work, uint8_t *fb) {
  gfx_exec_result r;
  CHECK(gfx_op_end(&writer) == GFX_OP_OK, "gfx_op_end must close the frame");
  reset_canvas(c, work, fb);
  r = gfx_exec_frame(c, ops, gfx_op_frame_len(&writer));
  return r;
}

static uint64_t panel_hash(lk_ccanvas *c, const uint8_t *fb) {
  c_quantize_frame(c, 0);
  return gfx_hash_frame(fb, FB_BYTES);
}

/* The work-buffer pixel, the way every frame gate in this tree reads one. */
static void work_px(const uint8_t *work, int x, int y, uint8_t *r, uint8_t *g, uint8_t *b) {
  const size_t at = ((size_t)y * FRAME_W + (size_t)x) * 3u;
  *r = work[at];
  *g = work[at + 1u];
  *b = work[at + 2u];
}

/* Walk the emitted frame and record each content opcode, exactly as the pen
 * gate does. Returns the count, or -1 for a frame this test cannot read (a
 * failure, not a skip). */
static int walk_opcodes(uint8_t *out, int max) {
  const size_t len = gfx_op_frame_len(&writer);
  size_t off = (size_t)GFX_WIRE_HEADER_BYTES;
  int n = 0;

  while (off < len) {
    const gfx_op_layout *layout;
    size_t payload;
    const uint8_t opcode = ops[off];

    if (opcode == (uint8_t)GFX_OP_END_FRAME)
      break;
    layout = gfx_op_layout_find(opcode);
    if (layout == 0) {
      printf("pen-rgb888: opcode 0x%02X at offset %lu is not in the wire's table\n", opcode,
             (unsigned long)off);
      return -1;
    }
    if (n < max)
      out[n] = opcode;
    n++;
    payload = gfx_op_payload_size(layout, ops + off + 1U, len - (off + 1U));
    if (payload == SIZE_MAX) {
      printf("pen-rgb888: op 0x%02X at offset %lu has a truncated payload\n", opcode,
             (unsigned long)off);
      return -1;
    }
    off += 1U + payload;
  }
  return n;
}

/* The opcode's payload, as the WIRE's four u8 fields in the table's order. */
static void op_payload(const uint8_t *frame, uint8_t *which, uint8_t *r, uint8_t *g, uint8_t *b) {
  *which = frame[0];
  *r = frame[1];
  *g = frame[2];
  *b = frame[3];
}

/* ---- THE TWO SCENES -----------------------------------------------------
 *
 * One scene, drawn twice: once with the frozen 565 setters and once with op
 * 83. BOTH halves of the pen are in it, because the op writes ONE half at a
 * time and a gate that only exercised the fill would leave the stroke — the
 * half with the mirror and the weight — unproven.
 *
 * THE ORDER IN THE 8-BIT SCENE IS THE POINT (gyrfalcon tests/test_pen_rgb888.c,
 * "NOTE THE ORDER"): `stroke` is the only writer of the pen's WEIGHT, so it
 * goes FIRST and carries the ground's word, and op 83 then writes the ink
 * over it. The fill needs no enable — the canvas' default fill is ON — which
 * is also why the 8-bit scene emits no `fill` op at all.
 */
static void scene_565(uint16_t c) {
  reset_canvas(&canvas_565, work_565, fb_565);
  begin_frame(1);
  CHECK(gfx_emit_clear(&writer, C_BACK) == GFX_OP_OK, "clear");
  CHECK(lk_pen_fill(&pen, c) == GFX_OP_OK, "fill(565)");
  CHECK(lk_pen_ellipse(&pen, 120, 120, 40, 30) == GFX_OP_OK, "ellipse");
  CHECK(lk_pen_stroke(&pen, c, 3) == GFX_OP_OK, "stroke(565, 3)");
  CHECK(lk_pen_ring(&pen, 120, 120, 90) == GFX_OP_OK, "ring");
  (void)exec_into(&canvas_565, work_565, fb_565);
}

static void scene_888(uint16_t c) {
  uint8_t r, g, b;
  widen(c, &r, &g, &b);
  reset_canvas(&canvas_888, work_888, fb_888);
  /* seq 2 against scene_565's 1 on purpose: the frame's own sequence byte must
   * not be what makes the two results look alike. */
  begin_frame(2);
  CHECK(gfx_emit_clear(&writer, C_BACK) == GFX_OP_OK, "clear");
  CHECK(lk_pen_rgb888(&pen, LK_PEN_INK_FILL, r, g, b) == GFX_OP_OK, "pen_rgb888(fill)");
  CHECK(lk_pen_ellipse(&pen, 120, 120, 40, 30) == GFX_OP_OK, "ellipse");
  CHECK(lk_pen_stroke(&pen, C_BACK, 3) == GFX_OP_OK,
        "stroke(ground, 3): the WEIGHT, in the ground's word");
  CHECK(lk_pen_rgb888(&pen, LK_PEN_INK_STROKE, r, g, b) == GFX_OP_OK,
        "pen_rgb888(stroke): the INK, over the weight's word");
  CHECK(lk_pen_ring(&pen, 120, 120, 90) == GFX_OP_OK, "ring");
  (void)exec_into(&canvas_888, work_888, fb_888);
}

int main(void) {
  /* ---- 1. the op is the wire's, in the wire's field order --------------- */
  {
    uint8_t got[16];
    static const uint8_t want[] = {GFX_OP_CLEAR, GFX_OP_PEN_RGB888, GFX_OP_ELLIPSE,
                                   GFX_OP_STROKE, GFX_OP_PEN_RGB888, GFX_OP_RING};
    const int want_n = (int)(sizeof(want) / sizeof(want[0]));
    uint8_t which, r, g, b;
    uint8_t wr, wg, wb;
    size_t off;
    gfx_exec_result r_exec;

    scene_888(0xF800u);

    {
      const int n = walk_opcodes(got, (int)sizeof(got));
      CHECK(n == want_n, "the 8-bit scene must emit %d ops, emitted %d", want_n, n);
      if (n == want_n) {
        int i;
        for (i = 0; i < want_n; i++)
          CHECK(got[i] == want[i], "op %d must be 0x%02X, emitted 0x%02X", i, want[i], got[i]);
      }
    }

    /* The wire's own table, read through the executor's classification: a pin
     * whose executor refused op 83 is precisely the "documented capability
     * that does not exist" this must not repeat. */
    CHECK(gfx_op_supported((uint8_t)GFX_OP_PEN_RGB888) == 1,
          "op 0x53 (pen_rgb888) must be drawn by this pin, not refused");
    CHECK(gfx_op_unsupported_reason((uint8_t)GFX_OP_PEN_RGB888) == 0,
          "a supported opcode carries no refusal reason");

    /* THE ARGUMENT ORDER, measured on the emitted bytes: the payload of the
     * first op 83 must be (which, r, g, b) for the FILL half of 0xF800, i.e.
     * 0, 255, 0, 0. A prototype that reordered its arguments fails HERE. */
    widen(0xF800u, &wr, &wg, &wb);
    off = (size_t)GFX_WIRE_HEADER_BYTES;
    CHECK(ops[off] == (uint8_t)GFX_OP_CLEAR, "the frame must open with a clear, saw 0x%02X",
          ops[off]);
    off += 1U + GFX_OP_CLEAR_PAYLOAD;
    CHECK(ops[off] == (uint8_t)GFX_OP_PEN_RGB888,
          "the second op must be pen_rgb888 (0x53), emitted 0x%02X", ops[off]);
    op_payload(ops + off + 1U, &which, &r, &g, &b);
    CHECK(which == (uint8_t)LK_PEN_INK_FILL,
          "field 1 of the payload is `which` (ops_table.inc:196): want LK_PEN_INK_FILL (%d), "
          "read %u",
          (int)LK_PEN_INK_FILL, (unsigned)which);
    CHECK(r == wr && g == wg && b == wb,
          "fields 2-4 are r, g, b in that order (ops_table.inc:197-199): want %u,%u,%u, "
          "read %u,%u,%u",
          (unsigned)wr, (unsigned)wg, (unsigned)wb, (unsigned)r, (unsigned)g, (unsigned)b);

    r_exec = gfx_exec_frame(&canvas_888, ops, gfx_op_frame_len(&writer));
    CHECK(r_exec.status == GFX_EXEC_OK, "the 8-bit frame executes (status %d)",
          (int)r_exec.status);
    CHECK(r_exec.ops_skipped == 0, "no op in the 8-bit scene may be skipped, %d were",
          r_exec.ops_skipped);
    CHECK(r_exec.state_refused == 0, "no state op may be refused here, %d were",
          r_exec.state_refused);
    CHECK(r_exec.state_unwound == 0, "the scene opens no scope, %d unwound",
          r_exec.state_unwound);
    printf("op 83:          0x53, payload (which,r,g,b) = (0,%u,%u,%u) for 0xF800 — the "
           "table's order\n",
           (unsigned)r, (unsigned)g, (unsigned)b);
  }

  /* ---- 2. BYTE-IDENTICAL against the 565 setter, both halves ------------ */
  {
    /* Colours an RGB565 word can express, chosen to span the domain rather than
     * to flatter it: both ends, every channel's extremes, the two greys the
     * dithered panel treats differently, and words with all three channels in
     * the low bit. */
    static const uint16_t k_words[] = {
        0x0000u, 0xFFFFu, 0xF800u, 0x07E0u, 0x001Fu, 0x8410u, 0x7BEFu,
        0xFFE0u, 0x07FFu, 0xF81Fu, 0x4228u, 0xCE59u, 0x2104u, 0x5AEBu,
    };
    const int n = (int)(sizeof(k_words) / sizeof(k_words[0]));
    int i;
    int all_identical = 1;

    for (i = 0; i < n; i++) {
      const uint16_t c = k_words[i];
      uint64_t h888, h565;
      uint8_t r, g, b;

      scene_565(c);
      scene_888(c);
      h565 = panel_hash(&canvas_565, fb_565);
      h888 = panel_hash(&canvas_888, fb_888);

      if (memcmp(work_888, work_565, WORK_BYTES) != 0) {
        all_identical = 0;
        CHECK(0,
              "0x%04X: the 8-bit pen's RGB888 WORK BUFFER must be byte-identical to the 565 "
              "setter's",
              (unsigned)c);
      }
      if (memcmp(fb_888, fb_565, FB_BYTES) != 0) {
        all_identical = 0;
        CHECK(0,
              "0x%04X: the 8-bit pen's packed RGB222 PANEL bytes must be byte-identical to the "
              "565 setter's",
              (unsigned)c);
      }
      CHECK(h888 == h565,
            "0x%04X: the 8-bit frame's hash must equal the 565 frame's: %016llx vs %016llx",
            (unsigned)c, (unsigned long long)h888, (unsigned long long)h565);

      /* Every one of these words must be an exact widening, and the probe pixel
       * must actually carry it — otherwise the comparison above could be two
       * empty frames agreeing with each other. */
      widen(c, &r, &g, &b);
      {
        uint8_t pr, pg, pb;
        work_px(work_888, 120, 120, &pr, &pg, &pb);
        CHECK(pr == r && pg == g && pb == b,
              "0x%04X: the fill probe pixel must be the widened triple (%u,%u,%u), read "
              "(%u,%u,%u)",
              (unsigned)c, (unsigned)r, (unsigned)g, (unsigned)b, (unsigned)pr, (unsigned)pg,
              (unsigned)pb);
      }
    }
    CHECK(all_identical,
          "every 565-expressible colour must draw the SAME frame through op 83 as through the "
          "frozen u16 field");
    if (all_identical)
      printf("byte-identity:  %d words, RGB888 work buffer + RGB222 panel + hash identical to "
             "the 565 setter (both halves)\n",
             n);
  }

  /* ---- 3. the whole 565 domain, on the producer's side ----------------- */
  {
    /* The pixel comparison above is the proof for the colours it runs; THIS is
     * the proof that no word anywhere is quantised on the way in. 65,536 words
     * is a bounded domain, so it is swept rather than sampled: op 83's triple
     * must equal the widening of the word, byte for byte, for every one. */
    uint8_t small[32];
    gfx_op_writer w;
    unsigned long bad = 0;
    unsigned first_bad = 0;
    unsigned c;

    for (c = 0u; c <= 0xFFFFu; c++) {
      uint8_t r, g, b, wr, wg, wb, which;
      widen((uint16_t)c, &wr, &wg, &wb);
      memset(small, 0, sizeof(small));
      CHECK(gfx_op_begin(&w, small, sizeof(small), 0) == GFX_OP_OK, "sweep frame opens");
      CHECK(gfx_emit_pen_rgb888(&w, (uint8_t)LK_PEN_INK_FILL, wr, wg, wb) == GFX_OP_OK,
            "sweep emit");
      op_payload(small + GFX_WIRE_HEADER_BYTES + 1U, &which, &r, &g, &b);
      (void)which;
      if (r != wr || g != wg || b != wb) {
        if (bad == 0u)
          first_bad = c;
        bad++;
      }
    }
    CHECK(bad == 0ul,
          "every one of the 65,536 RGB565 words must widen to exactly the triple op 83 carries; "
          "%lu did not (first: 0x%04X)",
          bad, first_bad);
    printf("565 domain:     65,536 words widen to the exact triple op 83 carries (no "
           "quantisation on the way in)\n");
  }

  /* ---- 4. it enables nothing ------------------------------------------- */
  {
    gfx_exec_result r;
    uint64_t h_none, h_clear;

    reset_canvas(&canvas_888, work_888, fb_888);
    begin_frame(4);
    CHECK(gfx_emit_clear(&writer, C_BACK) == GFX_OP_OK, "clear");
    CHECK(lk_pen_no_fill(&pen) == GFX_OP_OK, "noFill");
    CHECK(lk_pen_rgb888(&pen, LK_PEN_INK_FILL, 255, 40, 0) == GFX_OP_OK,
          "pen_rgb888(fill) after noFill");
    CHECK(lk_pen_ellipse(&pen, 120, 120, 40, 30) == GFX_OP_OK, "ellipse");
    r = exec_into(&canvas_888, work_888, fb_888);
    CHECK(r.ops_skipped >= 1, "the ellipse must be skipped by name, %d skips", r.ops_skipped);
    CHECK(r.first_skipped_opcode == (uint8_t)GFX_OP_ELLIPSE,
          "the skipped opcode must be the ellipse (0x%02X), read 0x%02X",
          (unsigned)GFX_OP_ELLIPSE, (unsigned)r.first_skipped_opcode);
    CHECK(r.first_skipped_reason != 0 && r.first_skipped_reason[0] != '\0',
          "a skipped op must carry a reason string, not a silent no-op");
    h_none = panel_hash(&canvas_888, fb_888);
    /* Named BEFORE the reference frame reuses `r` — the reason string is the
     * point of the claim, so it is reported from the frame that has it. */
    printf("enables nothing: pen_rgb888(fill) after noFill draws nothing, %d skip named "
           "'%s'\n",
           r.ops_skipped, r.first_skipped_reason ? r.first_skipped_reason : "(none)");

    reset_canvas(&canvas_888, work_888, fb_888);
    begin_frame(5);
    CHECK(gfx_emit_clear(&writer, C_BACK) == GFX_OP_OK, "clear");
    r = exec_into(&canvas_888, work_888, fb_888);
    CHECK(r.status == GFX_EXEC_OK, "the clear-only frame executes");
    h_clear = panel_hash(&canvas_888, fb_888);

    CHECK(h_none == h_clear,
          "an 8-bit fill write must ENABLE nothing: %016llx vs the clear-only %016llx",
          (unsigned long long)h_none, (unsigned long long)h_clear);
  }

  /* ---- 5 + 6. the order that draws, and the mirror's stated limit ------- */
  {
    /* (5) The enable op carries a 565 word of its own. Written AFTER the 8-bit
     * write, that word is what draws — so the documented order is measured,
     * not asserted in prose. */
    gfx_exec_result r;
    uint8_t pr, pg, pb;

    reset_canvas(&canvas_888, work_888, fb_888);
    begin_frame(6);
    CHECK(gfx_emit_clear(&writer, C_BACK) == GFX_OP_OK, "clear");
    CHECK(lk_pen_rgb888(&pen, LK_PEN_INK_FILL, 255, 0, 0) == GFX_OP_OK, "pen_rgb888(fill) RED");
    CHECK(lk_pen_fill(&pen, 0x07E0u) == GFX_OP_OK, "fill(GREEN) AFTER the 8-bit write");
    CHECK(lk_pen_ellipse(&pen, 120, 120, 40, 30) == GFX_OP_OK, "ellipse");
    r = exec_into(&canvas_888, work_888, fb_888);
    CHECK(r.status == GFX_EXEC_OK, "the order frame executes");
    work_px(work_888, 120, 120, &pr, &pg, &pb);
    CHECK(pr == 0u && pg == 255u && pb == 0u,
          "a `fill` emitted AFTER op 83 must win (the enable carries a colour of its own): read "
          "(%u,%u,%u), so the documented order is load-bearing",
          (unsigned)pr, (unsigned)pg, (unsigned)pb);

    /* (6) THE STROKE MIRROR. The mirror holds the WIRE's u16 stroke colour, so a
     * weight() after an 8-bit stroke ink re-emits `stroke(word, w)` and the ink
     * reverts to that word. The direct path below says exactly that, so the
     * limit is a measured fact: 3 px ring in the 8-bit ink, then 5 px in the
     * mirrored word (the ground), not in the ink. */
    {
      uint64_t h_pen, h_dir;
      int same;

      reset_canvas(&canvas_888, work_888, fb_888);
      begin_frame(7);
      CHECK(gfx_emit_clear(&writer, C_BACK) == GFX_OP_OK, "clear");
      CHECK(lk_pen_stroke(&pen, C_BACK, 3) == GFX_OP_OK, "stroke(ground, 3)");
      CHECK(lk_pen_rgb888(&pen, LK_PEN_INK_STROKE, 255, 0, 0) == GFX_OP_OK,
            "pen_rgb888(stroke) RED: the ink");
      CHECK(lk_pen_ring(&pen, 120, 120, 90) == GFX_OP_OK, "ring, RED at 3 px");
      CHECK(lk_pen_weight(&pen, 5) == GFX_OP_OK,
            "weight(5): re-emits `stroke` with the MIRRORED word");
      CHECK(lk_pen_ring(&pen, 120, 120, 60) == GFX_OP_OK, "ring at 5 px, in the mirrored word");
      r = exec_into(&canvas_888, work_888, fb_888);
      CHECK(r.status == GFX_EXEC_OK, "the mirror frame executes");
      h_pen = panel_hash(&canvas_888, fb_888);

      reset_canvas(&canvas_ref, work_ref, fb_ref);
      c_clear(&canvas_ref, gfx_rgb565_to_rgba(C_BACK));
      c_ring(&canvas_ref, 120, 120, 90, 3, ink(0xF800u));
      c_ring(&canvas_ref, 120, 120, 60, 5, ink(C_BACK));
      h_dir = panel_hash(&canvas_ref, fb_ref);

      same = (memcmp(work_888, work_ref, WORK_BYTES) == 0) && (h_pen == h_dir);
      CHECK(memcmp(work_888, work_ref, WORK_BYTES) == 0,
            "the mirror's limit, measured: weight() after an 8-bit stroke ink must re-emit the "
            "MIRRORED 565 word (the 5 px ring is the ground, not the ink)");
      CHECK(h_pen == h_dir, "and the frame must be the direct one: %016llx vs %016llx",
            (unsigned long long)h_pen, (unsigned long long)h_dir);
      if (same)
        printf("mirror limit:   weight() after an 8-bit stroke ink re-emits the mirrored 565 "
               "word (frame %016llx, identical to that direct path)\n",
               (unsigned long long)h_pen);
    }
  }

  /* ---- 7. an out-of-pair `which` is a counted, named refusal ------------ */
  {
    gfx_exec_result r_with, r_without;
    uint64_t h_with, h_without;

    reset_canvas(&canvas_888, work_888, fb_888);
    begin_frame(8);
    CHECK(gfx_emit_clear(&writer, C_BACK) == GFX_OP_OK, "clear");
    CHECK(lk_pen_stroke(&pen, 0xF800u, 4) == GFX_OP_OK, "stroke(RED, 4)");
    CHECK(lk_pen_rgb888(&pen, 2u, 80, 140, 255) == GFX_OP_OK,
          "`which` 2 is EMITTED (the executor refuses it, not the wrapper)");
    CHECK(lk_pen_ring(&pen, 120, 120, 90) == GFX_OP_OK, "ring");
    r_with = exec_into(&canvas_888, work_888, fb_888);
    CHECK(r_with.ops_skipped == 1, "the out-of-pair `which` must be skipped by name, %d skips",
          r_with.ops_skipped);
    CHECK(r_with.first_skipped_opcode == (uint8_t)GFX_OP_PEN_RGB888,
          "and the skipped opcode must be 0x53, read 0x%02X",
          (unsigned)r_with.first_skipped_opcode);
    h_with = panel_hash(&canvas_888, fb_888);

    reset_canvas(&canvas_888, work_888, fb_888);
    begin_frame(9);
    CHECK(gfx_emit_clear(&writer, C_BACK) == GFX_OP_OK, "clear");
    CHECK(lk_pen_stroke(&pen, 0xF800u, 4) == GFX_OP_OK, "stroke(RED, 4)");
    CHECK(lk_pen_ring(&pen, 120, 120, 90) == GFX_OP_OK, "ring");
    r_without = exec_into(&canvas_888, work_888, fb_888);
    CHECK(r_without.ops_skipped == 0, "the reference frame has no skips, %d",
          r_without.ops_skipped);
    h_without = panel_hash(&canvas_888, fb_888);

    CHECK(h_with == h_without,
          "a refused `which` must write NOTHING to either half: %016llx vs %016llx",
          (unsigned long long)h_with, (unsigned long long)h_without);
    printf("bad `which`:    2 is emitted, refused by name, and the frame is byte-identical to "
           "the frame without it (%016llx)\n",
           (unsigned long long)h_with);
  }

  /* ---- 8. the point of the op: an 8-bit token no 565 word can carry ----- */
  {
    /* leafos' SELECTION token, the ink the Look page sets at runtime
     * (src/registry.c). It is NOT an RGB565 expansion: the legacy path answers
     * 82,142,255. Both are pinned here — (2) is about the colours where the two
     * paths agree, and this is the one where only op 83 is right. */
    static const uint8_t sel_r = 80u, sel_g = 140u, sel_b = 255u;
    uint8_t pr, pg, pb;
    gfx_exec_result r;

    reset_canvas(&canvas_888, work_888, fb_888);
    begin_frame(10);
    CHECK(gfx_emit_clear(&writer, C_BACK) == GFX_OP_OK, "clear");
    CHECK(lk_pen_rgb888(&pen, LK_PEN_INK_FILL, sel_r, sel_g, sel_b) == GFX_OP_OK,
          "pen_rgb888(fill, SELECTION)");
    CHECK(lk_pen_ellipse(&pen, 120, 120, 40, 30) == GFX_OP_OK, "ellipse");
    r = exec_into(&canvas_888, work_888, fb_888);
    CHECK(r.status == GFX_EXEC_OK, "the token frame executes");
    work_px(work_888, 120, 120, &pr, &pg, &pb);
    CHECK(pr == sel_r && pg == sel_g && pb == sel_b,
          "the 8-bit token must reach the work buffer UNROUNDED: want (%u,%u,%u), read "
          "(%u,%u,%u)",
          (unsigned)sel_r, (unsigned)sel_g, (unsigned)sel_b, (unsigned)pr, (unsigned)pg,
          (unsigned)pb);

    /* The legacy path, pinned at the quantisation it always had — the reason
     * the five stroking sites cannot be moved by a 565 word. */
    {
      lk_rgba token;
      token.r = sel_r;
      token.g = sel_g;
      token.b = sel_b;
      token.a = 255u;

      reset_canvas(&canvas_565, work_565, fb_565);
      begin_frame(11);
      CHECK(gfx_emit_clear(&writer, C_BACK) == GFX_OP_OK, "clear");
      CHECK(lk_pen_fill(&pen, gfx_rgb565_from_rgba(token)) == GFX_OP_OK,
            "fill(565) of the quantised token");
      CHECK(lk_pen_ellipse(&pen, 120, 120, 40, 30) == GFX_OP_OK, "ellipse");
      r = exec_into(&canvas_565, work_565, fb_565);
      CHECK(r.status == GFX_EXEC_OK, "the legacy token frame executes");
    }
    work_px(work_565, 120, 120, &pr, &pg, &pb);
    CHECK(pr == 82u && pg == 142u && pb == 255u,
          "the LEGACY path must stay at the quantised token (82,142,255): read (%u,%u,%u)",
          (unsigned)pr, (unsigned)pg, (unsigned)pb);
    CHECK(memcmp(work_888, work_565, WORK_BYTES) != 0,
          "the two paths must DIFFER for a token no 565 word can carry — otherwise op 83 would "
          "be a second spelling of the same loss");
    printf("8-bit token:    80,140,255 reaches the work buffer unrounded through op 83; the "
           "565 path stays at 82,142,255\n");
  }

  /* ---- 9. determinism -------------------------------------------------- */
  {
    size_t first_len;
    uint64_t first_hash;
    static uint8_t first_work[WORK_BYTES];

    scene_888(0xF800u);
    first_len = gfx_op_frame_len(&writer);
    memcpy(ops_first, ops, first_len);
    first_hash = panel_hash(&canvas_888, fb_888);
    memcpy(first_work, work_888, WORK_BYTES);

    scene_888(0xF800u);
    CHECK(gfx_op_frame_len(&writer) == first_len, "the same sequence must emit %lu bytes, %lu",
          (unsigned long)first_len, (unsigned long)gfx_op_frame_len(&writer));
    CHECK(memcmp(ops, ops_first, first_len) == 0,
          "the same sequence must emit the same BYTES (no clock, no allocation, no RNG)");
    CHECK(panel_hash(&canvas_888, fb_888) == first_hash, "and the same frame hash");
    CHECK(memcmp(work_888, first_work, WORK_BYTES) == 0, "and the same pixels");
    printf("determinism:    %lu op bytes and one frame hash, twice, in one run\n",
           (unsigned long)first_len);
  }

  if (failures == 0) {
    printf("pen-rgb888 gate: OK — 9 claim groups (op 83 is the wire's, byte-identical frame "
           "vs the 565 setter, the whole 565 domain, enables nothing, the order that draws, "
           "the mirror's limit, refused `which`, the unrounded token, determinism)\n");
    return 0;
  }
  printf("pen-rgb888 gate: %d failure(s)\n", failures);
  return 1;
}
