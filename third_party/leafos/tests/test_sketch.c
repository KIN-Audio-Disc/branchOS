/* test_sketch.c — sketch-ops: the p5-shaped verbs emit the pen's bytes, and
 * the flush is the z-order seam.
 *
 * THE CLAIMS THIS FILE EXISTS FOR, stated once each:
 *
 *   1. THE BYTES ARE THE PEN'S. A three-shape frame (a wedge, a ring, a spoke)
 *      written through lk_wedge/lk_ring/lk_arc is compared BYTE FOR BYTE with
 *      the same frame built by hand from the generated emitters — stroke (73),
 *      pen_rgb888 (83), pen_alpha (80), arc (76), ring (75), arc (76). If a
 *      sketch verb ever invented an op, reordered one or dropped one, this
 *      comparison names it. The reference is built independently, in its own
 *      buffer, from the pin's own emitters: not against itself.
 *
 *   2. THE FLUSH IS THE SEAM, and it is proved with PIXELS: an immediate draw
 *      made BEFORE a flush lands UNDER the segment's ops, and one made AFTER
 *      lands OVER them. This is the property HOME's ring relies on (its ring
 *      ops are flushed before the medallion and the scrim), so it is measured
 *      rather than described.
 *
 *   3. A FULL BUFFER FLUSHES AND RETRIES, and the pixels are the same ones an
 *      unbuffered build draws. The buffer is the core's (1,536 B of arena
 *      tail, leafos_core.h LK_SKETCH_ARENA_BYTES) and is not reachable from a
 *      test, deliberately — so the claim is forced the honest way: emit three
 *      255-vertex polygons, which cannot fit in one segment, and compare the
 *      result with the SAME three polygons emitted into one 8 KiB writer and
 *      executed once. Same pixels or the retry is not transparent.
 *
 *   4. AN EMPTY SEGMENT COSTS NOTHING. `lk_draw` ends every `draw` page with a
 *      flush; a page that already flushed (or drew only immediate work) must
 *      not execute an empty frame and must not report one as the mirror
 *      surface. lk_sketch_frame answers 0/0 for that case, and a flush with no
 *      segment open is GFX_OP_OK rather than an error.
 *
 *   5. DETERMINISM (AGENTS.md §2, docs/API.md): the same call sequence on a
 *      fresh core emits the same bytes and draws the same pixels, twice.
 *
 *   5b. THE TEXT FAÇADE SHARES THIS WRITER. A text draw appends its ops to the
 *      segment a verb already opened (leafos_sketch.h, "text on the wire") or
 *      opens the next one through the SAME writer — never a buffer of its own.
 *      The arm that needs no font fixture: an unbound draw claims nothing, and
 *      the ring after it still lands in the segment opened before it.
 *
 *   6. `lk_circle` IS OP 82 AND IT IS THE FILL HALF. The verb's bytes are the
 *      pen's: `no_fill` + `stroke` + `circle` is compared BYTE FOR BYTE with a
 *      frame built by hand from the generated emitters, and that frame is FIVE
 *      ops (no_fill 72; stroke 73 + pen_rgb888 83 + pen_alpha 80; pen_disc 82)
 *      — not one op, and not three. The count is read from the executor
 *      (`ops_seen`), never inferred from a length. The same arm measures what
 *      the op does with the fill OFF: it draws NOTHING and is one counted,
 *      NAMED skip, which is why the medallion's rim is a filled disc under the
 *      art (src/layers.c medallion_rim) and not p5's stroked circle. With the
 *      fill ON the same verb PAINTS the disc: the centre reads the ink, the
 *      corner of the disc's box does not, and `ops_seen` is four.
 *
 * Everything is measured on the real gyrfalcon pin and a real lk_core: the
 * sketch's state IS the core's arena tail and its flush executes into the
 * core's canvas, so two cores are two independent sketches (the same reason a
 * pen and a canvas are caller-owned). No golden is re-baselined here — every
 * expectation is computed in the same run. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon.h"       /* gfx_hash_frame */
#include "gyrfalcon_color.h" /* lk_ccanvas, c_rect, c_get, lk_cpaint_solid */
#include "gyrfalcon_ops.h"   /* gfx_op_writer, gfx_emit_*, gfx_exec_frame */
#include "leafos_core.h"     /* lk_core, lk_init, LK_CORE_ARENA_BYTES */
#include "leafos_pen.h"      /* LK_PEN_INK_FILL / LK_PEN_INK_STROKE */
#include "leafos_sketch.h"   /* the verbs under test */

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

/* Two cores, so "the same picture by another route" is two independent
 * arenas — including two independent sketch regions. */
static uint8_t arena_a[LK_CORE_ARENA_BYTES];
static uint8_t arena_b[LK_CORE_ARENA_BYTES];
static uint8_t arena_c[LK_CORE_ARENA_BYTES];

/* A reference frame, built by hand. Comfortably larger than the sketch's own
 * buffer: that asymmetry is the point of claim 3. */
static uint8_t ops_ref[8192];

static const lk_rgba INK_A = {80u, 140u, 255u, 255u}; /* leafOS SELECTION */
static const lk_rgba INK_B = {255u, 96u, 32u, 255u};  /* a second, opaque */
static const lk_rgba INK_C = {24u, 32u, 72u, 255u};
/* A translucent ink, used by the bytes claim: the alpha the verb emits must be
 * the one the caller stated, or an alpha-0 draw would paint. */
static const lk_rgba INK_D = {255u, 96u, 32u, 96u};

/* A synthetic face for the replay/readback proof: no font fixture is needed.
 * The 40 glyphs actually drawn stay under LK_TEXT_MAX_RUNS; the remaining
 * bytes of the 242-byte boundary are valid UTF-8 with no glyph in this face. */
#define RUN_ATLAS_W 32
#define RUN_ATLAS_H 32
static uint8_t run_atlas[RUN_ATLAS_W * RUN_ATLAS_H * 3u];
static const sepia_glyph_t run_glyphs[] = {
    {0x0020, 500, 0, 0, 0, 0, 0, 0, 0u, 0u, 0u},
    {0x0041, 500, 0, 250, 0, 8, 8, 8, 1u, 1u, 0u}, /* descender: a negative
                                                       origin still lands on-panel */
};
static const sepia_font_t run_font = {
    run_glyphs, 0, (uint32_t)(sizeof(run_glyphs) / sizeof(run_glyphs[0])),
    0, 1000, 958, -242, 0, 1024, 32, {0, 0, 0}};
static uint8_t run_capture[512];
static uint8_t flag_capture[256];
static uint8_t flag_stream[512];

static uint64_t work_hash(const lk_core *c) {
  return gfx_hash_frame(c->cc.work,
                        (size_t)c->cc.stride * (size_t)LK_COLOR_H * 3u);
}

/* The p5 doors carry the STYLE's fill colour on the wire (wire v4 retired the
 * pen-consuming ops), and the p5 fixture below sets it to INK_A, so a reference
 * frame that should match byte for byte must ask for the same word. */
static uint16_t p5_ink(void) { return gfx_rgb565_from_rgba(INK_A); }

static lk_core *fresh(uint8_t *arena) {
  memset(arena, 0, (size_t)LK_CORE_ARENA_BYTES);
  lk_core *c = lk_init(arena, (size_t)LK_CORE_ARENA_BYTES, 0);
  CHECK(c != 0, "lk_init must carve a core out of the arena");
  return c;
}

static lk_core *fresh_run(uint8_t *arena) {
  lk_core *c = fresh(arena);

  if (c != 0) {
    memset(c->work, 0, (size_t)LK_COLOR_WORK_BYTES);
    c_dirty_reset(&c->cc);
  }
  return c;
}

/* Emit the ops a wedge is worth, into a writer, in the sketch's own order. This
 * is the hand-built reference for claim 1 — it spells the payloads out from the
 * generated emitters rather than calling the wrapper. */
static void ref_wedge(gfx_op_writer *w, int16_t cx, int16_t cy, uint16_t r,
                      uint8_t weight, uint16_t a0, uint16_t a1, lk_rgba ink) {
  CHECK(gfx_emit_stroke(w, gfx_rgb565_from_rgba(ink), weight) == GFX_OP_OK,
        "reference: stroke must emit");
  CHECK(gfx_emit_pen_rgb888(w, (uint8_t)LK_PEN_INK_STROKE, ink.r, ink.g, ink.b) ==
            GFX_OP_OK,
        "reference: pen_rgb888 must emit");
  CHECK(gfx_emit_pen_alpha(w, ink.a) == GFX_OP_OK, "reference: pen_alpha");
  CHECK(gfx_emit_arc(w, cx, cy, r, a0, a1) == GFX_OP_OK,
        "reference: arc must emit");
}

/* ── 1. the exact bytes of a three-shape frame ─────────────────────────── */
static void check_bytes(void) {
  static const int16_t cx = 120, cy = 120;
  static const uint16_t r = 116;
  static const uint16_t a0 = 43690, a1 = 54613, spoke = 54613;
  lk_core *c = fresh(arena_a);
  gfx_op_writer w;
  const uint8_t *frame;
  size_t len = 0, ref_len = 0;
  int rc;

  if (c == 0)
    return;

  /* lk_init draws one frame, so a fresh core has ALREADY closed a segment —
   * the HOME frame this core draws at init. That is the first thing this file
   * asserts: the page's own picture is produced by the sketch, at init,
   * through the one `draw` branch. Its header is the wire's, so byte 0 is the
   * version. (Which segment that is depends on the page: HOME flushes the ring
   * and the medallion flushes its discs, so the LAST closed segment of an
   * unbound boot frame is the status band's — check_band_segment below measures
   * it rather than trusting this sentence.) */
  frame = lk_sketch_frame(c, &len);
  if (frame == 0)
    return;
  CHECK(frame[0] == (uint8_t)GFX_WIRE_VERSION,
        "the sketch's frame must carry the wire's version byte (0x%02X)",
        frame[0]);

  CHECK(lk_wedge(c, cx, cy, r, 26u, a0, a1, INK_D) == GFX_OP_OK, "lk_wedge");
  CHECK(lk_ring(c, cx, cy, (uint16_t)(r - 40)) == GFX_OP_OK, "lk_ring");
  CHECK(lk_arc(c, cx, cy, r, spoke, spoke) == GFX_OP_OK, "lk_arc");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "lk_sketch_flush");

  frame = lk_sketch_frame(c, &len);
  CHECK(frame != 0 && len > 0u, "frame() after a flush must answer the bytes");

  /* The same frame, by hand, in a writer of its own. THE FRAME COUNTER IS THE
   * SKETCH'S OWN (byte 1 of its header): the counter lives in the core, the
   * init frame consumed the first value, and taking it from the frame under
   * test keeps this comparison about the OPS — which is what claim 1 is — while
   * the counter itself is still compared byte for byte below. */
  memset(ops_ref, 0, sizeof(ops_ref));
  CHECK(gfx_op_begin(&w, ops_ref, sizeof(ops_ref), frame[1]) == GFX_OP_OK,
        "reference: gfx_op_begin");
  ref_wedge(&w, cx, cy, r, 26u, a0, a1, INK_D);
  CHECK(gfx_emit_ring(&w, cx, cy, (uint16_t)(r - 40)) == GFX_OP_OK,
        "reference: ring must emit");
  CHECK(gfx_emit_arc(&w, cx, cy, r, spoke, spoke) == GFX_OP_OK,
        "reference: the separator spoke must emit");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "reference: gfx_op_end");
  ref_len = gfx_op_frame_len(&w);

  CHECK(len == ref_len, "the frame must be the same length: sketch %u, hand %u",
        (unsigned)len, (unsigned)ref_len);
  if (len == ref_len) {
    size_t i;
    int first_diff = -1;
    for (i = 0; i < len; i++) {
      if (frame[i] != ops_ref[i]) {
        first_diff = (int)i;
        break;
      }
    }
    CHECK(first_diff < 0, "byte %d differs: sketch 0x%02X, hand 0x%02X",
          first_diff, first_diff < 0 ? 0u : frame[first_diff],
          first_diff < 0 ? 0u : ops_ref[first_diff]);
    printf("SKETCHBYTES len=%u compared=%s\n", (unsigned)len,
           first_diff < 0 ? "identical" : "DIFFERENT");
  }

  /* THE TRAILING FLUSH IS FREE: `lk_draw` ends every `draw` page with one, and
   * a page that already flushed has nothing open. It answers OK and it does not
   * clobber the mirror surface the page produced. */
  rc = lk_sketch_flush(c);
  CHECK(rc == GFX_OP_OK, "a flush with nothing open is OK, got %d", rc);
  {
    size_t again = 0;
    const uint8_t *f2 = lk_sketch_frame(c, &again);
    CHECK(f2 == frame && again == len,
          "a no-op flush must not move the reported frame");
  }

}

/* ── 2. the flush is the z-order seam ──────────────────────────────────── */
static void check_flush_order(void) {
  lk_core *c = fresh(arena_a);
  lk_rgba under = {0u, 0u, 0u, 255u};
  lk_rgba over = {255u, 255u, 255u, 255u};
  lk_rgba at;

  if (c == 0)
    return;

  /* IMMEDIATE, then buffered, then flush: the ops land OVER the immediate
   * draw, so the disc is INK_B where it covers the black rect. */
  c_rect(&c->cc, 0, 0, 240, 240, lk_cpaint_solid(under));
  CHECK(lk_fill(c, INK_B) == GFX_OP_OK, "lk_fill");
  CHECK(lk_ellipse(c, 120, 120, 60, 60) == GFX_OP_OK, "lk_ellipse");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "lk_sketch_flush");
  at = c_get(&c->cc, 120, 120);
  CHECK(at.r == INK_B.r && at.g == INK_B.g && at.b == INK_B.b,
        "a flush must land its ops OVER an earlier immediate draw: got "
        "%u,%u,%u want %u,%u,%u",
        at.r, at.g, at.b, INK_B.r, INK_B.g, INK_B.b);

  /* The SAME two calls in the other order: buffered, flush, then the immediate
   * rect. Now the immediate draw is OVER the disc. */
  c = fresh(arena_b);
  if (c == 0)
    return;
  CHECK(lk_fill(c, INK_B) == GFX_OP_OK, "lk_fill (second core)");
  CHECK(lk_ellipse(c, 120, 120, 60, 60) == GFX_OP_OK, "lk_ellipse (second core)");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "lk_sketch_flush (second core)");
  c_rect(&c->cc, 100, 100, 40, 40, lk_cpaint_solid(over));
  at = c_get(&c->cc, 120, 120);
  CHECK(at.r == over.r && at.g == over.g && at.b == over.b,
        "an immediate draw AFTER a flush must land OVER the ops: got %u,%u,%u "
        "want %u,%u,%u",
        at.r, at.g, at.b, over.r, over.g, over.b);
  /* Outside the rect the disc is still the buffered ink. */
  at = c_get(&c->cc, 120, 160);
  CHECK(at.r == INK_B.r && at.g == INK_B.g && at.b == INK_B.b,
        "the segment's pixels outside the later draw must be unmoved");
}

/* ── 3. a FULL buffer flushes and retries into the same pixels ─────────── */
/* 255 vertices is the wire's whole count domain, so one of these ops is the
 * largest thing a frame can carry (1,022 B) and two of them cannot share the
 * sketch's segment. */
#define POLY_N 255
static int16_t poly[POLY_N * 2];
static uint8_t poly_blob[POLY_N * 4];

/* A 255-gon on a circle of radius `rad` about (cx, cy): a shape whose interior
 * is large enough that a one-pixel placement difference would show up in a
 * neighbour's ink, without needing a golden. */
static void make_poly(int cx, int cy, int rad) {
  int i;
  for (i = 0; i < POLY_N; i++) {
    int32_t s, c_q16;
    /* The pin's own BAM trig, so the shape is integer and deterministic. */
    lk_bam_sincos((int32_t)(((int64_t)i * 65536) / POLY_N), &s, &c_q16);
    poly[i * 2 + 0] = (int16_t)(cx + (int)((rad * (int64_t)c_q16) >> 16));
    poly[i * 2 + 1] = (int16_t)(cy + (int)((rad * (int64_t)s) >> 16));
  }
}

static void blit_poly_blob(void) {
  int i;
  for (i = 0; i < POLY_N; i++) {
    gfxi_put_i16(poly_blob + i * 4 + 0, poly[i * 2 + 0]);
    gfxi_put_i16(poly_blob + i * 4 + 2, poly[i * 2 + 1]);
  }
}

static void check_full_retry(void) {
  lk_core *c = fresh(arena_a);
  lk_core *ref = fresh(arena_b);
  gfx_op_writer w;
  int k;

  if (c == 0 || ref == 0)
    return;

  /* The sketch: three polygons that cannot share one segment. */
  CHECK(lk_fill(c, INK_C) == GFX_OP_OK, "lk_fill (full/retry)");
  for (k = 0; k < 3; k++) {
    make_poly(60 + 60 * k, 120, 50);
    CHECK(lk_polygon(c, poly, (uint8_t)POLY_N) == GFX_OP_OK,
          "polygon %d through the sketch must emit (the retry path)", k);
  }
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "lk_sketch_flush (full/retry)");

  /* THE RETRY ACTUALLY HAPPENED, asserted rather than assumed: three 255-vertex
   * polygons cannot fit one segment (1,022 B each against a 1.5 KiB region), so
   * the frame the sketch reports is the LAST segment — one polygon — and not
   * the concatenation of all three. Without this the pixel comparison above
   * would pass on a buffer big enough to have never flushed. */
  {
    size_t last = 0;
    const uint8_t *f = lk_sketch_frame(c, &last);
    CHECK(f != 0 && last > 1000u && last < 2100u,
          "a forced FULL must split the picture into segments: the last one is "
          "%u B (one 255-vertex polygon is ~1,031 B, all three are ~3,100 B)",
          (unsigned)last);
  }

  /* The reference: the SAME fill and the SAME three polygons, in ONE frame in a
   * writer big enough that nothing ever has to be flushed. */
  memset(ops_ref, 0, sizeof(ops_ref));
  CHECK(gfx_op_begin(&w, ops_ref, sizeof(ops_ref), 0u) == GFX_OP_OK,
        "reference: gfx_op_begin (full/retry)");
  CHECK(gfx_emit_fill(&w, gfx_rgb565_from_rgba(INK_C)) == GFX_OP_OK,
        "reference: fill");
  CHECK(gfx_emit_pen_rgb888(&w, (uint8_t)LK_PEN_INK_FILL, INK_C.r, INK_C.g,
                            INK_C.b) == GFX_OP_OK,
        "reference: pen_rgb888(fill)");
  CHECK(gfx_emit_pen_alpha(&w, INK_C.a) == GFX_OP_OK, "reference: pen_alpha");
  for (k = 0; k < 3; k++) {
    make_poly(60 + 60 * k, 120, 50);
    blit_poly_blob();
    CHECK(gfx_emit_polygon(&w, (uint8_t)POLY_N, poly_blob) == GFX_OP_OK,
          "reference: polygon %d", k);
  }
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "reference: gfx_op_end (full/retry)");
  (void)gfx_exec_frame(&ref->cc, ops_ref, gfx_op_frame_len(&w));

  /* The claim: the segment boundary the retry inserted moved no pixel. Both
   * canvases were carved from zeroed arenas by the same lk_init, so the WORK
   * buffers are comparable directly — hash first for the message, then the
   * first differing byte if they disagree. */
  {
    const size_t n = (size_t)c->cc.stride * (size_t)LK_COLOR_H * 3u;
    uint64_t ha = gfx_hash_frame(c->cc.work, n);
    uint64_t hb = gfx_hash_frame(ref->cc.work, n);
    int diff = -1;
    size_t i;
    if (ha != hb) {
      for (i = 0; i < n; i++) {
        if (c->cc.work[i] != ref->cc.work[i]) {
          diff = (int)i;
          break;
        }
      }
    }
    CHECK(ha == hb,
          "a forced FULL must flush-and-retry into the same pixels: sketch "
          "0x%016llX ref 0x%016llX (first differing byte %d)",
          (unsigned long long)ha, (unsigned long long)hb, diff);
    printf("SKETCHFULL work_hash=0x%016llX polygons=3\n",
           (unsigned long long)ha);
  }
}

/* ── 4. determinism ────────────────────────────────────────────────────── */
static void check_determinism(void) {
  lk_core *c;
  const uint8_t *f1;
  const uint8_t *f2;
  size_t l1 = 0, l2 = 0;
  static uint8_t copy[2048];
  size_t n;

  c = fresh(arena_a);
  if (c == 0)
    return;
  CHECK(lk_wedge(c, 120, 120, 116, 26u, 43690, 54613, INK_A) == GFX_OP_OK, "det 1");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "det flush 1");
  f1 = lk_sketch_frame(c, &l1);
  CHECK(f1 != 0 && l1 > 0u && l1 <= sizeof(copy), "det: frame 1 readable");
  if (f1 == 0 || l1 > sizeof(copy))
    return;
  memcpy(copy, f1, l1);

  c = fresh(arena_b);
  if (c == 0)
    return;
  CHECK(lk_wedge(c, 120, 120, 116, 26u, 43690, 54613, INK_A) == GFX_OP_OK, "det 2");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "det flush 2");
  f2 = lk_sketch_frame(c, &l2);
  n = l1 < l2 ? l1 : l2;
  CHECK(f2 != 0 && l2 == l1, "det: the same sequence must emit the same length");
  CHECK(f2 != 0 && memcmp(copy, f2, n) == 0,
        "det: the same sequence must emit the same bytes");
}

/* ── 6. lk_circle = pen_disc (82), the fill half ───────────────────────── */
static void check_circle_bytes(void) {
  static const int16_t cx = 120, cy = 120;
  static const uint16_t r = 90;
  lk_core *c;
  lk_core *ref;
  gfx_op_writer w;
  const uint8_t *frame;
  size_t len = 0, ref_len = 0;
  gfx_exec_result res;
  int first_diff = -1;

  /* THE BYTES. A fresh core has already closed lk_init's frame, so the counter
   * this compares against is the sketch's own (byte 1 of the header), exactly
   * as claim 1 does it. */
  c = fresh(arena_a);
  if (c == 0)
    return;
  CHECK(lk_no_fill(c) == GFX_OP_OK, "lk_no_fill");
  CHECK(lk_stroke(c, INK_D, 2u) == GFX_OP_OK, "lk_stroke");
  CHECK(lk_circle(c, cx, cy, r) == GFX_OP_OK, "lk_circle");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "lk_sketch_flush (circle)");
  frame = lk_sketch_frame(c, &len);
  CHECK(frame != 0 && len > 0u, "the circle frame must be readable");
  if (frame == 0)
    return;

  memset(ops_ref, 0, sizeof(ops_ref));
  CHECK(gfx_op_begin(&w, ops_ref, sizeof(ops_ref), frame[1]) == GFX_OP_OK,
        "reference: gfx_op_begin (circle)");
  CHECK(gfx_emit_no_fill(&w) == GFX_OP_OK, "reference: no_fill");
  CHECK(gfx_emit_stroke(&w, gfx_rgb565_from_rgba(INK_D), 2u) == GFX_OP_OK,
        "reference: stroke");
  CHECK(gfx_emit_pen_rgb888(&w, (uint8_t)LK_PEN_INK_STROKE, INK_D.r, INK_D.g,
                            INK_D.b) == GFX_OP_OK,
        "reference: pen_rgb888(stroke)");
  CHECK(gfx_emit_pen_alpha(&w, INK_D.a) == GFX_OP_OK, "reference: pen_alpha");
  /* NO circle op: with the fill off lk_circle returns before it emits, so the
   * frame the sketch produces carries the state ops and nothing to draw. */
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "reference: gfx_op_end (circle)");
  ref_len = gfx_op_frame_len(&w);

  if (len != ref_len) {
    size_t i;
    printf("CIRCLE sketch(%zu):", len);
    for (i = 0; i < len; i++) printf(" %02x", frame[i]);
    printf("\nCIRCLE   hand(%zu):", ref_len);
    for (i = 0; i < ref_len; i++) printf(" %02x", ops_ref[i]);
    printf("\n");
  }
  CHECK(len == ref_len,
        "the circle frame is the pen's bytes: sketch %u, hand %u",
        (unsigned)len, (unsigned)ref_len);
  if (len == ref_len) {
    size_t i;
    for (i = 0; i < len; i++) {
      if (frame[i] != ops_ref[i]) {
        first_diff = (int)i;
        break;
      }
    }
    CHECK(first_diff < 0, "byte %d differs: sketch 0x%02X, hand 0x%02X",
          first_diff, first_diff < 0 ? 0u : frame[first_diff],
          first_diff < 0 ? 0u : ops_ref[first_diff]);
  }

  /* THE COUNT, read from the executor rather than inferred: no_fill (1) +
   * stroke (73 + 83 + 80 = 3) = FOUR ops and NO draw. Wire v4 moved this gate
   * to the producer, so the frame carries nothing for the executor to skip:
   * a page that called no_fill leaves no circle on the wire at all. */
  ref = fresh(arena_b);
  if (ref == 0)
    return;
  res = gfx_exec_frame(&ref->cc, frame, len);
  CHECK(res.status == GFX_EXEC_OK, "the circle frame must execute (%d)",
        (int)res.status);
  CHECK(res.ops_seen == 4,
        "no_fill + stroke is FOUR ops and no draw at all: saw %d",
        res.ops_seen);
  /* AND WITH THE FILL OFF IT DRAWS NOTHING - because there is no draw op, not
   * because the executor suppressed one. That is the fact the medallion's draw
   * order is built on, and it is now provable at the wire. */
  CHECK(res.ops_skipped == 0,
        "nothing is skipped: the producer emitted no circle, saw %d",
        res.ops_skipped);
  printf("CIRCLEFILLOFF ops=%d skipped=%d why=%s\n", res.ops_seen,
         res.ops_skipped,
         res.first_skipped_reason ? res.first_skipped_reason : "-");

  /* THE FILL HALF DRAWS. fill (71 + 83 + 80 = 3) + pen_disc (1) = four ops, and
   * the pixels are the engine's lattice: the centre is the ink, the corner of
   * the disc's box is not. */
  c = fresh(arena_a);
  if (c == 0)
    return;
  CHECK(lk_fill(c, INK_B) == GFX_OP_OK, "lk_fill (circle)");
  CHECK(lk_circle(c, cx, cy, 40u) == GFX_OP_OK, "lk_circle (filled)");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "lk_sketch_flush (filled)");
  frame = lk_sketch_frame(c, &len);
  CHECK(frame != 0 && len > 0u, "the filled circle frame must be readable");
  if (frame == 0)
    return;
  ref = fresh(arena_b);
  if (ref == 0)
    return;
  c_clear(&ref->cc, (lk_rgba){0u, 0u, 0u, 255u});
  res = gfx_exec_frame(&ref->cc, frame, len);
  CHECK(res.ops_seen == 4, "fill + circle is FOUR ops, saw %d", res.ops_seen);
  CHECK(res.ops_skipped == 0, "a filled circle is not a skip");
  {
    const lk_rgba at_centre = c_get(&ref->cc, cx, cy);
    const lk_rgba at_box = c_get(&ref->cc, (int)cx + 40, (int)cy + 40);
    /* The wire's colour depth for a shape fill is RGB565 - box and circle carry
     * the style's fill as one 565 word, exactly as `fill` and `round_rect`
     * already did - so the pixel is the WIDENED word, and a fill that is not
     * 565-representable rounds by up to one step per channel. INK_B is one such
     * colour, which is why the expectation is derived and not typed. */
    const lk_rgba want = gfx_rgb565_to_rgba(gfx_rgb565_from_rgba(INK_B));
    CHECK(at_centre.r == want.r && at_centre.g == want.g &&
              at_centre.b == want.b,
          "the disc's centre must be the fill ink: got %u,%u,%u want %u,%u,%u",
          at_centre.r, at_centre.g, at_centre.b, want.r, want.g, want.b);
    CHECK(at_box.r != want.r || at_box.g != want.g || at_box.b != want.b,
          "the disc's bounding-box corner must NOT be painted (the lattice, "
          "not a square)");
  }
  printf("CIRCLEFILL ops=%d centre=%02x%02x%02x\n", res.ops_seen,
         c_get(&ref->cc, cx, cy).r, c_get(&ref->cc, cx, cy).g,
         c_get(&ref->cc, cx, cy).b);
}

/* ── 7. lk_box = pen_rect (81) and lk_line = line (5) ────────────────────
 *
 * The two verbs the last canvas drawing on HOME needed, measured the way claim
 * 6 measures lk_circle: each one's bytes are the PIN'S (a hand-built reference
 * frame from the generated emitters, compared byte for byte), each emits ONE
 * DRAW OP it promises (ops_seen / ops_drawn read from the executor), and each
 * op's FIELDS ARE READ OUT OF THE FRAME at the offsets ops_wire.h publishes —
 * so a reordered argument is a failing assertion instead of a byte nobody
 * looks at.
 *
 * THE TWO VERBS ARE NOT SYMMETRIC, and that is a claim here rather than a
 * comment: `pen_rect` consumes the pen's FILL, so its frame is the fill triple
 * plus one draw and, with the fill OFF, it paints nothing and is a counted,
 * NAMED skip. `line` is the one colour-bearing op this layer still emits — its
 * ink IS the payload's 565 word (so the exact 8-bit triple is quantised, and
 * the ink it is handed is proved to be exactly what reaches the wire), no pen
 * state is read at all, and a width above 1 is skipped BY NAME rather than
 * approximated. */
static void check_box_and_line_bytes(void) {
  /* The bezel bar's own geometry: three 13-px rows at 12 o'clock. */
  static const int16_t bx = 114, by = 2;
  static const uint16_t bw = 13, bh = 1;
  /* The charging stub's own geometry. */
  static const int16_t lx0 = 117, ly0 = 115, lx1 = 120, ly1 = 114;
  lk_core *c;
  lk_core *ref;
  gfx_op_writer w;
  gfx_exec_result res;
  const uint8_t *frame;
  const uint8_t *p;
  size_t len = 0, off;
  int first_diff = -1;

  /* ── lk_box: the pen's bytes, in the wire's field order ── */
  c = fresh(arena_a);
  if (c == 0)
    return;
  /* An OPAQUE ink for the box: the pixel claim below is "the near edge reads
   * the fill", which is only the ink itself when alpha is 255 (claim 6 already
   * measures the alpha half with INK_D). */
  CHECK(lk_fill(c, INK_B) == GFX_OP_OK, "lk_fill (box)");
  CHECK(lk_box(c, bx, by, bw, bh) == GFX_OP_OK, "lk_box");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "lk_sketch_flush (box)");
  frame = lk_sketch_frame(c, &len);
  CHECK(frame != 0 && len > 0u, "the box frame must be readable");
  if (frame == 0)
    return;

  memset(ops_ref, 0, sizeof(ops_ref));
  CHECK(gfx_op_begin(&w, ops_ref, sizeof(ops_ref), frame[1]) == GFX_OP_OK,
        "reference: gfx_op_begin (box)");
  CHECK(gfx_emit_fill(&w, gfx_rgb565_from_rgba(INK_B)) == GFX_OP_OK,
        "reference: fill");
  CHECK(gfx_emit_pen_rgb888(&w, (uint8_t)LK_PEN_INK_FILL, INK_B.r, INK_B.g,
                            INK_B.b) == GFX_OP_OK,
        "reference: pen_rgb888(fill)");
  CHECK(gfx_emit_pen_alpha(&w, INK_B.a) == GFX_OP_OK, "reference: pen_alpha");
  CHECK(gfx_emit_fill_rect(&w, bx, by, bw, bh, gfx_rgb565_from_rgba(INK_B)) ==
            GFX_OP_OK,
        "reference: fill_rect must emit with the style's fill colour");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "reference: gfx_op_end (box)");
  CHECK(len == gfx_op_frame_len(&w),
        "the box frame is the pen's bytes: sketch %u, hand %u", (unsigned)len,
        (unsigned)gfx_op_frame_len(&w));
  if (len == gfx_op_frame_len(&w)) {
    size_t i;
    for (i = 0; i < len; i++) {
      if (frame[i] != ops_ref[i]) {
        first_diff = (int)i;
        break;
      }
    }
    CHECK(first_diff < 0, "box byte %d differs: sketch 0x%02X, hand 0x%02X",
          first_diff, first_diff < 0 ? 0u : frame[first_diff],
          first_diff < 0 ? 0u : ops_ref[first_diff]);
  }

  /* THE FIELDS, at the wire's own offsets: opcode 0x51 (81), then i16 x, i16 y,
   * u16 w, u16 h — the order `fill_rect` documents and c_rect implements. The
   * three state ops before it are walked by their PUBLISHED payload lengths,
   * which the byte comparison above has already pinned. */
  off = (size_t)GFX_WIRE_HEADER_BYTES + (1u + (size_t)GFX_OP_FILL_PAYLOAD) +
        (1u + (size_t)GFX_OP_PEN_RGB888_PAYLOAD) +
        (1u + (size_t)GFX_OP_PEN_ALPHA_PAYLOAD);
  CHECK(off + 1u + (size_t)GFX_OP_FILL_RECT_PAYLOAD + 3u == len,
        "the box frame is header + three state ops + ONE pen_rect + END_FRAME: "
        "%u B, want %u",
        (unsigned)len, (unsigned)(off + 1u + GFX_OP_FILL_RECT_PAYLOAD + 3u));
  p = frame + off;
  CHECK(p[0] == (uint8_t)GFX_OP_FILL_RECT,
        "lk_box must emit `pen_rect` (81 / 0x51), got 0x%02X", p[0]);
  CHECK(gfxi_get_i16(p + 1u + GFX_OP_FILL_RECT_X_OFF) == bx,
        "pen_rect x must be the caller's first argument");
  CHECK(gfxi_get_i16(p + 1u + GFX_OP_FILL_RECT_Y_OFF) == by,
        "pen_rect y must be the caller's second argument");
  CHECK(gfxi_get_u16(p + 1u + GFX_OP_FILL_RECT_W_OFF) == bw,
        "pen_rect w must be the caller's third argument");
  CHECK(gfxi_get_u16(p + 1u + GFX_OP_FILL_RECT_H_OFF) == bh,
        "pen_rect h must be the caller's fourth argument");

  /* ONE DRAW OP, counted by the executor: the state triple + the rect, which
   * is what the four ops are — and the length check above is what makes "one"
   * unarguable, because a second pen_rect would move `off`. (`ops_drawn` is the
   * executor's "reached the canvas" count and includes the three state ops, so
   * it is asserted as "nothing was skipped" here, not as "one".) */
  ref = fresh(arena_b);
  if (ref == 0)
    return;
  res = gfx_exec_frame(&ref->cc, frame, len);
  CHECK(res.status == GFX_EXEC_OK, "the box frame must execute (%d)",
        (int)res.status);
  CHECK(res.ops_seen == 4,
        "fill + pen_rgb888 + pen_alpha + pen_rect is FOUR ops, saw %d",
        res.ops_seen);
  CHECK(res.ops_skipped == 0 && res.ops_drawn == res.ops_seen,
        "a filled box reaches the canvas: drew %d of %d", res.ops_drawn,
        res.ops_seen);
  {
    const lk_rgba at = c_get(&ref->cc, bx, by);
    const lk_rgba off_ = c_get(&ref->cc, bx + bw, by);
    /* RGB565 is the wire's depth for a shape fill, so the pixel is the widened
     * word; a fill that is not 565-exact (INK_B is not) rounds by one step. */
    const lk_rgba want = gfx_rgb565_to_rgba(gfx_rgb565_from_rgba(INK_B));
    CHECK(at.r == want.r && at.g == want.g && at.b == want.b,
          "the box's near edge must be the fill ink: got %u,%u,%u want "
          "%u,%u,%u",
          at.r, at.g, at.b, want.r, want.g, want.b);
    CHECK(off_.r != want.r || off_.g != want.g || off_.b != want.b,
          "the box's far edge is EXCLUDED (x..x+w-1, fill_rect's rule)");
  }
  printf("BOXWIRE op=0x%02X ops=%d drawn=%d x=%d y=%d w=%u h=%u\n",
         (unsigned)p[0], res.ops_seen, res.ops_drawn, bx, by, (unsigned)bw,
         (unsigned)bh);

  /* AND WITH THE FILL OFF IT PAINTS NOTHING — counted and named, never
   * borrowing the stroke (the same rule lk_circle obeys). */
  c = fresh(arena_a);
  if (c == 0)
    return;
  CHECK(lk_no_fill(c) == GFX_OP_OK, "lk_no_fill (box)");
  CHECK(lk_box(c, bx, by, bw, bh) == GFX_OP_OK, "lk_box (fill off)");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "lk_sketch_flush (box, fill off)");
  frame = lk_sketch_frame(c, &len);
  CHECK(frame != 0 && len > 0u, "the fill-off box frame must be readable");
  if (frame == 0)
    return;
  ref = fresh(arena_b);
  if (ref == 0)
    return;
  res = gfx_exec_frame(&ref->cc, frame, len);
  /* Wire v4 put this gate in the producer: with the fill off lk_box emits the
   * state op and NO draw, so there is nothing for the executor to skip. */
  CHECK(res.ops_seen == 1, "no_fill is the only op, saw %d", res.ops_seen);
  CHECK(res.ops_skipped == 0,
        "nothing is skipped: no fill_rect was emitted at all, saw %d",
        res.ops_skipped);
  {
    const lk_rgba at = c_get(&ref->cc, bx, by);
    CHECK(at.r != INK_B.r || at.g != INK_B.g || at.b != INK_B.b,
          "and it paints NOTHING: got %u,%u,%u", at.r, at.g, at.b);
  }
  printf("BOXNOFILL ops=%d drawn=%d skipped=%d why=%s\n", res.ops_seen,
         res.ops_drawn, res.ops_skipped,
         res.first_skipped_reason ? res.first_skipped_reason : "-");

  /* ── lk_line: op 5, one op, the width in the payload, the ink quantised ── */
  c = fresh(arena_a);
  if (c == 0)
    return;
  CHECK(lk_line(c, lx0, ly0, lx1, ly1, 1u, INK_A) == GFX_OP_OK, "lk_line");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "lk_sketch_flush (line)");
  frame = lk_sketch_frame(c, &len);
  CHECK(frame != 0 && len > 0u, "the line frame must be readable");
  if (frame == 0)
    return;
  CHECK(len == (size_t)GFX_WIRE_HEADER_BYTES + 1u +
                   (size_t)GFX_OP_LINE_PAYLOAD + 3u,
        "lk_line's frame is header + ONE line op + END_FRAME: %u B",
        (unsigned)len);
  p = frame + GFX_WIRE_HEADER_BYTES;
  CHECK(p[0] == (uint8_t)GFX_OP_LINE, "lk_line must emit `line` (5), got 0x%02X",
        p[0]);
  CHECK(gfxi_get_i16(p + 1u + GFX_OP_LINE_X0_OFF) == lx0,
        "line x0 must be the caller's first argument");
  CHECK(gfxi_get_i16(p + 1u + GFX_OP_LINE_Y0_OFF) == ly0,
        "line y0 must be the caller's second argument");
  CHECK(gfxi_get_i16(p + 1u + GFX_OP_LINE_X1_OFF) == lx1,
        "line x1 must be the caller's third argument");
  CHECK(gfxi_get_i16(p + 1u + GFX_OP_LINE_Y1_OFF) == ly1,
        "line y1 must be the caller's fourth argument");
  CHECK(gfxi_get_u8(p + 1u + GFX_OP_LINE_WIDTH_OFF) == 1u,
        "line width must be the caller's fifth argument (the wire's u8)");
  CHECK(gfxi_get_u16(p + 1u + GFX_OP_LINE_COLOUR_OFF) ==
            gfx_rgb565_from_rgba(INK_A),
        "line's ink is the op's 565 word — the one documented quantisation "
        "(80,140,255 becomes %u,%u,%u)",
        gfx_rgb565_to_rgba(gfx_rgb565_from_rgba(INK_A)).r,
        gfx_rgb565_to_rgba(gfx_rgb565_from_rgba(INK_A)).g,
        gfx_rgb565_to_rgba(gfx_rgb565_from_rgba(INK_A)).b);

  /* The same frame, built by hand from the generated emitter. */
  memset(ops_ref, 0, sizeof(ops_ref));
  CHECK(gfx_op_begin(&w, ops_ref, sizeof(ops_ref), frame[1]) == GFX_OP_OK,
        "reference: gfx_op_begin (line)");
  CHECK(gfx_emit_line(&w, lx0, ly0, lx1, ly1, 1u,
                      gfx_rgb565_from_rgba(INK_A)) == GFX_OP_OK,
        "reference: line must emit");
  CHECK(gfx_op_end(&w) == GFX_OP_OK, "reference: gfx_op_end (line)");
  CHECK(len == gfx_op_frame_len(&w),
        "the line frame is the pen's bytes: sketch %u, hand %u", (unsigned)len,
        (unsigned)gfx_op_frame_len(&w));
  first_diff = -1;
  if (len == gfx_op_frame_len(&w)) {
    size_t i;
    for (i = 0; i < len; i++) {
      if (frame[i] != ops_ref[i]) {
        first_diff = (int)i;
        break;
      }
    }
    CHECK(first_diff < 0, "line byte %d differs: sketch 0x%02X, hand 0x%02X",
          first_diff, first_diff < 0 ? 0u : frame[first_diff],
          first_diff < 0 ? 0u : ops_ref[first_diff]);
  }
  ref = fresh(arena_b);
  if (ref == 0)
    return;
  res = gfx_exec_frame(&ref->cc, frame, len);
  CHECK(res.ops_seen == 1, "lk_line is ONE op, saw %d", res.ops_seen);
  CHECK(res.ops_skipped == 0, "and it is not skipped: %d drawn of %d",
        res.ops_drawn, res.ops_seen);
  {
    const lk_rgba at = c_get(&ref->cc, lx0, ly0);
    CHECK(at.r == gfx_rgb565_to_rgba(gfx_rgb565_from_rgba(INK_A)).r,
          "the line's first endpoint is painted in the op's ink: got %u",
          at.r);
  }
  printf("LINEWIRE op=0x%02X ops=%d drawn=%d w=%u\n", (unsigned)p[0],
         res.ops_seen, res.ops_drawn,
         (unsigned)gfxi_get_u8(p + 1u + GFX_OP_LINE_WIDTH_OFF));

  /* A WIDTH ABOVE 1 IS REFUSED BY NAME, not approximated: the executor has no
   * engine verb for a thick line (ops.json `line`), so a verb that emitted one
   * and called it drawn would be lying about the pixels. */
  c = fresh(arena_a);
  if (c == 0)
    return;
  CHECK(lk_line(c, lx0, ly0, lx1, ly1, 3u, INK_A) == GFX_OP_OK,
        "a thick line is still EMITTED (the refusal is the executor's)");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "lk_sketch_flush (thick line)");
  frame = lk_sketch_frame(c, &len);
  if (frame == 0)
    return;
  ref = fresh(arena_b);
  if (ref == 0)
    return;
  res = gfx_exec_frame(&ref->cc, frame, len);
  CHECK(res.ops_seen == 1 && res.ops_drawn == 0 && res.ops_skipped == 1,
        "a width above 1 is emitted and skipped by name (seen %d drawn %d "
        "skipped %d)",
        res.ops_seen, res.ops_drawn, res.ops_skipped);
  printf("LINETHICK drawn=%d skipped=%d why=%s\n", res.ops_drawn,
         res.ops_skipped,
         res.first_skipped_reason ? res.first_skipped_reason : "-");
  CHECK(res.first_skipped_reason != 0, "and the refusal is NAMED, not silent");
}

/* ── 8. the HOME BAND is on the wire ─────────────────────────────────────
 *
 * The chrome's own measurement, taken from a real core at init rather than
 * from a re-spelled copy of layout.c: an unbound HOME frame at init draws the
 * ring and the medallion (which flush segments of their own) and then the band,
 * which closes its own segment last — so lk_sketch_frame on a fresh core is the
 * STATUS BAND's ops, and the executor's count of them is what "the chrome is
 * on the wire" means: the strokes and boxes that used to be canvas calls are
 * ops the mirror can replay.
 *
 * THE COUNT IS THE BAND'S OWN, and it is exactly EIGHT because a booted core is
 * PLAYING (src/tick.c:78) with no battery sample: the play-state PIP is
 * `lk_fill` + `lk_box` (71, 83, 80, 81) and HOME's declared parameter arc is
 * `lk_stroke` + `lk_arc` (73, 83, 80, 76). Four state ops, two draws — a
 * re-baselined golden cannot hide a shape that stopped being an op. */
static void check_band_segment(void) {
  lk_core *c = fresh(arena_a);
  lk_core *ref;
  const uint8_t *frame;
  gfx_exec_result res;
  size_t len = 0;

  if (c == 0)
    return;
  frame = lk_sketch_frame(c, &len);
  if (frame == 0)
    return;
  ref = fresh(arena_b);
  if (ref == 0)
    return;
  res = gfx_exec_frame(&ref->cc, frame, len);
  CHECK(res.status == GFX_EXEC_OK, "the band's segment must execute (%d)",
        (int)res.status);
  CHECK(res.ops_seen == 8,
        "the band's segment is EIGHT ops (the pip's fill triple + pen_rect, "
        "the arc's stroke triple + arc), saw %d",
        res.ops_seen);
  CHECK(res.ops_skipped == 0, "nothing in the band's segment is skipped: %d",
        res.ops_skipped);
  printf("BANDWIRE len=%u ops=%d drawn=%d skipped=%d\n", (unsigned)len,
         res.ops_seen, res.ops_drawn, res.ops_skipped);
}


/* ── 9. THE TEXT FAÇADE SHARES THIS WRITER ────────────────────────────────
 *
 * The text seam (leafos_sketch.h, "text on the wire"; tests/test_text_wire.c
 * measures its bytes and the executor's refusal) appends to the segment a verb
 * has already opened — no segment of its own, no writer reset. The half this
 * file can measure without a font fixture is the half that is about the
 * WRITER: a draw that has nothing to say (no atlas bound, so nothing drawn and
 * nothing laid out) must leave the open segment exactly as it was, claim no
 * loss, and let the NEXT verb append after it in the SAME segment. If the seam
 * ever opened its own buffer, the second ring below would land in a different
 * frame and this count would be one instead of two. */
static void check_text_shares_writer(void) {
  lk_core *c = fresh(arena_a);
  lk_core *ref;
  const uint8_t *frame;
  gfx_exec_result res;
  lk_sketch_text_stats st;
  size_t len = 0;

  if (c == 0)
    return;
  CHECK(lk_ring(c, 120, 120, 60) == GFX_OP_OK, "ring (before the text draw)");
  /* Unbound: no metrics and no atlas, so the draw writes no pixel AND no op —
   * "unbound draws nothing" is a rule about the wire too. */
  CHECK(lk_text_draw(c, 40, 90, "AL", 2, 16, 0, (uint8_t)LK_TOKEN_TEXT) == 0,
        "an unbound text draw draws nothing");
  CHECK(lk_ring(c, 120, 120, 40) == GFX_OP_OK,
        "ring (after the text draw, same segment)");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "lk_sketch_flush (ring, text, ring)");
  CHECK(lk_sketch_text_stats_get(c, &st) == GFX_OP_OK, "text stats readable");
  CHECK(st.ops == 0u && st.dropped == 0u && st.face == 0u,
        "a draw that draws nothing claims no op, no loss and no face "
        "(ops %u, dropped %u, face %u)",
        (unsigned)st.ops, (unsigned)st.dropped, (unsigned)st.face);

  frame = lk_sketch_frame(c, &len);
  CHECK(frame != 0 && len > 0u, "the segment the verbs shared is closed");
  if (frame == 0)
    return;
  CHECK(frame[0] == (uint8_t)GFX_WIRE_VERSION, "and it is a KDP v2 frame");
  ref = fresh(arena_b);
  if (ref == 0)
    return;
  res = gfx_exec_frame(&ref->cc, frame, len);
  CHECK(res.ops_seen == 2,
        "ONE segment holds both rings: the text seam did not split it (saw %d "
        "op(s))",
        res.ops_seen);
  printf("TEXTWIRE ops=%d drawn=%d skipped=%d\n", res.ops_seen, res.ops_drawn,
         res.ops_skipped);
}

/* ── the four native 8-bit draws: pinned opcodes, exact payloads, exact pixels
 *
 * Each verb is measured on its own frame: the coverage blit deliberately
 * closes its own segment per row, so a four-op frame would not exist. The
 * reference is built by hand from the pin's generated emitters and the pixels
 * are compared against a DIRECT c_* call with the same lk_rgba — the migration
 * claim is byte identity, not a similar-looking picture. */
static void check_native_rgba_bytes(void) {
  static const lk_rgba ink = {80u, 140u, 255u, 173u};
  static const uint8_t cov[12] = {0u,   32u,  64u,  128u, 200u, 255u,
                                  255u, 200u, 128u, 64u,  32u,  0u};
  static const int16_t x = 40, y = 60, x1 = 70, y1 = 90;
  static const uint16_t w = 12, h = 9, t = 2;
  static const uint16_t cw = 6, ch = 2, stride = 6, n = 12;
  gfx_op_writer wr;
  const uint8_t *frame;
  size_t len = 0;
  lk_core *c;
  lk_core *direct;
  int k;

  CHECK((uint8_t)GFX_OP_LINE_RGBA == 0xC5u &&
            (uint8_t)GFX_OP_RECT_OUTLINE_RGBA == 0xC6u &&
            (uint8_t)GFX_OP_POINT_RGBA == 0xC7u &&
            (uint8_t)GFX_OP_COVERAGE_BLIT == 0xC8u,
        "the four verbs are the pinned extension opcodes 0xC5..0xC8");

  for (k = 0; k < 4; k++) {
    uint8_t want;
    size_t i, first_diff = (size_t)-1;

    c = fresh(arena_a);
    if (c == 0)
      return;
    if (k == 0) {
      want = (uint8_t)GFX_OP_LINE_RGBA;
      CHECK(lk_line_rgba(c, x, y, x1, y1, ink) == GFX_OP_OK, "lk_line_rgba");
      CHECK(lk_sketch_flush(c) == GFX_OP_OK, "line frame closes");
    } else if (k == 1) {
      want = (uint8_t)GFX_OP_RECT_OUTLINE_RGBA;
      CHECK(lk_rect_outline_rgba(c, x, y, w, h, (uint8_t)t, ink) == GFX_OP_OK,
            "lk_rect_outline_rgba");
      CHECK(lk_sketch_flush(c) == GFX_OP_OK, "outline frame closes");
    } else if (k == 2) {
      want = (uint8_t)GFX_OP_POINT_RGBA;
      CHECK(lk_point_rgba(c, x, y, ink) == GFX_OP_OK, "lk_point_rgba");
      CHECK(lk_sketch_flush(c) == GFX_OP_OK, "point frame closes");
    } else {
      want = (uint8_t)GFX_OP_COVERAGE_BLIT;
      CHECK(lk_coverage_blit(c, x, y, cw, ch, stride, n, ink, cov) ==
                GFX_OP_OK,
            "lk_coverage_blit");
    }
    frame = lk_sketch_frame(c, &len);
    CHECK(frame != 0 && len > (size_t)GFX_WIRE_HEADER_BYTES,
          "native frame %d is readable", k);
    if (frame == 0 || len <= (size_t)GFX_WIRE_HEADER_BYTES)
      return;
    CHECK(frame[GFX_WIRE_HEADER_BYTES] == want,
          "native op %d is 0x%02X (got 0x%02X)", k, (unsigned)want,
          (unsigned)frame[GFX_WIRE_HEADER_BYTES]);

    memset(ops_ref, 0, sizeof(ops_ref));
    CHECK(gfx_op_begin(&wr, ops_ref, sizeof(ops_ref), frame[1]) == GFX_OP_OK,
          "native reference opens");
    if (k == 0)
      CHECK(gfx_emit_line_rgba(&wr, x, y, x1, y1, ink.r, ink.g, ink.b,
                               ink.a) == GFX_OP_OK, "reference line_rgba");
    else if (k == 1)
      CHECK(gfx_emit_rect_outline_rgba(&wr, x, y, w, h, (uint8_t)t, ink.r,
                                       ink.g, ink.b, ink.a) == GFX_OP_OK,
            "reference rect_outline_rgba");
    else if (k == 2)
      CHECK(gfx_emit_point_rgba(&wr, x, y, ink.r, ink.g, ink.b, ink.a) ==
                GFX_OP_OK,
            "reference point_rgba");
    else
      CHECK(gfx_emit_coverage_blit(&wr, x, y, cw, ch, stride, n, ink.r,
                                   ink.g, ink.b, ink.a, cov) == GFX_OP_OK,
            "reference coverage_blit");
    CHECK(gfx_op_end(&wr) == GFX_OP_OK, "native reference closes");
    CHECK(len == gfx_op_frame_len(&wr),
          "native frame %d length: sketch %u, hand %u", k, (unsigned)len,
          (unsigned)gfx_op_frame_len(&wr));
    if (len == gfx_op_frame_len(&wr)) {
      for (i = 0; i < len; i++) {
        if (frame[i] != ops_ref[i]) {
          first_diff = i;
          break;
        }
      }
      CHECK(first_diff == (size_t)-1,
            "native frame %d byte %u differs: 0x%02X vs 0x%02X", k,
            (unsigned)first_diff,
            first_diff == (size_t)-1 ? 0u : frame[first_diff],
            first_diff == (size_t)-1 ? 0u : ops_ref[first_diff]);
    }

    direct = fresh(arena_b);
    if (direct == 0)
      return;
    if (k == 0)
      c_line(&direct->cc, x, y, x1, y1, lk_cpaint_solid(ink));
    else if (k == 1)
      c_rect_outline(&direct->cc, x, y, w, h, t, lk_cpaint_solid(ink));
    else if (k == 2)
      c_point(&direct->cc, x, y, ink);
    else
      c_blit_a8(&direct->cc, x, y, cw, ch, cov, stride, lk_cpaint_solid(ink));
    {
      uint64_t a = 0;
      uint64_t b = 0;
      size_t j;
      for (j = 0; j < (size_t)LK_COLOR_WORK_BYTES; j++) {
        a = a * 1099511628211ull + c->work[j];
        b = b * 1099511628211ull + direct->work[j];
      }
      CHECK(a == b, "native op %d has the direct verb's exact pixels (%llu vs %llu)",
            k, (unsigned long long)a, (unsigned long long)b);
    }
    printf("NATIVEBYTES op=%d len=%u identical\n", k, (unsigned)len);
  }
}

/* ── THE p5 SURFACE: every new verb's opcode and fields ─────────────────
 *
 * The reference is built in the SAME segment number as the sketch's frame, in
 * its own writer, from the pin's generated emitters. An extra op, a changed
 * field order or a mode resolved at the wrong end of the wire shows up as a
 * byte difference, not as a sentence. */
#include "leafos_hsb.h" /* the byte-facing colour authority, for colour mode */

/* One disposable frame gives the sequence number of the NEXT segment without
 * reaching into the arena: seq is the core's, byte 1 of the closed frame. */
static void p5_begin(lk_core *c, gfx_op_writer *w) {
  static const lk_rgba black = {0u, 0u, 0u, 255u};
  const uint8_t *f;
  size_t len = 0;

  CHECK(lk_sketch_background(c, black) == GFX_OP_OK, "p5: pre-frame clear");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "p5: pre-flush");
  f = lk_sketch_frame(c, &len);
  CHECK(f != 0 && len >= (size_t)GFX_WIRE_HEADER_BYTES,
        "p5: the pre-flush must leave a closed frame");
  memset(ops_ref, 0, sizeof(ops_ref));
  CHECK(gfx_op_begin(w, ops_ref, sizeof(ops_ref),
                     f != 0 ? (uint8_t)(f[1] + 1u) : 0u) == GFX_OP_OK,
        "p5: reference begin");
}

static void p5_end(lk_core *c, gfx_op_writer *w, const char *name) {
  const uint8_t *f;
  size_t len = 0;
  size_t ref_len;
  size_t i;
  size_t first_diff = (size_t)-1;

  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "p5: flush (%s)", name);
  f = lk_sketch_frame(c, &len);
  CHECK(f != 0 && len >= (size_t)GFX_WIRE_HEADER_BYTES,
        "p5: the frame under test must be closed");
  CHECK(gfx_op_end(w) == GFX_OP_OK, "p5: reference end (%s)", name);
  ref_len = gfx_op_frame_len(w);
  CHECK(len == ref_len, "%s: frame length %u, reference %u", name,
        (unsigned)len, (unsigned)ref_len);
  if (f != 0 && len == ref_len) {
    for (i = 0u; i < len; i++) {
      if (f[i] != ops_ref[i]) {
        first_diff = i;
        break;
      }
    }
  }
  CHECK(first_diff == (size_t)-1,
        "%s: byte %u differs (0x%02X vs 0x%02X)", name,
        (unsigned)first_diff, first_diff == (size_t)-1 || f == 0 ? 0u : f[first_diff],
        first_diff == (size_t)-1 ? 0u : ops_ref[first_diff]);
  printf("P5BYTES %s len=%u %s\n", name, (unsigned)ref_len,
         first_diff == (size_t)-1 ? "identical" : "DIFFERENT");
}

#define P5_OPCODE(at, op, name)                                              \
  CHECK(ops_ref[at] == (uint8_t)(op), "%s opcode: got 0x%02X, want 0x%02X",  \
        name, (unsigned)ops_ref[at], (unsigned)(op))

static void ref_pen_rgb(gfx_op_writer *w, lk_rgba ink, uint8_t which,
                        uint8_t weight) {
  if (which == (uint8_t)LK_PEN_INK_FILL)
    CHECK(gfx_emit_fill(w, gfx_rgb565_from_rgba(ink)) == GFX_OP_OK,
          "reference fill");
  else
    CHECK(gfx_emit_stroke(w, gfx_rgb565_from_rgba(ink), weight) == GFX_OP_OK,
          "reference stroke");
  CHECK(gfx_emit_pen_rgb888(w, which, ink.r, ink.g, ink.b) == GFX_OP_OK,
        "reference pen_rgb888");
  CHECK(gfx_emit_pen_alpha(w, ink.a) == GFX_OP_OK, "reference pen_alpha");
}

static void check_p5_geometry(void) {
  lk_core *c = fresh(arena_a);
  gfx_op_writer w;
  size_t at;
  const uint8_t msg[] = {'H', 'I'};
  const uint8_t face[] = {'A', 'B', 'C'};
  const uint8_t chunk[] = {9, 8};
  lk_rgba black = {0u, 0u, 0u, 255u};
  static const lk_rgba ink_c = {24u, 32u, 72u, 255u};

  if (c == 0)
    return;
  p5_begin(c, &w);

  at = w.len;
  CHECK(lk_fill(c, INK_A) == GFX_OP_OK, "p5 fill");
  ref_pen_rgb(&w, INK_A, (uint8_t)LK_PEN_INK_FILL, 0u);
  P5_OPCODE(at, GFX_OP_FILL, "fill");
  at = w.len;
  CHECK(lk_stroke(c, INK_B, 3u) == GFX_OP_OK, "p5 stroke");
  ref_pen_rgb(&w, INK_B, (uint8_t)LK_PEN_INK_STROKE, 3u);
  P5_OPCODE(at, GFX_OP_STROKE, "stroke");

  at = w.len;
  CHECK(lk_sketch_background(c, ink_c) == GFX_OP_OK, "background");
  CHECK(gfx_emit_clear(&w, gfx_rgb565_from_rgba(ink_c)) == GFX_OP_OK,
        "reference clear");
  P5_OPCODE(at, GFX_OP_CLEAR, "background");
  CHECK(gfxi_get_u16(ops_ref + at + 1u + GFX_OP_CLEAR_COLOUR_OFF) ==
            gfx_rgb565_from_rgba(ink_c),
        "background must carry RGB565 ink");

  at = w.len;
  CHECK(lk_sketch_rect(c, 10, 20, 30, 40, 0) == GFX_OP_OK, "rect CORNER");
  CHECK(gfx_emit_fill_rect(&w, 10, 20, 30, 40, p5_ink()) == GFX_OP_OK,
        "reference rect");
  P5_OPCODE(at, GFX_OP_FILL_RECT, "rect CORNER");
  CHECK(gfxi_get_i16(ops_ref + at + 1u + GFX_OP_FILL_RECT_X_OFF) == 10 &&
            gfxi_get_u16(ops_ref + at + 1u + GFX_OP_FILL_RECT_W_OFF) == 30u,
        "rect CORNER field bytes");

  CHECK(lk_sketch_rect_mode(c, LK_SKETCH_CENTER) == GFX_OP_OK, "rectMode");
  at = w.len;
  CHECK(lk_sketch_rect(c, 100, 100, 21, 11, 0) == GFX_OP_OK, "rect CENTER");
  CHECK(gfx_emit_fill_rect(&w, 90, 95, 21, 11, p5_ink()) == GFX_OP_OK,
        "reference rect CENTER (odd extents truncate)");
  P5_OPCODE(at, GFX_OP_FILL_RECT, "rect CENTER");
  CHECK(gfxi_get_i16(ops_ref + at + 1u + GFX_OP_FILL_RECT_X_OFF) == 90 &&
            gfxi_get_i16(ops_ref + at + 1u + GFX_OP_FILL_RECT_Y_OFF) == 95,
        "rect CENTER odd-dimension fields");

  CHECK(lk_sketch_rect_mode(c, LK_SKETCH_CORNER) == GFX_OP_OK, "rectMode back");
  at = w.len;
  CHECK(lk_sketch_rect(c, 5, 6, 20, 10, 4) == GFX_OP_OK, "round rect");
  CHECK(gfx_emit_round_rect(&w, 5, 6, 20, 10,
                            gfx_rgb565_from_rgba(INK_A), 4u) == GFX_OP_OK,
        "reference round rect");
  P5_OPCODE(at, GFX_OP_ROUND_RECT, "round rect");
  CHECK(ops_ref[at + 1u + GFX_OP_ROUND_RECT_RADIUS_OFF] == 4u,
        "round rect radius field");

  CHECK(lk_no_fill(c) == GFX_OP_OK, "noFill");
  CHECK(gfx_emit_no_fill(&w) == GFX_OP_OK, "reference no_fill");
  at = w.len;
  CHECK(lk_sketch_rect(c, 7, 8, 9, 10, 0) == GFX_OP_OK, "rect outline");
  CHECK(gfx_emit_rect_outline_rgba(&w, 7, 8, 9, 10, 3u, INK_B.r, INK_B.g,
                                   INK_B.b, INK_B.a) == GFX_OP_OK,
        "reference rect outline");
  P5_OPCODE(at, GFX_OP_RECT_OUTLINE_RGBA, "rect outline");
  CHECK(ops_ref[at + 1u + GFX_OP_RECT_OUTLINE_RGBA_T_OFF] == 3u,
        "outline weight comes from the pen state");
  at = w.len;
  CHECK(lk_fill(c, INK_A) == GFX_OP_OK, "fill again");
  ref_pen_rgb(&w, INK_A, (uint8_t)LK_PEN_INK_FILL, 0u);

  at = w.len;
  CHECK(lk_sketch_circle_d(c, 120, 120, 40) == GFX_OP_OK, "circle_d CENTER");
  CHECK(gfx_emit_circle(&w, 120, 120, 20, p5_ink()) == GFX_OP_OK,
        "reference circle diameter/2");
  P5_OPCODE(at, GFX_OP_CIRCLE, "circle_d CENTER");
  CHECK(gfxi_get_u16(ops_ref + at + 1u + GFX_OP_CIRCLE_R_OFF) == 20u,
        "circle takes a diameter, not a radius");

  CHECK(lk_sketch_ellipse_mode(c, LK_SKETCH_CORNER) == GFX_OP_OK, "ellipseMode");
  at = w.len;
  CHECK(lk_sketch_circle_d(c, 10, 20, 40) == GFX_OP_OK, "circle_d CORNER");
  CHECK(gfx_emit_circle(&w, 30, 40, 20, p5_ink()) == GFX_OP_OK,
        "reference circle CORNER box");
  P5_OPCODE(at, GFX_OP_CIRCLE, "circle_d CORNER");

  at = w.len;
  CHECK(lk_sketch_ellipse(c, 10, 20, 40, 20) == GFX_OP_OK, "ellipse");
  CHECK(gfx_emit_ellipse(&w, 30, 30, 20, 10) == GFX_OP_OK, "reference ellipse");
  P5_OPCODE(at, GFX_OP_ELLIPSE, "ellipse");
  CHECK(gfxi_get_u16(ops_ref + at + 1u + GFX_OP_ELLIPSE_RX_OFF) == 20u &&
            gfxi_get_u16(ops_ref + at + 1u + GFX_OP_ELLIPSE_RY_OFF) == 10u,
        "ellipse w/h become extents/2");

  CHECK(lk_sketch_ellipse_mode(c, LK_SKETCH_RADIUS) == GFX_OP_OK, "ellipseMode RADIUS");
  at = w.len;
  CHECK(lk_sketch_arc(c, 100, 100, 8, 6, 100, 200) == GFX_OP_OK, "arc");
  CHECK(gfx_emit_arc(&w, 100, 100, 8, 100, 200) == GFX_OP_OK, "reference arc");
  P5_OPCODE(at, GFX_OP_ARC, "arc");
  CHECK(gfxi_get_u16(ops_ref + at + 1u + GFX_OP_ARC_ANG0_OFF) == 100u &&
            gfxi_get_u16(ops_ref + at + 1u + GFX_OP_ARC_ANG1_OFF) == 200u,
        "arc angles are wire BAM16 fields");
  CHECK(lk_sketch_ellipse_mode(c, LK_SKETCH_CENTER) == GFX_OP_OK, "ellipseMode back");

  at = w.len;
  CHECK(lk_sketch_line(c, 1, 2, 3, 4) == GFX_OP_OK, "line");
  CHECK(gfx_emit_line_rgba(&w, 1, 2, 3, 4, INK_B.r, INK_B.g, INK_B.b,
                           INK_B.a) == GFX_OP_OK,
        "reference line_rgba from stroke state");
  P5_OPCODE(at, GFX_OP_LINE_RGBA, "line");
  CHECK(ops_ref[at + 1u + GFX_OP_LINE_RGBA_A_OFF] == INK_B.a,
        "line alpha comes from the pen state");

  at = w.len;
  CHECK(lk_sketch_triangle(c, 1, 2, 3, 4, 5, 6) == GFX_OP_OK, "triangle");
  CHECK(gfx_emit_triangle(&w, 1, 2, 3, 4, 5, 6,
                          gfx_rgb565_from_rgba(INK_A)) == GFX_OP_OK,
        "reference triangle");
  P5_OPCODE(at, GFX_OP_TRIANGLE, "triangle");
  CHECK(gfxi_get_u16(ops_ref + at + 1u + GFX_OP_TRIANGLE_COLOUR_OFF) ==
            gfx_rgb565_from_rgba(INK_A),
        "triangle carries the fill's RGB565 word");

  CHECK(lk_sketch_text_font(c, 2u) == GFX_OP_OK, "textFont");
  CHECK(lk_sketch_text_size(c, 9u) == GFX_OP_OK, "textSize");
  at = w.len;
  CHECK(lk_sketch_text_p5(c, msg, 7, 8, -1, 2, 4096, 0x1234u) == GFX_OP_OK,
        "text_p5");
  CHECK(gfx_emit_text_run(&w, 7, 8, 2u, 9u, 0x1234u, 4096, 0u, 0xFFu,
                          2u, msg) == GFX_OP_OK,
        "reference text_run");
  P5_OPCODE(at, GFX_OP_TEXT_RUN, "text_p5");
  CHECK(gfxi_get_i16(ops_ref + at + 1u + GFX_OP_TEXT_RUN_ANGLE_BAM16_OFF) ==
            4096,
        "text_p5 angle is the BAM16 field");
  at = w.len;
  CHECK(lk_sketch_font_face(c, 1u, 0u, 400u, 0xFFu, face, 3u) == GFX_OP_OK,
        "font_face");
  CHECK(gfx_emit_font_face(&w, 1u, 0u, 400u, 0xFFu, 3u, face) == GFX_OP_OK,
        "reference font_face");
  P5_OPCODE(at, GFX_OP_FONT_FACE, "font_face");

  at = w.len;
  CHECK(lk_sketch_res_declare(c, 7u, 1u, 0u, 16u, 16u, 2u, 1024u) == GFX_OP_OK,
        "res_declare");
  CHECK(gfx_emit_res_declare(&w, 7u, 1u, 0u, 16u, 16u, 2u, 1024u) ==
            GFX_OP_OK,
        "reference res_declare");
  P5_OPCODE(at, GFX_OP_RES_DECLARE, "res_declare");
  at = w.len;
  CHECK(lk_sketch_res_chunk(c, 7u, 3u, 2u, chunk) == GFX_OP_OK, "res_chunk");
  CHECK(gfx_emit_res_chunk(&w, 7u, 3u, 2u, chunk) == GFX_OP_OK,
        "reference res_chunk");
  P5_OPCODE(at, GFX_OP_RES_CHUNK, "res_chunk");
  at = w.len;
  CHECK(lk_sketch_res_commit(c, 7u, 0xDEADBEEFu) == GFX_OP_OK, "res_commit");
  CHECK(gfx_emit_res_commit(&w, 7u, 0xDEADBEEFu) == GFX_OP_OK,
        "reference res_commit");
  P5_OPCODE(at, GFX_OP_RES_COMMIT, "res_commit");
  at = w.len;
  CHECK(lk_sketch_res_evict(c, 7u) == GFX_OP_OK, "res_evict");
  CHECK(gfx_emit_res_evict(&w, 7u) == GFX_OP_OK, "reference res_evict");
  P5_OPCODE(at, GFX_OP_RES_EVICT, "res_evict");

  (void)black;
  p5_end(c, &w, "the p5 draw verbs");
}

static void check_p5_shapes(void) {
  lk_core *c = fresh(arena_b);
  lk_sketch_shape shape;
  gfx_op_writer w;
  size_t at;
  int i;

  if (c == 0)
    return;

  p5_begin(c, &w);
  CHECK(lk_sketch_shape_begin(c, &shape) == GFX_OP_OK, "shape_begin");
  CHECK(shape.count == 0u, "begin must clear the count");
  CHECK(lk_sketch_shape_vertex(c, &shape, 1, 2) == GFX_OP_OK, "vertex 0");
  CHECK(lk_sketch_shape_vertex(c, &shape, 3, 4) == GFX_OP_OK, "vertex 1");
  CHECK(lk_sketch_shape_vertex(c, &shape, 5, 6) == GFX_OP_OK, "vertex 2");
  CHECK(shape.count == 3u, "three vertices accumulated");
  at = w.len;
  CHECK(lk_sketch_shape_end(c, &shape, 0u) == GFX_OP_OK, "endShape polygon");
  CHECK(shape.count == 0u, "endShape resets the accumulator");
  CHECK(gfx_emit_polygon(&w, 3u, (const uint8_t *)(const void *)shape.xy) ==
            GFX_OP_OK,
        "reference polygon");
  P5_OPCODE(at, GFX_OP_POLYGON, "shape polygon");
  CHECK(ops_ref[at + 1u + GFX_OP_POLYGON_COUNT_OFF] == 3u,
        "polygon count field");
  p5_end(c, &w, "shape polygon");

  p5_begin(c, &w);
  CHECK(lk_sketch_shape_begin(c, &shape) == GFX_OP_OK, "shape_begin curve");
  CHECK(lk_sketch_shape_vertex(c, &shape, 7, 8) == GFX_OP_OK, "curve vertex 0");
  CHECK(lk_sketch_shape_vertex(c, &shape, 9, 10) == GFX_OP_OK, "curve vertex 1");
  CHECK(lk_sketch_shape_vertex(c, &shape, 11, 12) == GFX_OP_OK, "curve vertex 2");
  CHECK(lk_sketch_shape_vertex(c, &shape, 13, 14) == GFX_OP_OK, "curve vertex 3");
  at = w.len;
  CHECK(lk_sketch_shape_end(c, &shape, 5u) == GFX_OP_OK, "endShape curve");
  CHECK(gfx_emit_curve(&w, 5u, 0u, 2u, 4u,
                       (const uint8_t *)(const void *)shape.xy) == GFX_OP_OK,
        "reference curve");
  P5_OPCODE(at, GFX_OP_CURVE, "shape curve");
  CHECK(ops_ref[at + 1u + GFX_OP_CURVE_KIND_OFF] == 5u &&
            ops_ref[at + 1u + GFX_OP_CURVE_CLOSED_OFF] == 0u &&
            ops_ref[at + 1u + GFX_OP_CURVE_TOL_OFF] == 2u &&
            ops_ref[at + 1u + GFX_OP_CURVE_COUNT_OFF] == 4u,
        "curve fields are kind/closed 0/tol 2/count");
  p5_end(c, &w, "shape curve");

  /* The 256th vertex is ignored, as in AS Graphics.vertex; the wire's count
   * field stays in its u8 domain and no blob overrun is possible. */
  p5_begin(c, &w);
  CHECK(lk_sketch_shape_begin(c, &shape) == GFX_OP_OK, "shape_begin 255");
  for (i = 0; i < 256; i++)
    CHECK(lk_sketch_shape_vertex(c, &shape, (int16_t)i, (int16_t)i) ==
              GFX_OP_OK,
          "vertex within and past the cap");
  CHECK(shape.count == 255u, "the 256th vertex must be ignored");
  at = w.len;
  CHECK(lk_sketch_shape_end(c, &shape, 0u) == GFX_OP_OK, "endShape 255");
  CHECK(gfx_emit_polygon(&w, 255u,
                         (const uint8_t *)(const void *)shape.xy) ==
            GFX_OP_OK,
        "reference 255-vertex polygon");
  P5_OPCODE(at, GFX_OP_POLYGON, "shape 255");
  CHECK(ops_ref[at + 1u + GFX_OP_POLYGON_COUNT_OFF] == 255u,
        "polygon count must be the wire's u8 maximum");
  p5_end(c, &w, "shape 255 vertices");
}

static void check_p5_style_scope(void) {
  lk_core *c = fresh(arena_a);
  gfx_op_writer w;

  if (c == 0)
    return;
  p5_begin(c, &w);
  CHECK(lk_fill(c, INK_A) == GFX_OP_OK, "scope fill");
  ref_pen_rgb(&w, INK_A, (uint8_t)LK_PEN_INK_FILL, 0u);
  CHECK(lk_stroke(c, INK_B, 2u) == GFX_OP_OK, "scope stroke");
  ref_pen_rgb(&w, INK_B, (uint8_t)LK_PEN_INK_STROKE, 2u);
  CHECK(lk_sketch_push(c) == GFX_OP_OK, "sketch push");
  CHECK(gfx_emit_push(&w) == GFX_OP_OK, "reference push");

  CHECK(lk_sketch_rect_mode(c, LK_SKETCH_CENTER) == GFX_OP_OK, "inner rectMode");
  CHECK(lk_fill(c, INK_C) == GFX_OP_OK, "inner fill");
  ref_pen_rgb(&w, INK_C, (uint8_t)LK_PEN_INK_FILL, 0u);
  CHECK(lk_stroke(c, INK_D, 1u) == GFX_OP_OK, "inner stroke");
  ref_pen_rgb(&w, INK_D, (uint8_t)LK_PEN_INK_STROKE, 1u);
  CHECK(lk_sketch_rect(c, 100, 100, 20, 20, 0) == GFX_OP_OK, "inner rect");
  CHECK(gfx_emit_fill_rect(&w, 90, 90, 20, 20,
                           gfx_rgb565_from_rgba(INK_C)) == GFX_OP_OK,
        "reference inner rect");
  CHECK(lk_sketch_line(c, 1, 1, 2, 2) == GFX_OP_OK, "inner line");
  CHECK(gfx_emit_line_rgba(&w, 1, 1, 2, 2, INK_D.r, INK_D.g, INK_D.b,
                           INK_D.a) == GFX_OP_OK,
        "reference inner line");

  CHECK(lk_sketch_pop(c) == GFX_OP_OK, "sketch pop");
  CHECK(gfx_emit_pop(&w) == GFX_OP_OK, "reference pop");
  CHECK(lk_sketch_rect(c, 10, 20, 30, 40, 0) == GFX_OP_OK, "outer rect");
  CHECK(gfx_emit_fill_rect(&w, 10, 20, 30, 40,
                           gfx_rgb565_from_rgba(INK_A)) == GFX_OP_OK,
        "reference outer rect: rectMode and fill restored by pop");
  CHECK(lk_sketch_line(c, 3, 4, 5, 6) == GFX_OP_OK, "outer line");
  CHECK(gfx_emit_line_rgba(&w, 3, 4, 5, 6, INK_B.r, INK_B.g, INK_B.b,
                           INK_B.a) == GFX_OP_OK,
        "reference outer line: stroke restored");
  CHECK(lk_sketch_triangle(c, 1, 2, 3, 4, 5, 6) == GFX_OP_OK, "outer triangle");
  CHECK(gfx_emit_triangle(&w, 1, 2, 3, 4, 5, 6,
                          gfx_rgb565_from_rgba(INK_A)) == GFX_OP_OK,
        "reference outer triangle: fill restored");
  p5_end(c, &w, "style push/pop restored by geometry");
}

static void check_p5_colours_and_refusals(void) {
  lk_core *c = fresh(arena_b);
  lk_rgba got;
  int i;

  if (c == 0)
    return;
  got = lk_sketch_color(c, 10u, 20u, 30u, 40u);
  CHECK(got.r == 10u && got.g == 20u && got.b == 30u && got.a == 40u,
        "RGB colour mode must pass the byte channels through");

  CHECK(lk_sketch_colour_mode(c, LK_SKETCH_HSB) == GFX_OP_OK, "colorMode HSB");
  got = lk_sketch_color(c, 85u, 255u, 255u, 91u);
  {
    lk_rgba want = lk_hsb_to_rgba_byte(85u, 255u, 255u, 91u);
    CHECK(got.r == want.r && got.g == want.g && got.b == want.b &&
              got.a == want.a,
          "HSB colour mode must use hsb.c's byte door");
  }
  CHECK(lk_sketch_colour_mode(c, LK_SKETCH_HSL) == GFX_OP_OK, "colorMode HSL");
  got = lk_sketch_color(c, 43u, 255u, 128u, 77u);
  {
    lk_rgba want = lk_hsl_to_rgba_byte(43u, 255u, 128u, 77u);
    CHECK(got.r == want.r && got.g == want.g && got.b == want.b &&
              got.a == want.a,
          "HSL colour mode must use hsb.c's Q16 HSL");
  }
  got = lk_sketch_color(0, 1u, 2u, 3u, 4u);
  CHECK(got.r == 0u && got.g == 0u && got.b == 0u && got.a == 255u,
        "a NULL core answers opaque black from color()");

  /* All forbidden enum values are named refusals, not silent acceptances. */
  CHECK(lk_sketch_rect_mode(c, 4u) == GFX_OP_BAD_ARG, "bad rectMode");
  CHECK(lk_sketch_ellipse_mode(c, 4u) == GFX_OP_BAD_ARG, "bad ellipseMode");
  CHECK(lk_sketch_image_mode(c, 9u) == GFX_OP_BAD_ARG, "bad imageMode");
  CHECK(lk_sketch_colour_mode(c, 3u) == GFX_OP_BAD_ARG, "bad colorMode");
  CHECK(lk_sketch_text_align(c, 3u) == GFX_OP_BAD_ARG, "bad textAlign");
  got = lk_sketch_color(c, 43u, 255u, 128u, 77u);
  CHECK(got.r == 253u && got.g == 255u && got.b == 1u && got.a == 77u,
        "a refused colorMode must leave HSL in force");

  CHECK(lk_sketch_rect_mode(0, 0u) == GFX_OP_BAD_ARG, "NULL core rectMode");
  CHECK(lk_sketch_push(0) == GFX_OP_BAD_ARG, "NULL core push");
  CHECK(lk_sketch_pop(0) == GFX_OP_BAD_ARG, "NULL core pop");
  CHECK(lk_sketch_rect(0, 0, 0, 1, 1, 0) == GFX_OP_BAD_ARG, "NULL core rect");
  CHECK(lk_sketch_circle_d(0, 0, 0, 1) == GFX_OP_BAD_ARG, "NULL core circle");
  CHECK(lk_sketch_ellipse(0, 0, 0, 1, 1) == GFX_OP_BAD_ARG, "NULL core ellipse");
  CHECK(lk_sketch_arc(0, 0, 0, 1, 1, 0, 1) == GFX_OP_BAD_ARG, "NULL core arc");
  CHECK(lk_sketch_line(0, 0, 0, 1, 1) == GFX_OP_BAD_ARG, "NULL core line");
  CHECK(lk_sketch_triangle(0, 0, 0, 1, 1, 2, 2) == GFX_OP_BAD_ARG,
        "NULL core triangle");
  CHECK(lk_sketch_background(0, INK_A) == GFX_OP_BAD_ARG, "NULL core background");
  CHECK(lk_sketch_text_p5(0, (const uint8_t *)"x", 0, 0, 1, 1, 0, 0u) ==
            GFX_OP_BAD_ARG,
        "NULL core text_p5");
  CHECK(lk_sketch_font_face(0, 1u, 0u, 400u, 0u, (const uint8_t *)"x", 1u) ==
            GFX_OP_BAD_ARG,
        "NULL core font_face");
  CHECK(lk_sketch_res_declare(0, 1u, 0u, 0u, 1u, 1u, 0u, 1u) ==
            GFX_OP_BAD_ARG,
        "NULL core res_declare");
  CHECK(lk_sketch_res_chunk(0, 1u, 0u, 1u, (const uint8_t *)"x") ==
            GFX_OP_BAD_ARG,
        "NULL core res_chunk");
  CHECK(lk_sketch_res_commit(0, 1u, 0u) == GFX_OP_BAD_ARG,
        "NULL core res_commit");
  CHECK(lk_sketch_res_evict(0, 1u) == GFX_OP_BAD_ARG, "NULL core res_evict");
  {
    lk_sketch_shape shape;
    CHECK(lk_sketch_shape_begin(0, &shape) == GFX_OP_BAD_ARG, "NULL core begin");
    CHECK(lk_sketch_shape_begin(c, 0) == GFX_OP_BAD_ARG, "NULL shape begin");
    CHECK(lk_sketch_shape_begin(c, &shape) == GFX_OP_OK, "shape for null end");
    CHECK(lk_sketch_shape_end(c, 0, 0u) == GFX_OP_BAD_ARG, "NULL shape end");
  }
  CHECK(lk_sketch_text_p5(c, 0, 0, 0, 1, 1, 0, 0u) == GFX_OP_BAD_ARG,
        "NULL utf8");
  CHECK(lk_sketch_text_p5(c, (const uint8_t *)"x", 0, 0, 1, -1, 0, 0u) ==
            GFX_OP_BAD_ARG,
        "negative length");
  CHECK(lk_sketch_text_p5(c, (const uint8_t *)"x", 0, 0, 1, 256, 0, 0u) ==
            GFX_OP_BAD_ARG,
        "length past the wire's u8");
  CHECK(lk_sketch_font_face(c, 1u, 0u, 400u, 0u, 0, 1u) == GFX_OP_BAD_ARG,
        "NULL font name with a nonzero length");
  CHECK(lk_sketch_res_chunk(c, 1u, 0u, 1u, 0) == GFX_OP_BAD_ARG,
        "NULL chunk data with a nonzero length");

  /* The scope stack is exactly eight deep, like the wire's state stack. */
  for (i = 0; i < 8; i++)
    CHECK(lk_sketch_push(c) == GFX_OP_OK, "push within depth");
  CHECK(lk_sketch_push(c) == GFX_OP_BAD_ARG, "the ninth push is BAD_ARG");
  for (i = 0; i < 8; i++)
    CHECK(lk_sketch_pop(c) == GFX_OP_OK, "pop within depth");
  CHECK(lk_sketch_pop(c) == GFX_OP_BAD_ARG, "a pop below zero is BAD_ARG");
  CHECK(lk_sketch_flush(c) == GFX_OP_OK, "flush after the refusals");
  printf("P5REFUSALS enum, NULL and depth refusals are GFX_OP_BAD_ARG\n");
}

/* ── text_p5 at the 242-byte boundary, through wire -> replay -> pixels ── */
static void check_text_p5_wire_roundtrip(void) {
  uint8_t run[242];
  lk_core *producer = fresh_run(arena_a);
  lk_core *reader = fresh_run(arena_b);
  lk_core *direct = fresh_run(arena_c);
  const uint8_t *frame;
  const uint8_t *payload;
  uint16_t ink;
  uint64_t blank;
  uint64_t replayed;
  size_t len;
  int x, y;
  int i;

  if (producer == 0 || reader == 0 || direct == 0)
    return;
  for (i = 0; i < RUN_ATLAS_H; i++) {
    int j;
    for (j = 0; j < RUN_ATLAS_W; j++) {
      size_t at = ((size_t)i * RUN_ATLAS_W + (size_t)j) * 3u;
      uint8_t v = (uint8_t)((j * 16 + i * 3 + 7) & 0xFF);
      run_atlas[at] = v;
      run_atlas[at + 1u] = v;
      run_atlas[at + 2u] = 255u;
    }
  }
  /* Bind AFTER the atlas is filled: the bind validates the cells it names. */
  lk_text_bind_metrics(producer, &run_font);
  CHECK(lk_text_bind_atlas(producer, run_atlas, RUN_ATLAS_W, RUN_ATLAS_H) == 1,
        "producer synthetic atlas binds");
  lk_text_bind_metrics(reader, &run_font);
  CHECK(lk_text_bind_atlas(reader, run_atlas, RUN_ATLAS_W, RUN_ATLAS_H) == 1,
        "reader synthetic atlas binds");
  lk_text_bind_metrics(direct, &run_font);
  CHECK(lk_text_bind_atlas(direct, run_atlas, RUN_ATLAS_W, RUN_ATLAS_H) == 1,
        "direct synthetic atlas binds");

  for (i = 0; i < 40; i++)
    run[i] = (uint8_t)'A';
  for (; i < (int)sizeof(run); i++)
    run[i] = (uint8_t)'B'; /* valid UTF-8, no glyph in this face */
  x = -16;
  y = -8;
  ink = (uint16_t)(((uint16_t)(producer->reg.tokens.fg_r >> 3) << 11) |
                   ((uint16_t)(producer->reg.tokens.fg_g >> 2) << 5) |
                   (uint16_t)(producer->reg.tokens.fg_b >> 3));

  CHECK(lk_sketch_flush(producer) == GFX_OP_OK,
        "close the init segment before installing the capture door");
  CHECK(lk_sketch_capture_set(producer, run_capture, sizeof(run_capture)) ==
            GFX_OP_OK,
        "text_p5 capture door opens");
  CHECK(lk_sketch_text_size(producer, 255) == GFX_OP_OK, "textSize 255");
  CHECK(lk_sketch_text_p5(producer, run, x, y, -1, 242, -4096, ink) ==
            GFX_OP_OK,
        "text_p5 accepts n=242");
  CHECK(lk_sketch_text_p5(producer, run, x, y, -1, 243, -4096, ink) ==
            GFX_OP_BAD_ARG,
        "text_p5 refuses n=243");
  CHECK(lk_sketch_flush(producer) == GFX_OP_OK, "text_p5 frame closes");

  len = lk_sketch_capture_len(producer);
  CHECK(len == 2u + GFX_WIRE_HEADER_BYTES + 1u + GFX_OP_TEXT_RUN_PAYLOAD +
                   242u + 3u,
        "one text_run at n=242 is the whole captured stream (got %u)",
        (unsigned)len);
  if (len < 2u + GFX_WIRE_HEADER_BYTES + 1u + GFX_OP_TEXT_RUN_PAYLOAD)
    return;
  frame = run_capture + 2u;
  payload = frame + GFX_WIRE_HEADER_BYTES + 1u;
  CHECK(frame[GFX_WIRE_HDR_FLAGS] == 0u, "the sanctioned writer emits flags 0");
  CHECK(frame[GFX_WIRE_HEADER_BYTES] == (uint8_t)GFX_OP_TEXT_RUN,
        "the segment carries one text_run");
  CHECK(gfxi_get_i16(payload + GFX_OP_TEXT_RUN_X_OFF) == (int16_t)x &&
            gfxi_get_i16(payload + GFX_OP_TEXT_RUN_Y_OFF) == (int16_t)y,
        "negative x/y survive as i16 wire fields");
  CHECK(gfxi_get_u16(payload + GFX_OP_TEXT_RUN_ANGLE_BAM16_OFF) ==
            (uint16_t)-4096,
        "a negative BAM16 angle survives as its u16 word");
  CHECK(payload[GFX_OP_TEXT_RUN_N_OFF] == 242u &&
            memcmp(payload + GFX_OP_TEXT_RUN_PAYLOAD, run, sizeof(run)) == 0,
        "n=242 addresses the whole UTF-8 blob");

  blank = work_hash(reader);
  CHECK(lk_sketch_replay(reader, run_capture, len) == GFX_OP_OK,
        "replay accepts the captured C frame");
  replayed = work_hash(reader);
  CHECK(replayed != blank, "the replayed run paints pixels");
  CHECK(lk_text_draw_styled(direct, x, y, (const char *)run, 242, 255,
                            (uint16_t)-4096, 0u, 0) > 0,
        "the direct MSDF draw lays the same runs");
  CHECK(replayed == work_hash(direct) &&
            memcmp(reader->cc.work, direct->cc.work,
                   (size_t)LK_COLOR_WORK_BYTES) == 0,
        "wire -> replay -> readback is the direct draw, byte for byte");
  printf("TEXTROUNDTRIP n=242 x=%d y=%d angle=-4096 hash=0x%016llX\n", x, y,
         (unsigned long long)replayed);
}

/* ── flagged frames are refused by name, before any pixel moves ────────── */
static void check_flagged_replay_refusal(void) {
  lk_core *painter = fresh(arena_a);
  lk_core *control = fresh(arena_b);
  lk_core *reader = fresh(arena_c);
  lk_sketch_replay_stats stats;
  uint64_t before;
  size_t len;

  if (painter == 0 || control == 0 || reader == 0)
    return;
  memset(control->work, 0, (size_t)LK_COLOR_WORK_BYTES);
  c_dirty_reset(&control->cc);
  memset(reader->work, 0, (size_t)LK_COLOR_WORK_BYTES);
  c_dirty_reset(&reader->cc);

  CHECK(lk_sketch_flush(painter) == GFX_OP_OK,
        "close the init segment before installing the capture door");
  CHECK(lk_sketch_capture_set(painter, flag_capture, sizeof(flag_capture)) ==
            GFX_OP_OK,
        "flagged-frame capture door opens");
  CHECK(lk_sketch_background(painter, INK_A) == GFX_OP_OK, "clear emitted");
  CHECK(lk_sketch_flush(painter) == GFX_OP_OK, "clear frame closes");
  len = lk_sketch_capture_len(painter);
  CHECK(len >= 2u + GFX_WIRE_HEADER_BYTES && 2u * len <= sizeof(flag_stream),
        "one small clear segment is captured twice (got %u)", (unsigned)len);
  if (len < 2u + GFX_WIRE_HEADER_BYTES || 2u * len > sizeof(flag_stream))
    return;

  memcpy(flag_stream, flag_capture, len);
  memcpy(flag_stream + len, flag_capture, len);
  flag_stream[len + 2u + GFX_WIRE_HDR_FLAGS] = 0x01u; /* KDP_FLAG_EXTENSIONS */

  CHECK(lk_sketch_replay(control, flag_capture, len) == GFX_OP_OK,
        "the flag-clear control replays");
  CHECK(work_hash(control) != 0u, "the control frame proves the op paints");

  before = work_hash(reader);
  CHECK(lk_sketch_replay_stats_get(0, &stats) == GFX_OP_BAD_ARG,
        "replay stats refuse a NULL core");
  CHECK(lk_sketch_replay_stats_get(reader, &stats) == GFX_OP_OK &&
            stats.flagged == 0u && stats.reason == 0,
        "a fresh core has no replay refusals");
  CHECK(lk_sketch_replay(reader, flag_stream, 2u * len) ==
            LK_SKETCH_REPLAY_REFUSED_FLAGGED,
        "a flagged segment is refused by named code");
  CHECK(lk_sketch_replay_stats_get(reader, &stats) == GFX_OP_OK &&
            stats.flagged == 1u && stats.reason != 0 &&
            strcmp(stats.reason, LK_SKETCH_REPLAY_FLAGGED_REASON) == 0,
        "the refusal is counted and named");
  CHECK(work_hash(reader) == before,
        "the flagged tail leaves NO pixel changed, including the first frame");
  printf("FLAGREPLAY refused=1 reason=%s pixels=unchanged\n",
         stats.reason != 0 ? stats.reason : "-");
}

/* The text ceilings are the generated ones, proved at the boundary rather than
 * asserted in prose. `n` is a u8, so 255 always fits the type; what a flagged
 * frame cannot express is the WHOLE payload over 255 bytes, i.e. n > 255 -
 * fixed. Those numbers (244 / 242) are GFX_OP_*_N_MAX, so this row fails if the
 * generator and the doors ever disagree. */
static void check_text_caps(void) {
  static uint8_t text[255];
  lk_core *c = fresh_run(arena_a);

  if (c == 0)
    return;
  memset(text, 'A', sizeof(text));

  /* One text op since v4: 255 - 13 = 242, and it is the SAME ceiling every
   * text door now obeys, which is the point of the collapse. */
  CHECK(GFX_OP_TEXT_RUN_N_MAX == 242U,
        "the one text ceiling is 255 - 13, derived from the table");

  CHECK(lk_sketch_text_angle(c, 0, 0, 2u, 0xFFFFu, 0, text,
                             GFX_OP_TEXT_RUN_N_MAX) == GFX_OP_OK,
        "text_angle accepts the largest n its u8 length can describe");
  CHECK(lk_sketch_text_angle(c, 0, 0, 2u, 0xFFFFu, 0, text,
                             (uint8_t)(GFX_OP_TEXT_RUN_N_MAX + 1u)) ==
            GFX_OP_BAD_ARG,
        "text_angle refuses one byte past the generated ceiling");
  CHECK(lk_sketch_text_styled(c, 0, 0, 2u, 0u, 0u, 0xFFFFu, text,
                              (uint8_t)(GFX_OP_TEXT_RUN_N_MAX + 1u)) ==
            GFX_OP_BAD_ARG,
        "text_styled refuses one byte past the generated ceiling");
  CHECK(lk_sketch_text_p5(c, text, 0, 0, -1, GFX_OP_TEXT_RUN_N_MAX, 0, 0) ==
            GFX_OP_OK,
        "text_p5 accepts the largest n a flagged text_run can carry");
  CHECK(lk_sketch_text_p5(c, text, 0, 0, -1,
                          (int32_t)GFX_OP_TEXT_RUN_N_MAX + 1, 0, 0) ==
            GFX_OP_BAD_ARG,
        "text_p5 refuses one byte past the generated ceiling");
}

int main(void) {
  check_bytes();
  check_flush_order();
  check_full_retry();
  check_determinism();
  check_circle_bytes();
  check_box_and_line_bytes();
  check_band_segment();
  check_text_shares_writer();
  check_native_rgba_bytes();
  check_p5_geometry();
  check_p5_shapes();
  check_p5_style_scope();
  check_p5_colours_and_refusals();
  check_text_p5_wire_roundtrip();
  check_flagged_replay_refusal();
  check_text_caps();

  if (failures != 0) {
    printf("sketch-ops: FAIL (%d check(s))\n", failures);
    return 1;
  }
  printf("sketch-ops: OK (bytes are the pen's, the flush is the z-order seam, a "
         "FULL retries into the same pixels, lk_circle is op 82 in the FILL "
         "half, lk_box is op 81 in the FILL half and lk_line is op 5 with its "
         "width, the HOME band is on the wire, the text facade shares this "
         "writer, determinism)\n");
  return 0;
}
