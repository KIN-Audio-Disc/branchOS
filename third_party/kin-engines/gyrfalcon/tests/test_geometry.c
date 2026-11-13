/* test_geometry.c — gate `geometry-conventions`.
 *
 * Claims gated here, quoted from the authority:
 *
 *  1. docs/DISPLAY.md §8.1 — "`c_disc` includes a pixel at integer offset
 *     (dx, dy) iff dx² + dy² ≤ r² — no half-pixel term. Measured coverage for
 *     r = 0..8 is 1, 5, 13, 29, 49, 81, 113, 149, 197 pixels."
 *     gyrfalcon/include/gyrfalcon_color.h repeats it as the lattice authority.
 *
 *  2. docs/DISPLAY.md §8.1 — "Measured thickness-1 ring pixels versus ideal
 *     circumference at r = 3, 8, 62 are 20/18.8, 48/50.3, 397/389.6 (ratio
 *     0.95–1.06: an 8-connected circle)." Those numbers are DISTINCT painted
 *     pixels, i.e. the ink set, not c->touched_pixels (which counts radial
 *     samples, and several samples may land on one pixel).
 *
 *  3. docs/DISPLAY.md §8.1 — "because the ring samples the ideal circle while
 *     the disc fills the lattice ball, `c_ring(r, t=1)` sits just outside
 *     `c_disc(r)` at r ≤ 2 (5 vs 8 px at r = 1, 13 vs 16 at r = 2) and inside
 *     it from r ≥ 3 (29 vs 20 at r = 3)."
 *
 *  4. docs/DISPLAY.md §8.1 — "The aperture clips the outermost rim ... a ring
 *     drawn at r = 120 loses roughly half its samples (measured: 380 of an
 *     ideal ~754 survive). A full rim must be drawn at r ≤ 119."
 *     gyrfalcon_color.h: "the outermost sample of a radius-r ring therefore
 *     lies on, or at most one pixel outside, the c_disc(r) rim".
 *
 *  5. gyrfalcon_color.h — "Gap-free by construction: the angular step is
 *     LK_TURN/(8r) ... the test gate floods 8-adjacency over the painted set to
 *     prove the circle is one connected blob." (test_color.c only floods at
 *     r = 50; the interesting radii are the small ones, where consecutive
 *     samples coincide, and the outermost one, where the aperture bites.)
 *
 *  6. gyrfalcon_color.h — "The sweep length is (ang1 - ang0) mod LK_TURN" and
 *     "the far endpoint is always emitted, so a sweep lands exactly on ang1".
 *
 *  7. gyrfalcon_color.h — "Every colour plot rejects aperture-outside pixels
 *     before touching `work`." (test_color.c proves the writer zeroes `fb`
 *     outside the aperture; nothing proved the *work* side, whose 12,377
 *     garbage bytes were audit §5.2.)
 *
 *  8. AGENTS.md §2 / audit §5.3 — "integer math" with no signed overflow.
 *     Every derived pixel coordinate is formed in `int64_t`, never `long`:
 *     the shipped target is ILP32 (Cortex-M55), where `long` is 32-bit and
 *     therefore NOT a widening type, so `cy + dy`, `cx - r`, `x + w`, `y+h-t`
 *     and `cx + col` are all the same UB class as `int` — the class
 *     prims_line.c already fixed with `int64_t`. A derived coordinate that
 *     leaves `int` is necessarily far outside any real canvas, and the
 *     writer's first gate (the canvas box, in c_plot / c_fill_span /
 *     c_fill_col) rejects it before `work` is touched, so skipping it moves no
 *     pixel, no dirty bit, no `touched_pixels` and no golden hash. Section 10
 *     asserts exactly that observable contract at INT_MAX/INT_MIN for every
 *     draw verb (and for `c_clip_push`).
 *
 * Section 10 is also the sanitizer gate in practice: the `host-debug` preset
 * compiles this file with -fsanitize=undefined -fno-sanitize-recover=undefined,
 * so a reintroduced signed overflow in any of those calls aborts the gate
 * (a signed wrap is silent at -O2, so the release preset can only check the
 * observable side). Outside the presets the same check is one line, run from
 * this directory, with a /tmp/ub_probe.c that drives c_disc, c_ring, c_arc,
 * c_text, c_rect, c_rect_outline, c_line, c_cd_disc, c_point, c_blit and
 * c_clip_push at INT_MAX and INT_MIN on a 240x240 canvas and ends by printing
 * `reached end, no UB reported`:
 *
 *   clang -std=c11 -fsanitize=undefined -fno-sanitize-recover=undefined \
 *     -Iinclude /tmp/ub_probe.c src/[a-z]*.c -o /tmp/ub_probe && /tmp/ub_probe
 *
 * (`src/[a-z]*.c` is the shell spelling of "every translation unit": a literal
 * star-slash would close this comment.) Printing that line and exiting 0 is
 * the pass condition. No CTest entry wraps it: that needs a CMakeLists.txt
 * rule, which is outside the source set this gate speaks for.
 *
 * Integer only: no float, no heap, no RNG, no clock.
 */
#include "gate.h"
#include "gyrfalcon_color.h"

#include <limits.h>

static uint8_t g_work[LK_COLOR_WORK_BYTES];
static uint8_t g_fb[LK_COLOR_FB_BYTES];
static uint8_t g_seen[LK_COLOR_W * LK_COLOR_H];
static int g_queue[LK_COLOR_W * LK_COLOR_H];

static lk_rgba rgba8(int r, int g, int b, int a) {
  lk_rgba o;
  o.r = (uint8_t)r;
  o.g = (uint8_t)g;
  o.b = (uint8_t)b;
  o.a = (uint8_t)a;
  return o;
}

static void fresh(lk_ccanvas *c) {
  for (int i = 0; i < LK_COLOR_WORK_BYTES; i++)
    g_work[i] = 0;
  for (int i = 0; i < LK_COLOR_FB_BYTES; i++)
    g_fb[i] = 0;
  c_init(c, g_work, g_fb, LK_COLOR_W, LK_COLOR_H);
}

/* Ink test on the working buffer (red channel: every gate draws grey/white). */
static int ink(const lk_ccanvas *c, int x, int y) {
  if (x < 0 || y < 0 || x >= c->w || y >= c->h)
    return 0;
  return c->work[((size_t)y * (size_t)c->stride + (size_t)x) * 3u] != 0u;
}

/* Count working pixels that are no longer black (the ring's ink set). */
static int painted(const lk_ccanvas *c) {
  int n = 0;
  for (int y = 0; y < c->h; y++) {
    for (int x = 0; x < c->w; x++) {
      const uint8_t *px =
          c->work + ((size_t)y * (size_t)c->stride + (size_t)x) * 3u;
      if (px[0] != 0u || px[1] != 0u || px[2] != 0u)
        n++;
    }
  }
  return n;
}

/* Is the ink set ONE 8-connected blob reachable from (sx, sy)? */
static int connected(const lk_ccanvas *c, int sx, int sy) {
  int head = 0, tail = 0, reached = 0;
  const int total = painted(c);
  const int stride = c->w;
  for (int i = 0; i < LK_COLOR_W * LK_COLOR_H; i++)
    g_seen[i] = 0;
  if (!ink(c, sx, sy))
    return 0;
  g_queue[tail++] = sy * stride + sx;
  g_seen[sy * stride + sx] = 1;
  while (head < tail) {
    int p = g_queue[head++];
    int px = p % stride, py = p / stride;
    reached++;
    for (int dy = -1; dy <= 1; dy++) {
      for (int dx = -1; dx <= 1; dx++) {
        int xx = px + dx, yy = py + dy, q;
        if (xx < 0 || yy < 0 || xx >= c->w || yy >= c->h)
          continue;
        q = yy * stride + xx;
        if (g_seen[q] || !ink(c, xx, yy))
          continue;
        g_seen[q] = 1;
        g_queue[tail++] = q;
      }
    }
  }
  return reached == total;
}

/* Independent lattice oracle: pixels in a radius-r disc, floor(sqrt(r²-dy²)). */
static int lattice_count(int r) {
  int n = 0;
  for (int dy = -r; dy <= r; dy++) {
    int rem = r * r - dy * dy;
    int dx = 0;
    while ((dx + 1) * (dx + 1) <= rem)
      dx++;
    n += 2 * dx + 1;
  }
  return n;
}

/* 2*pi*r in milli-units, i.e. 6283*r/1000 * 1000, integer only. */
static int ideal_milli(int r) { return (6283 * r * 1000) / 1000; }

int main(void) {
  lk_ccanvas c;
  const lk_rgba white = rgba8(255, 255, 255, 255);

  /* ---- 1. disc coverage: the published r = 0..8 sequence ---------------- */
  {
    static const int published[9] = {1, 5, 13, 29, 49, 81, 113, 149, 197};
    for (int r = 0; r <= 8; r++) {
      fresh(&c);
      c_disc(&c, 120, 120, r, lk_cpaint_solid(white));
      CHECK(c.touched_pixels == published[r],
            "DISPLAY §8.1: disc coverage r=0..8 is 1,5,13,29,49,81,113,149,197");
      CHECK(c.touched_pixels == lattice_count(r),
            "c_disc covers exactly the integer lattice dx²+dy² ≤ r²");
    }
    /* The lattice rule is also symmetric in both axes. */
    fresh(&c);
    c_disc(&c, 120, 120, 37, lk_cpaint_solid(white));
    {
      int asymmetry = 0;
      for (int dy = -37; dy <= 37; dy++) {
        for (int dx = -37; dx <= 37; dx++) {
          int a = ink(&c, 120 + dx, 120 + dy);
          if (a != ink(&c, 120 - dx, 120 + dy) ||
              a != ink(&c, 120 + dx, 120 - dy))
            asymmetry++;
        }
      }
      CHECK(asymmetry == 0, "the disc fill is symmetric in both axes");
      /* The compass points are all inside (the documented rim). */
      CHECK(ink(&c, 120 + 37, 120) && ink(&c, 120 - 37, 120) &&
                ink(&c, 120, 120 + 37) && ink(&c, 120, 120 - 37),
            "a radius-r disc contains (cx±r, cy) and (cx, cy±r)");
    }
  }

  /* ---- 2. ring ink-set counts: DISPLAY §8.1's measured numbers ----------- */
  {
    struct {
      int r, distinct, samples;
    } cases[5];
    cases[0].r = 3;
    cases[0].distinct = 20;
    cases[0].samples = 25; /* ceil(LK_TURN / (LK_TURN/(8r))) */
    cases[1].r = 8;
    cases[1].distinct = 48;
    cases[1].samples = 64;
    cases[2].r = 62;
    cases[2].distinct = 397;
    cases[2].samples = 497;
    cases[3].r = 119; /* the last un-clipped rim */
    cases[3].distinct = 752;
    cases[3].samples = 964;
    cases[4].r = 120; /* the aperture clip: ~half the rim survives */
    cases[4].distinct = 380;
    cases[4].samples = 463;
    for (int i = 0; i < 5; i++) {
      fresh(&c);
      c_ring(&c, 120, 120, cases[i].r, 1, lk_cpaint_solid(white));
      CHECK(painted(&c) == cases[i].distinct,
            "DISPLAY §8.1: a thickness-1 ring's ink-set size is its measured count");
      CHECK(c.touched_pixels == cases[i].samples,
            "touched_pixels counts radial samples, not distinct pixels");
      /* "ratio 0.95–1.06 against the ideal circumference" — a beaded or
       * double-drawn ring falls outside it. The doc's two-decimal bound rounds
       * the measured extremes (0.9549 at r=8, 1.0610 at r=3), so the integer
       * permille window is 953..1062: exactly the published interval, not a
       * widened one. */
      if (cases[i].r != 120) {
        long ratio = ((long)cases[i].distinct * 1000L * 1000L) /
                     (long)ideal_milli(cases[i].r);
        CHECK(ratio >= 953L && ratio <= 1062L,
              "DISPLAY §8.1: ring ink / ideal circumference is 0.95–1.06");
      }
    }
    /* "The aperture clips the outermost rim ... a full rim must be drawn at
     * r ≤ 119": r=120 keeps less than three quarters of the r=119 rim. */
    CHECK(380 < 752 - 752 / 4,
          "DISPLAY §8.1: a ring at r=120 loses most of its rim to the aperture");
  }

  /* ---- 3. ring vs disc: the small-radius relation ---------------------- */
  {
    static const int ring_meas[4] = {0, 8, 16, 20};  /* index by r */
    static const int disc_meas[4] = {0, 5, 13, 29};
    for (int r = 1; r <= 3; r++) {
      int ring_n, disc_n;
      fresh(&c);
      c_ring(&c, 120, 120, r, 1, lk_cpaint_solid(white));
      ring_n = painted(&c);
      fresh(&c);
      c_disc(&c, 120, 120, r, lk_cpaint_solid(white));
      disc_n = painted(&c);
      CHECK(ring_n == ring_meas[r] && disc_n == disc_meas[r],
            "DISPLAY §8.1: ring/disc ink at r=1,2,3 is 8/5, 16/13, 20/29");
      if (r <= 2)
        CHECK(ring_n > disc_n,
              "DISPLAY §8.1: at r ≤ 2 a ring sits just OUTSIDE the disc");
      else
        CHECK(ring_n < disc_n,
              "DISPLAY §8.1: from r ≥ 3 a ring sits INSIDE the disc");
    }
  }

  /* ---- 4. ring containment: "on, or at most one pixel outside" --------- */
  {
    int violations = 0;
    for (int r = 2; r <= 119; r++) {
      int rim_contact = 0;
      fresh(&c);
      c_ring(&c, 120, 120, r, 1, lk_cpaint_solid(white));
      for (int y = 0; y < LK_COLOR_H; y++) {
        for (int x = 0; x < LK_COLOR_W; x++) {
          int dx, dy;
          if (!ink(&c, x, y))
            continue;
          dx = x - 120;
          dy = y - 120;
          if (dx * dx + dy * dy > (r + 1) * (r + 1))
            violations++;
          if (dx * dx + dy * dy <= r * r)
            rim_contact = 1;
        }
      }
      CHECK(rim_contact, "a radius-r ring touches the c_disc(r) body (no gap)");
    }
    CHECK(violations == 0,
          "gyrfalcon_color.h: every ring sample is on or one pixel outside the rim");
  }

  /* ---- 5. gap-freeness at every small radius (and the clipped rim) ----- */
  {
    int not_connected = 0;
    for (int r = 1; r <= 12; r++) {
      fresh(&c);
      c_ring(&c, 120, 120, r, 1, lk_cpaint_solid(white));
      if (!connected(&c, 120 + r, 120))
        not_connected++;
    }
    CHECK(not_connected == 0,
          "gyrfalcon_color.h: a radius-1..12 ring is one 8-connected blob");
    fresh(&c);
    c_ring(&c, 120, 120, 119, 1, lk_cpaint_solid(white));
    CHECK(connected(&c, 239, 120),
          "gyrfalcon_color.h: the un-clipped outer rim is still one blob");
  }

  /* ---- 6. thickness walks inward and never paints the centre ---------- */
  {
    int centre_hits = 0;
    for (int r = 1; r <= 10; r++) {
      fresh(&c);
      c_ring(&c, 120, 120, r, r + 1, lk_cpaint_solid(white));
      if (ink(&c, 120, 120) || c.touched_pixels == 0)
        centre_hits++;
    }
    CHECK(centre_hits == 0,
          "gyrfalcon_color.h: rr <= 0 is never plotted, so no ring paints the centre");
  }

  /* ---- 7. arc: endpoint lands exactly, sweep wraps as (ang1-ang0) mod T - */
  {
    const int r = 40;
    const int step = LK_TURN / (8 * r); /* 204 */
    const int ang1 = 37 * 256;          /* a table entry: no lerp offset */
    int32_t s_q16, c_q16;
    int ex, ey;

    CHECK(step == 204, "the documented angular step for r=40 is LK_TURN/320");
    lk_bam_sincos(ang1, &s_q16, &c_q16);
    ex = 120 + (int)(((long)r * (long)c_q16 + 32768L) >> 16);
    ey = 120 + (int)(((long)r * (long)s_q16 + 32768L) >> 16);
    fresh(&c);
    c_arc(&c, 120, 120, r, 1, 0, ang1, lk_cpaint_solid(white));
    CHECK(ink(&c, ex, ey),
          "gyrfalcon_color.h: the far endpoint of a sweep is always emitted");
    CHECK(c.touched_pixels == (ang1 + step - 1) / step + 1,
          "a sweep emits one spoke per step plus the endpoint");

    /* (ang1 - ang0) mod LK_TURN: 49152 -> 0 sweeps the quarter that ends at
     * +x (through -y), and a negative start normalises to the same sweep. */
    {
      uint64_t wrap_hash;
      fresh(&c);
      c_arc(&c, 120, 120, r, 1, 49152, 0, lk_cpaint_solid(white));
      CHECK(ink(&c, 120, 120 - r) && ink(&c, 120 + r, 120),
            "an arc 49152 -> 0 wraps through 0 (the quarter ends at +x)");
      CHECK(!ink(&c, 120 - r, 120) && !ink(&c, 120, 120 + r),
            "the wrapped arc paints nothing outside its sweep");
      CHECK(c.touched_pixels == 82,
            "a quarter-turn sweep at r=40 emits 82 samples (81 + endpoint)");
      wrap_hash = gfx_hash_frame(g_work, LK_COLOR_WORK_BYTES);
      fresh(&c);
      c_arc(&c, 120, 120, r, 1, -16384, 0, lk_cpaint_solid(white));
      CHECK(c.touched_pixels == 82 &&
                gfx_hash_frame(g_work, LK_COLOR_WORK_BYTES) == wrap_hash,
            "a negative ang0 normalises to the same sweep (mod LK_TURN)");
    }
  }

  /* ---- 8. no verb writes `work` outside the round aperture ------------- */
  {
    const uint8_t sentinel = 0x5A;
    int outside_changed = 0;
    int inside_inked = 0;
    for (int i = 0; i < LK_COLOR_WORK_BYTES; i++)
      g_work[i] = sentinel;
    for (int i = 0; i < LK_COLOR_FB_BYTES; i++)
      g_fb[i] = 0;
    c_init(&c, g_work, g_fb, LK_COLOR_W, LK_COLOR_H);
    c_rect(&c, -50, -50, 400, 400, lk_cpaint_solid(white));
    c_rect_outline(&c, -10, -10, 260, 260, 5, lk_cpaint_solid(white));
    c_disc(&c, 120, 120, 130, lk_cpaint_solid(white));
    c_line(&c, -100, -100, 400, 400, lk_cpaint_solid(white));
    c_ring(&c, 120, 120, 119, 130, lk_cpaint_solid(white));
    c_arc(&c, 120, 120, 119, 9, 0, LK_TURN, lk_cpaint_solid(white));
    c_triangle(&c, -50, -50, 400, 20, 20, 400, lk_cpaint_solid(white));
    c_round_rect(&c, -60, -60, 400, 400, 40, lk_cpaint_solid(white));
    c_text(&c, 0, 0, LK_FONT_6X8,
           "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW", white, white, 1);
    c_clear(&c, rgba8(1, 2, 3, 255));
    c_cd_disc(&c, 120, 120, 128, 20000, 9000, 160, 0x1F, 7);
    c_point(&c, 0, 0, white);
    {
      static const uint8_t bits[2] = {0xFFu, 0xFFu};
      static const lk_rgba pal[2] = {{255, 255, 255, 255}, {0, 0, 0, 255}};
      c_blit(&c, 0, 0, 2, 2, bits, lk_cpaint_texel(pal, 1, 0, 0));
    }
    for (int y = 0; y < LK_COLOR_H; y++) {
      for (int x = 0; x < LK_COLOR_W; x++) {
        const uint8_t *p =
            g_work + ((size_t)y * LK_COLOR_W + (size_t)x) * 3u;
        if (lk_color_visible(x, y)) {
          if (p[0] != sentinel || p[1] != sentinel || p[2] != sentinel)
            inside_inked++;
        } else if (p[0] != sentinel || p[1] != sentinel || p[2] != sentinel) {
          outside_changed++;
        }
      }
    }
    CHECK(outside_changed == 0,
          "gyrfalcon_color.h: every colour plot rejects aperture-outside pixels "
          "before touching `work`");
    CHECK(inside_inked > 40000,
          "the same verb sweep does fill the aperture (the gate is not vacuous)");
  }

  /* ---- 9. the documented clipping guarantee, off-canvas but in `int` --- */
  {
    /* "Precondition: callers keep geometry inside `int` range; only clipping
     * and the round aperture are guaranteed by the engine." A rect that
     * bleeds past every edge, a disc whose centre is outside the canvas and a
     * bar that runs off the box must all resolve to exactly the visible set.
     *
     * The *extreme* int centres are section 10: the `int`-width add that made
     * them UB (c_disc `cy + dy`, c_ring `cx + ...`, c_text `cx + col`,
     * c_cd_disc `cx - r`, c_rect `x + w`) is now `int64_t`, exactly as
     * prims_line.c already did for the endpoint differences. */
    fresh(&c);
    /* 1024 is C_RECT_MAX_SIDE: past it the rect no-ops, so a bleed test
     * must stay under the documented side cap. */
    c_rect(&c, -500, -500, 1024, 1024, lk_cpaint_solid(white));
    CHECK(c.touched_pixels == 45223,
          "a rect bleeding past every edge resolves to the aperture exactly");
    fresh(&c);
    c_disc(&c, 235, 235, 200, lk_cpaint_solid(white));
    {
      int want = 0;
      for (int y = 0; y < LK_COLOR_H; y++)
        for (int x = 0; x < LK_COLOR_W; x++) {
          long dx = (long)x - 235L, dy = (long)y - 235L;
          if (lk_color_visible(x, y) && dx * dx + dy * dy <= 200L * 200L)
            want++;
        }
      CHECK(c.touched_pixels == want,
            "a disc centred outside the canvas plots exactly box ∩ aperture ∩ "
            "lattice (the clipping guarantee)");
    }
    fresh(&c);
    c_rect_outline(&c, 200, 200, 100, 100, 3, lk_cpaint_solid(white));
    {
      int want = 0;
      for (int y = 0; y < LK_COLOR_H; y++)
        for (int x = 0; x < LK_COLOR_W; x++) {
          int in_box = x >= 200 && x < 300 && y >= 200 && y < 300;
          int bar = in_box && (y < 203 || y >= 297 || x < 203 || x >= 297);
          if (bar && lk_color_visible(x, y))
            want++;
        }
      CHECK(c.touched_pixels == want,
            "an outline that runs off the canvas resolves to visible ∩ bars");
    }
    fresh(&c);
    c_ring(&c, 235, 235, 100, 3, lk_cpaint_solid(white));
    {
      int outside = 0;
      for (int y = 0; y < LK_COLOR_H; y++)
        for (int x = 0; x < LK_COLOR_W; x++)
          if (ink(&c, x, y) && !lk_color_visible(x, y))
            outside++;
      CHECK(outside == 0,
            "a ring centred outside the canvas plots nothing outside the aperture");
    }
  }

  /* ---- 10. extreme int geometry: no pixel, no count, no hash ----------- */
  {
    /* Claim 8 above. Every verb is driven at INT_MAX and INT_MIN on a
     * 240x240 canvas. The observable contract is identical for all of them:
     * the working buffer is byte-identical (sentinel scan), no pixel is
     * counted, no dirty line and no dirty rect are recorded, the call is still
     * exactly one `gfx_ops`, and the quantised frame hash does not move.
     *
     * This block also IS the UB gate under the host-debug preset (UBSan is
     * compiled in and non-recovering there); the standalone probe quoted in
     * this file's header is the same check outside the presets. */#define EXTREME_CASE(what, call)                                               \
    do {                                                                       \
      uint64_t _h0;                                                            \
      int _changed = 0;                                                        \
      fresh(&c);                                                               \
      for (int _i = 0; _i < LK_COLOR_WORK_BYTES; _i++)                         \
        g_work[_i] = 0xA5u;                                                    \
      c_quantize_frame(&c, 0);                                                 \
      _h0 = gfx_hash_frame(g_fb, LK_COLOR_FB_BYTES);                           \
      call;                                                                    \
      CHECK(c.touched_pixels == 0,                                             \
            what ": an extreme-int draw accepts no pixel (off-canvas, and the " \
                 "box gate rejects it before `work`)");                     \
      CHECK(c.gfx_ops == 1,                                                    \
            what ": an extreme-int draw is still exactly one counted op");    \
      CHECK(c_dirty_lines(&c) == 0,                                            \
            what ": an extreme-int draw records no dirty line");              \
      {                                                                        \
        lk_rect _r;                                                            \
        c_dirty_rect(&c, &_r);                                                 \
        CHECK(_r.w == 0 && _r.h == 0,                                          \
              what ": an extreme-int draw leaves the dirty rect empty");       \
      }                                                                        \
      for (int _i = 0; _i < LK_COLOR_WORK_BYTES; _i++)                         \
        if (g_work[_i] != 0xA5u)                                               \
          _changed++;                                                          \
      CHECK(_changed == 0,                                                     \
            what ": the working buffer is untouched (sentinel scan)");         \
      c_quantize_frame(&c, 0);                                                 \
      CHECK(gfx_hash_frame(g_fb, LK_COLOR_FB_BYTES) == _h0,                    \
            what ": the quantised frame hash is unchanged");                  \
    } while (0)

    static const uint8_t blit_bits[2] = {0xFFu, 0xFFu};
    static const lk_rgba blit_pal[2] = {{255, 255, 255, 255}, {0, 0, 0, 255}};

    EXTREME_CASE("c_disc INT_MAX (span path)",
                 c_disc(&c, INT_MAX, INT_MAX, 5, lk_cpaint_solid(white)));
    EXTREME_CASE("c_disc INT_MIN (span path)",
                 c_disc(&c, INT_MIN, INT_MIN, 5, lk_cpaint_solid(white)));
    EXTREME_CASE("c_disc INT_MAX gradient axis 1",
                 c_disc(&c, INT_MAX, INT_MAX, 5,
                        lk_cpaint_gradient(white, white, 1)));
    EXTREME_CASE("c_disc INT_MIN (per-pixel pattern path)",
                 c_disc(&c, INT_MIN, INT_MIN, 5, lk_cpaint_pattern(white, 0)));
    EXTREME_CASE("c_ring INT_MAX",
                 c_ring(&c, INT_MAX, INT_MAX, 300, 2, lk_cpaint_solid(white)));
    EXTREME_CASE("c_ring INT_MIN",
                 c_ring(&c, INT_MIN, INT_MIN, 300, 2, lk_cpaint_solid(white)));
    EXTREME_CASE("c_arc INT_MAX/INT_MIN centre",
                 c_arc(&c, INT_MAX, INT_MIN, 300, 2, 0, LK_TURN,
                       lk_cpaint_solid(white)));
    EXTREME_CASE("c_text INT_MAX (advance past the int range)",
                 c_text(&c, INT_MAX, INT_MAX, LK_FONT_6X8,
                        "WWWWWWWWWWWWWWWW", white, white, 1));
    EXTREME_CASE("c_text INT_MIN",
                 c_text(&c, INT_MIN, INT_MIN, LK_FONT_6X8, "A", white, white,
                        1));
    EXTREME_CASE("c_rect INT_MAX",
                 c_rect(&c, INT_MAX, INT_MAX, 10, 10,
                        lk_cpaint_solid(white)));
    EXTREME_CASE("c_rect INT_MIN",
                 c_rect(&c, INT_MIN, INT_MIN, 10, 10,
                        lk_cpaint_solid(white)));
    EXTREME_CASE("c_rect INT_MAX gradient axis 0 (column path)",
                 c_rect(&c, INT_MAX, INT_MAX, 10, 10,
                        lk_cpaint_gradient(white, white, 0)));
    EXTREME_CASE("c_rect_outline INT_MAX (derived bar coordinates)",
                 c_rect_outline(&c, INT_MAX, INT_MAX, 100, 100, 3,
                                lk_cpaint_solid(white)));
    EXTREME_CASE("c_rect_outline INT_MIN",
                 c_rect_outline(&c, INT_MIN, INT_MIN, 100, 100, 3,
                                lk_cpaint_solid(white)));
    EXTREME_CASE("c_line INT_MAX",
                 c_line(&c, INT_MAX, 0, INT_MAX, LK_COLOR_H - 1,
                        lk_cpaint_solid(white)));
    EXTREME_CASE("c_triangle INT_MAX (bbox ceiling, then the box gate)",
                 c_triangle(&c, INT_MAX, INT_MAX, INT_MAX - 20, INT_MAX,
                            INT_MAX - 10, INT_MAX - 30,
                            lk_cpaint_solid(white)));
    EXTREME_CASE("c_triangle INT_MIN",
                 c_triangle(&c, INT_MIN, INT_MIN, INT_MIN + 20, INT_MIN,
                            INT_MIN + 10, INT_MIN + 30,
                            lk_cpaint_solid(white)));
    EXTREME_CASE("c_round_rect INT_MAX (corner rows derived in 64-bit)",
                 c_round_rect(&c, INT_MAX, INT_MAX, 40, 40, 8,
                              lk_cpaint_solid(white)));
    EXTREME_CASE("c_round_rect INT_MIN",
                 c_round_rect(&c, INT_MIN, INT_MIN, 40, 40, 8,
                              lk_cpaint_solid(white)));
    EXTREME_CASE("c_line INT_MIN",
                 c_line(&c, INT_MIN, 0, INT_MIN, LK_COLOR_H - 1,
                        lk_cpaint_solid(white)));
    EXTREME_CASE("c_cd_disc INT_MAX",
                 c_cd_disc(&c, INT_MAX, INT_MAX, 100, 20000, 9000, 160, 0x1F,
                           7));
    EXTREME_CASE("c_cd_disc INT_MIN",
                 c_cd_disc(&c, INT_MIN, INT_MIN, 100, 20000, 9000, 160, 0x1F,
                           7));
    EXTREME_CASE("c_point INT_MAX/INT_MIN",
                 c_point(&c, INT_MAX, INT_MIN, white));
    EXTREME_CASE("c_blit INT_MAX",
                 c_blit(&c, INT_MAX, INT_MAX, 2, 2, blit_bits,
                        lk_cpaint_texel(blit_pal, 1, 0, 0)));
    EXTREME_CASE("c_blit INT_MIN",
                 c_blit(&c, INT_MIN, INT_MIN, 2, 2, blit_bits,
                        lk_cpaint_texel(blit_pal, 1, 0, 0)));
    EXTREME_CASE(
        "c_clip_push INT_MAX (an extreme clip rect admits nothing)",
        c_clip_push(&c, (lk_rect){INT_MAX, INT_MAX, 10, 10});
        c_rect(&c, 0, 0, 4, 4, lk_cpaint_solid(white));
        c_clip_pop(&c));
    EXTREME_CASE(
        "c_clip_push INT_MIN",
        c_clip_push(&c, (lk_rect){INT_MIN, INT_MIN, INT_MAX, INT_MAX});
        c_rect(&c, 0, 0, 4, 4, lk_cpaint_solid(white));
        c_clip_pop(&c));
#undef EXTREME_CASE
  }

  return gate_finish("geometry-conventions");
}
