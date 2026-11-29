/* test_radial.c — the polar OS skeleton's gates (docs/RADIAL_OS.md §8).
 *
 * One binary, six gates (`--gate NAME`, each its own CTest entry):
 *
 *   radial-sectors-tile        n sectors tile the item band exactly once
 *   radial-selection-moves     one detent is exactly one item, 3..16, both ways
 *   radial-seam                crossing 0 both ways selects the neighbour
 *   radial-labels-rotated      each label runs at its bisector, sits ON its
 *                              bisector ray in the item band, ink in the band
 *   radial-frame-determinism   one state sequence, one byte-identical frame
 *                              (the wasm half used to build a separate
 *                              unpublished module; determinism is now checked
 *                              on the published module in the release lane);
 *                              plus the aperture edge's own pair — BARE at
 *                              rest, the ring only while the tap flash lives
 *   radial-armed-flash-golden  the ARMED flash frame, pinned against a
 *                              COMMITTED CONSTANT: the ring's 47 RGB222 panel
 *                              bytes of ink, which no live-vs-live comparison
 *                              can see
 *   radial-budget              a turn repaints only the ring; a full
 *                              recomposition is timed against 33.3 ms
 *
 * WHAT IS MEASURED, NOT ASKED. Every gate reads the CORE's working buffer
 * (c_get / c->cc.work) and the run array — never the renderer's opinion. The
 * item band's definition lives HERE, independently of radial.c's loop bounds
 * (`46^2 < dx^2+dy^2 <= 104^2`), so "the band is covered" cannot be satisfied
 * by shrinking what the band means.
 *
 * The font is synthetic (the same construction as tests/test_text_raster.c: a
 * 64x64 distance field from one formula, 32x32 cells, 500 fu advances at upm
 * 1000). A gate that needs the licence-encumbered real atlas is not a gate —
 * tools/radialpreview is where the real face is looked at.
 */
#include <stdio.h>
#include <stdlib.h> /* getenv: the cover-hub PPM's output path */
#include <string.h>
#include <time.h>

#include "gyrfalcon_color.h"
#include "leafos_core.h"
#include "leafos_math.h" /* lk_atan2_bam: the clock buckets below */
#include "nautilus/nt_scroll.h" /* the staged path's own ladder constants */
#include "radial.h"
/* THE ONE TABLE: the five committed polar frames and the armed-flash pin. */
#include "scenes_expect.h"

static int g_failures = 0;

#define CHECK(cond, what)                                                      \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("FAIL %s (%s:%d)\n", (what), __FILE__, __LINE__);                 \
      g_failures += 1;                                                         \
    }                                                                          \
  } while (0)

/* ══ THE DESIGN-GOLDENS SWITCH (LEAFOS_DESIGN_GOLDENS) ═════════════════════
 *
 * The same switch, the same tokens, as tests/test_frame_golden.c,
 * tests/test_core.c and tests/leafos.test.mjs; docs/SCREEN.md states the
 * convention once, for all of them and for scripts/gate.sh.
 *
 * A DESIGN golden pins PIXELS of the shipped composition. Those are the pins a
 * redesign moves, and re-baselining them belongs in the commit that changes the
 * design. OPT-IN: unset, empty or anything outside 1,true,yes,on leaves every
 * pin enforced, which is what the gate did before the switch existed.
 *
 * WHAT IT IS NOT: a way past a property. The rows it excuses are named below
 * one by one, they are the row's PIXEL pins, and the rows that prove
 * correctness (aperture, determinism, parity, integrity, work budgets) have no
 * SKIP_RETURN_CODE and never read this switch.
 *
 * HOW IT IS VISIBLE: ctest's own skip primitive. The binary returns
 * LK_DESIGN_SKIP_EXIT, CMakeLists.txt gives the row SKIP_RETURN_CODE 77, and
 * ctest's DEFAULT summary then reports it — `***Skipped` on the row and a count
 * in "The following tests did not run:". A printf from a passing row is
 * discarded by ctest unless -V, which is why the previous attempt was
 * reverted. */
#define LK_DESIGN_SKIP_EXIT 77

/* Say, by name, that this row's design pin is not being compared, and answer
 * ctest's skip code (SKIP_RETURN_CODE in CMakeLists.txt). */
static int design_goldens_skip(const char *gate) {
  printf("DESIGN SKIP %s (LEAFOS_DESIGN_GOLDENS is on)\n", gate);
  printf("DESIGN MODE: 1 design golden(s) SKIPPED — green does not mean "
         "verified\n");
  return LK_DESIGN_SKIP_EXIT;
}

/* The rows in THIS binary that pin the shipped composition's pixels. Only
 * these answer the switch; everything else in here is correctness and has no
 * SKIP_RETURN_CODE.
 *
 * THE LIST IS NOT A STRING ARRAY ANY MORE. It is which gates own a row in
 * tests/scenes_expect.c, and whether that gate may be excused is that table's
 * answer (sce_gate_skippable: every row it owns is SCE_DESIGN). radial-cover-hub
 * pins no number, and still owns a row, so it behaves exactly as before. */
static int design_gate(const char *gate) {
  return sce_gate_owns(gate) && sce_gate_skippable(gate);
}

/* ── The synthetic face ─────────────────────────────────────────────────── */
#define RATLAS_W 64
#define RATLAS_H 64
#define RBAKE 32
#define RCELL 32
#define R_UPM 1000
#define R_ADV_FU 500     /* half an em: 6 px at em 12 */
#define R_BEAR_Y_FU -700 /* ink top, 0.7 em above the baseline */

static uint8_t g_atlas[RATLAS_W * RATLAS_H * 3];
static sepia_glyph_t g_glyphs[17];
static sepia_font_t g_font;

/* 16 labels, all 4 glyphs long (24 px at em 12), so the geometry of a label is
 * known without measuring the renderer. */
static const char *const g_labels[16] = {
    "AAAA", "BBBB", "CCCC", "DDDD", "EEEE", "FFFF", "GGGG", "HHHH",
    "IIII", "JJJJ", "KKKK", "LLLL", "MMMM", "NNNN", "OOOO", "PPPP"};

static unsigned char syn_value(int x, int y) {
  return (unsigned char)((x * 16 + y * 3 + 7) & 0xFF);
}

static void build_font(void) {
  int x, y, i;
  static const unsigned char cells[4][2] = {{0, 0}, {32, 0}, {0, 32}, {32, 32}};
  for (y = 0; y < RATLAS_H; y++) {
    for (x = 0; x < RATLAS_W; x++) {
      const size_t p = ((size_t)y * RATLAS_W + (size_t)x) * 3u;
      const unsigned char v = syn_value(x, y);
      g_atlas[p + 0] = v;
      g_atlas[p + 1] = v;
      g_atlas[p + 2] = 255u; /* median(v, v, 255) == v */
    }
  }
  /* Slot 0 is the space (no ink); slots 1..16 are 'A'..'P'. */
  g_glyphs[0].codepoint = 0x0020u;
  g_glyphs[0].adv_fu = R_ADV_FU;
  g_glyphs[0].flags = 0u;
  for (i = 1; i <= 16; i++) {
    sepia_glyph_t *g = &g_glyphs[i];
    g->codepoint = (uint16_t)(0x0040 + i); /* 'A' = 0x41 */
    g->adv_fu = R_ADV_FU;
    g->bear_x_fu = 0;
    g->bear_y_fu = R_BEAR_Y_FU;
    g->atlas_x = cells[i & 3][0];
    g->atlas_y = cells[i & 3][1];
    g->w_px = RCELL;
    g->h_px = RCELL;
    g->atlas_index = (uint16_t)i;
    g->flags = 1u; /* has ink */
    g->reserved = 0u;
  }
  g_font.glyphs = g_glyphs;
  g_font.glyph_count = 17u;
  g_font.kerns = 0;
  g_font.kern_count = 0u;
  g_font.upm = R_UPM;
  g_font.ascender_fu = 700;
  g_font.descender_fu = -200;
  g_font.linegap_fu = 0;
  g_font.pxrange_q8 = 1024;
  g_font.bake_px = (uint8_t)RBAKE;
  g_font.reserved[0] = 0;
  g_font.reserved[1] = 0;
  g_font.reserved[2] = 0;
}

/* ── Fixtures ───────────────────────────────────────────────────────────── */

/* Two independent cores, for the determinism gate. */
static lk_core *fresh_n(uint8_t *arena, lk_radial_t *r, int n) {
  lk_core *c = lk_init(arena, LK_CORE_ARENA_BYTES, 0);
  if (c == 0)
    return 0;
  lk_radial_init(r, n);
  lk_radial_labels(r, g_labels, 16);
  lk_radial_em(r, 12);
  return c;
}

static void clear_work(lk_core *c) {
  c_dirty_reset(&c->cc);
  c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
}

/* The item band, DEFINED HERE (not by radial.c): half-open on the inner radius
 * so the hub's outer lattice pixel is not part of it. */
static int in_item_band(int x, int y) {
  const int dx = x - LK_RADIAL_CX;
  const int dy = y - LK_RADIAL_CY;
  const int r2 = dx * dx + dy * dy;
  return r2 > LK_RADIAL_RING_IN * LK_RADIAL_RING_IN &&
         r2 <= LK_RADIAL_RING_OUT * LK_RADIAL_RING_OUT;
}

/* The slice band (the painted annulus: SLICE_IN..RING_OUT) and the spike
 * annulus (RING_IN..SLICE_IN, where only boundary spikes may show). */
static int in_slice_band(int x, int y) {
  const int dx = x - LK_RADIAL_CX;
  const int dy = y - LK_RADIAL_CY;
  const int r2 = dx * dx + dy * dy;
  return r2 > LK_RADIAL_SLICE_IN * LK_RADIAL_SLICE_IN &&
         r2 <= LK_RADIAL_RING_OUT * LK_RADIAL_RING_OUT;
}

/* The sector/spike ink of one channel: the token blended over the wash
 * at alpha `a`, snapped to the nearest exact RGB222 level at alpha 255
 * (radial.c sector_ink). The work-plane colour is exact, so the Bayer
 * pass cannot checker it. */
static unsigned blend_ch(unsigned ch, unsigned a) {
  const unsigned blended = (ch * a + 127u) / 255u;
  return ((blended * 3u + 127u) / 255u) * 85u;
}

/* Sub-entry interpolation of the shared trig table — the same treatment
 * radial.c radial_sincos_lerp applies (lerp between neighbouring entries),
 * restated here so the gate's rays agree with the fill's to the BAM.
 * A raw table read sits up to 255 BAM (1.4 deg) off the fill's ray and
 * fails rim pixels the fill placed correctly (measured at n=3). */
static void gate_ray_vec(int32_t ang, int32_t *s, int32_t *c) {
  int a = (int)(ang % (int32_t)LK_TURN);
  int base, frac;
  int32_t s0, c0, s1, c1;
  if (a < 0)
    a += (int)LK_TURN;
  base = a & ~0xFF;
  frac = a & 0xFF;
  lk_bam_sincos(base, &s0, &c0);
  lk_bam_sincos(base + 0x100, &s1, &c1);
  *s = (int32_t)((int64_t)s0 + (((int64_t)(s1 - s0) * frac) >> 8));
  *c = (int32_t)((int64_t)c0 + (((int64_t)(c1 - c0) * frac) >> 8));
}

/* Nearest boundary ray of an n-ring to pixel (x, y), by angle: the ray whose
 * direction the pixel is closest to, among rays with a positive dot (the
 * opposite ray is not a neighbour). Returns the ray index 0..n-1, or -1
 * when no ray faces the pixel. Written from the PUBLIC angle API
 * (lk_radial_angle / lk_radial_spacing) with the interpolated table above —
 * not from the fill's boundary vectors — so a fill that put a spike
 * mid-sector fails the proximity checks below even though both sides read
 * the same table. */
static int gate_nearest_ray(const lk_radial_t *r, int n, int x, int y,
                            int64_t *cross_out, int *r2_out) {
  const int32_t edge = lk_radial_angle(r);
  const int32_t sp = lk_radial_spacing(r);
  const int dx = x - LK_RADIAL_CX;
  const int dy = y - LK_RADIAL_CY;
  const int r2 = dx * dx + dy * dy;
  int best = -1;
  int64_t best_c = 0;
  int j;
  for (j = 0; j < n; j++) {
    int32_t s, c;
    int64_t dot, cr, acr;
    gate_ray_vec(edge + (int32_t)j * sp, &s, &c);
    dot = (int64_t)dx * (int64_t)c + (int64_t)dy * (int64_t)s;
    if (dot <= 0)
      continue;
    cr = (int64_t)dx * (int64_t)s - (int64_t)dy * (int64_t)c;
    acr = cr < 0 ? -cr : cr;
    if (best < 0 || acr < best_c) {
      best = j;
      best_c = acr;
    }
  }
  if (cross_out != 0)
    *cross_out = best_c;
  if (r2_out != 0)
    *r2_out = r2;
  return best;
}

static int in_aperture(int x, int y) {
  const int dx = x - LK_RADIAL_CX;
  const int dy = y - LK_RADIAL_CY;
  return dx * dx + dy * dy <= LK_RADIAL_APERTURE_R * LK_RADIAL_APERTURE_R;
}

static const uint8_t *px(const lk_core *c, int x, int y) {
  return c->cc.work + ((size_t)y * LK_COLOR_STRIDE + (size_t)x) * 3u;
}

static int is_ink(const lk_core *c, int x, int y) {
  const uint8_t *p = px(c, x, y);
  return p[0] != 0u || p[1] != 0u || p[2] != 0u;
}

/* One frame composed the way the renderer composes it: reset, clear, draw
 * the bands, quantise with dither OFF. */
static uint64_t radial_frame(lk_core *c, lk_radial_t *r, unsigned bands) {
  clear_work(c);
  lk_radial_draw(c, r, bands);
  c_quantize_frame(&c->cc, 0);
  return lk_frame_hash(c);
}

/* Settle the ring: run the model's damp until it reports settled. */
static void settle(lk_radial_t *r) {
  int i;
  for (i = 0; i < 4096; i++) {
    if (lk_radial_tick(r) != 0)
      return;
  }
}

/* ── gate: radial-sectors-tile ────────────────────────────────────────────
 *
 * Two independent measurements, because either alone can be fooled:
 *
 *  1. PARTITION. For each sector i, clear the plane and paint ONLY sector i at
 *     alpha 255; record every painted pixel in map[i]. The n maps must be
 *     pairwise DISJOINT and their UNION must be exactly the item band as this
 *     file defines it. That is "every pixel painted exactly once, no gap" with
 *     no reference to the renderer's arithmetic.
 *  2. ALPHA. Paint the whole band at alpha 128. Each pixel must equal the
 *     SINGLE source-over composite of the colour it had at alpha 255. A pixel
 *     painted twice composites to a different value (the second pass uses the
 *     first pass's result as its destination), which is precisely the defect
 *     c_arc's inward spokes produce near the centre.
 */
static uint8_t g_map[LK_RADIAL_ITEM_MAX][LK_COLOR_W * LK_COLOR_H];
static uint8_t g_colour[LK_COLOR_W * LK_COLOR_H][3];

static int gate_sectors_tile(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  lk_radial_t r;
  lk_core *c;
  int n, x, y;

  build_font();
  c = fresh_n(arena, &r, 3);
  if (c == 0) {
    printf("FAIL arena\n");
    return 1;
  }
  lk_text_bind_metrics(c, &g_font);
  CHECK(lk_text_bind_atlas(c, g_atlas, RATLAS_W, RATLAS_H) != 0, "atlas binds");

  /* OBSERVABILITY, NOT COSMETICS. This gate measures WHICH PIXELS were painted,
   * and `is_ink()` reads a painted pixel as "not the cleared black plane". Since
   * v0.12.0 the unselected sector ink is the BASE token (RADIAL_OS §10: three
   * system colours, no tint), and the shipped BASE is black — so an unselected
   * sector would paint exactly the cleared value and this gate would count it
   * as unpainted, reporting a partition defect that does not exist.
   *
   * The old two-tint palette hid this coupling: every sector painted a distinct
   * non-black colour, so "painted" and "visible" happened to coincide. That was
   * luck, not the property under test. Moving BASE off the cleared plane makes
   * the measurement honest for ANY palette — the gate now asserts the partition
   * of the band, which is what it always claimed to assert, rather than anything
   * about which hues production happens to use. */
  lk_tokens_bg_set(c, 64, 64, 64, 255);

  for (n = LK_RADIAL_ITEM_MIN; n <= LK_RADIAL_ITEM_MAX; n++) {
    int band = 0;
    int counts[LK_RADIAL_ITEM_MAX];
    int i, sel;

    lk_radial_init(&r, n);
    lk_radial_labels(&r, g_labels, 16);
    memset(g_map, 0, sizeof(g_map));
    memset(counts, 0, sizeof(counts));

    for (i = 0; i < n; i++) {
      clear_work(c);
      if (lk_radial_fill_sectors(c, &r, i, 255) <= 0) {
        printf("FAIL n=%d sector %d painted nothing\n", n, i);
        g_failures += 1;
      }
      for (y = 0; y < LK_COLOR_H; y++) {
        for (x = 0; x < LK_COLOR_W; x++) {
          if (!is_ink(c, x, y))
            continue;
          if (g_map[i][y * LK_COLOR_W + x] != 0u) {
            g_failures += 1; /* unreachable by construction; cheap */
          }
          g_map[i][y * LK_COLOR_W + x] = 1u;
          counts[i] += 1;
        }
      }
    }

    /* The band, as THIS file defines it. Ownership is verified after the
     * full-band paint below (the ornament check): the slice band no longer
     * partitions exactly, so "owned exactly once" is now a claim about
     * pure-slice pixels, not about every band pixel. */
    for (y = 0; y < LK_COLOR_H; y++) {
      for (x = 0; x < LK_COLOR_W; x++) {
        int owners = 0;
        if (!in_item_band(x, y))
          continue;
        band += 1;
        for (i = 0; i < n; i++)
          owners += g_map[i][y * LK_COLOR_W + x] != 0u ? 1 : 0;
        if (owners > 1) {
          if (g_failures < 8)
            printf("FAIL n=%d (%d,%d) owned %d times\n", n, x, y, owners);
          g_failures += 1;
        }
      }
    }
    /* And nothing outside it: sector paint is the item band and nothing else. */
    for (i = 0; i < n; i++) {
      for (y = 0; y < LK_COLOR_H; y++) {
        for (x = 0; x < LK_COLOR_W; x++) {
          if (g_map[i][y * LK_COLOR_W + x] != 0u && !in_item_band(x, y)) {
            if (g_failures < 8)
              printf("FAIL n=%d sector %d painted outside the band at (%d,%d)\n",
                     n, i, x, y);
            g_failures += 1;
          }
        }
      }
    }

    /* Even sectors. The shapes are LK_TURN/n wide to within one BAM, so the
     * pure-slice counts may differ by exactly what ONE PIXEL of boundary
     * quantisation can add or remove: a pixel-wide column over the slice
     * band's radial extent, i.e. RING_OUT - SLICE_IN = 25 px (plus slack for
     * the gap/spike insets on both edges). A sector that is a sixth instead
     * of a third is thousands of px out and fails here — that is the shape
     * of the bug this bound caught. */
    {
      int lo = counts[0], hi = counts[0];
      for (i = 1; i < n; i++) {
        if (counts[i] < lo)
          lo = counts[i];
        if (counts[i] > hi)
          hi = counts[i];
      }
      if (lo <= 0 || (hi - lo) > (LK_RADIAL_RING_OUT - LK_RADIAL_SLICE_IN) + 8) {
        printf("FAIL n=%d sector pixel counts uneven: %d..%d (band %d)\n", n, lo,
               hi, band);
        g_failures += 1;
      }
      printf("RDLTILE n=%2d band=%5d sectors=%5d..%5d px (spread %d px, "
             "%.1f%%)\n",
             n, band, lo, hi, hi - lo, 100.0 * (double)(hi - lo) / (double)hi);
    }

    /* ALPHA probe: one composite deep, now opaque. The inks are exact
     * levels at alpha 255, so a second paint of the same ink must leave
     * every pixel byte-identical — a translucent double composite (the
     * c_arc defect this probe was written for) would brighten it. */
    clear_work(c);
    (void)lk_radial_fill_sectors(c, &r, -1, 128);
    for (y = 0; y < LK_COLOR_H; y++)
      for (x = 0; x < LK_COLOR_W; x++)
        memcpy(g_colour[y * LK_COLOR_W + x], px(c, x, y), 3u);
    (void)lk_radial_fill_sectors(c, &r, -1, 128); /* again, no clear */
    for (y = 0; y < LK_COLOR_H; y++) {
      for (x = 0; x < LK_COLOR_W; x++) {
        int ch;
        if (!in_item_band(x, y))
          continue;
        for (ch = 0; ch < 3; ch++) {
          const unsigned want = g_colour[y * LK_COLOR_W + x][ch];
          const unsigned got = px(c, x, y)[ch];
          if (got != want) {
            if (g_failures < 8)
              printf("FAIL n=%d alpha probe (%d,%d) ch%d %u != %u (double "
                     "composite?)\n",
                     n, x, y, ch, got, want);
            g_failures += 1;
            break;
          }
        }
      }
    }
    clear_work(c);
    (void)lk_radial_fill_sectors(c, &r, -1, 255);
    for (y = 0; y < LK_COLOR_H; y++)
      for (x = 0; x < LK_COLOR_W; x++)
        memcpy(g_colour[y * LK_COLOR_W + x], px(c, x, y), 3u);

    /* THE ORNAMENT (RADIAL_OS.md §10): gaps, spikes and the spike annulus.
     * Every band pixel is in exactly one state, read off the full-band
     * 255-paint (g_colour) and the pure-slice maps above — the fill's own
     * priority (spike wins, then the slice annulus is wash, then the gap is
     * wash, else the sector ink) restated as a check:
     *
     *   pure-owned (exactly one map)  the sector's ink: full accent on the
     *                                 selected sector, the dim blend off it
     *   spike-painted, owned by none  the spike blend, AND within 3.4 deg
     *                                 of the nearest boundary ray (the gate
     *                                 walks the public angle API, not the
     *                                 fill's vectors, so a spike painted
     *                                 mid-sector fails here)
     *   unpainted, owned by none      wash: in the spike annulus (below
     *                                 SLICE_IN) always, in the slice band
     *                                 only within 1.4 deg of a boundary
     *                                 (the gap)
     *
     * The slops (0.02 / 0.03 deg over the 2.6 / 0.6 deg specs) absorb integer
     * rounding only: the gate interpolates the shared table exactly the way
     * the fill does (gate_ray_vec), so its rays agree with the fill's to
     * the BAM, and a 2.62 / 0.63 deg bound still localises every ornament
     * to its boundary (the narrowest sector is 22.5 deg wide). The spike
     * groups below then prove there is exactly ONE spike per boundary. */
    {
      const uint8_t ar = (uint8_t)c->reg.tokens.ac_r;
      const uint8_t ag = (uint8_t)c->reg.tokens.ac_g;
      const uint8_t ab = (uint8_t)c->reg.tokens.ac_b;
      const unsigned dr = blend_ch(ar, LK_RADIAL_SLICE_DIM);
      const unsigned dg = blend_ch(ag, LK_RADIAL_SLICE_DIM);
      const unsigned db = blend_ch(ab, LK_RADIAL_SLICE_DIM);
      const unsigned sr = blend_ch(ar, LK_RADIAL_SPIKE_DIM);
      const unsigned sg = blend_ch(ag, LK_RADIAL_SPIKE_DIM);
      const unsigned sb = blend_ch(ab, LK_RADIAL_SPIKE_DIM);
      int groups[LK_RADIAL_ITEM_MAX];
      int gi;
      sel = lk_radial_selection(&r);
      for (gi = 0; gi < n; gi++)
        groups[gi] = 0;
      for (y = 0; y < LK_COLOR_H; y++) {
        for (x = 0; x < LK_COLOR_W; x++) {
          const uint8_t *q;
          int owners = 0;
          int k;
          int64_t cross = 0;
          int r2 = 0;
          int ray;
          if (!in_item_band(x, y))
            continue;
          q = g_colour[y * LK_COLOR_W + x];
          for (k = 0; k < n; k++)
            owners += g_map[k][y * LK_COLOR_W + x] != 0u ? 1 : 0;
          if (owners > 1) {
            if (g_failures < 8)
              printf("FAIL n=%d (%d,%d) owned %d times\n", n, x, y,
                     owners);
            g_failures += 1;
            continue;
          }
          ray = gate_nearest_ray(&r, n, x, y, &cross, &r2);
          if (q[0] == 0u && q[1] == 0u && q[2] == 0u) {
            /* Wash: the spike annulus, or the gap. Gaps live in the slice
             * band within 0.63 deg of a boundary (720 = round(65536 *
             * sin(0.63 deg))). */
            if (in_slice_band(x, y)) {
              if (ray < 0 ||
                  cross * cross > (int64_t)r2 * 720 * 720) {
                if (g_failures < 8)
                  printf("FAIL n=%d (%d,%d) unpainted outside any gap\n",
                         n, x, y);
                g_failures += 1;
              }
            }
            if (owners != 0) {
              if (g_failures < 8)
                printf("FAIL n=%d (%d,%d) owned but unpainted\n", n, x, y);
              g_failures += 1;
            }
            continue;
          }
          if (q[0] == blend_ch(ar, 255) && q[1] == blend_ch(ag, 255) &&
              q[2] == blend_ch(ab, 255)) {
            /* Full accent: the selected sector's pure ink. */
            if (owners != 1 || lk_radial_sector_at(&r, x, y) != sel) {
              if (g_failures < 8)
                printf("FAIL n=%d (%d,%d) full accent off the selection\n",
                       n, x, y);
              g_failures += 1;
            }
            continue;
          }
          if (q[0] == dr && q[1] == dg && q[2] == db) {
            /* The dim blend: an unselected sector's pure ink. */
            if (owners != 1 || lk_radial_sector_at(&r, x, y) == sel) {
              if (g_failures < 8)
                printf("FAIL n=%d (%d,%d) dim ink off its sector\n", n, x,
                       y);
              g_failures += 1;
            }
            continue;
          }
          if (q[0] == sr && q[1] == sg && q[2] == sb) {
            /* The spike blend: owned by no sector, within 2.62 deg of the
             * nearest boundary (3000 = round(65536 * sin(2.62 deg))). */
            if (owners != 0) {
              if (g_failures < 8)
                printf("FAIL n=%d (%d,%d) spike owned by a sector\n", n, x,
                       y);
              g_failures += 1;
              continue;
            }
            if (ray < 0 || cross * cross > (int64_t)r2 * 3000 * 3000) {
              if (g_failures < 8)
                printf("FAIL n=%d (%d,%d) spike away from any boundary\n",
                       n, x, y);
              g_failures += 1;
              continue;
            }
            groups[ray] += 1;
            continue;
          }
          if (g_failures < 8)
            printf("FAIL n=%d (%d,%d) unknown ink %u,%u,%u\n", n, x, y,
                   (unsigned)q[0], (unsigned)q[1], (unsigned)q[2]);
          g_failures += 1;
        }
      }
      /* ONE dim spike per boundary: every ray owns spike pixels. */
      for (gi = 0; gi < n; gi++) {
        if (groups[gi] == 0) {
          printf("FAIL n=%d boundary %d shows no spike\n", n, gi);
          g_failures += 1;
        }
      }
      printf("RDLTILE n=%2d spike_px=%d\n", n, groups[0]);
    }

    /* Exactly one sector carries the DEVICE ACCENT at full alpha. Before the
     * 2026-10-31 directive this pixel hunt looked for the fixed orange
     * (255,94,0); the selection is now the accent token, so the probe reads
     * the token the core holds instead of a constant — which is also what
     * makes it fail loudly if a fixed colour ever comes back. */
    sel = lk_radial_selection(&r);
    {
      const uint8_t ar = (uint8_t)c->reg.tokens.ac_r;
      const uint8_t ag = (uint8_t)c->reg.tokens.ac_g;
      const uint8_t ab = (uint8_t)c->reg.tokens.ac_b;
      int found = 0;
      int wrong = 0;
      for (y = 0; y < LK_COLOR_H; y++) {
        for (x = 0; x < LK_COLOR_W; x++) {
          const uint8_t *q;
          if (!in_item_band(x, y))
            continue;
          q = g_colour[y * LK_COLOR_W + x];
          if (q[0] == 255u && q[1] == 94u && q[2] == 0u &&
              !(ar == 255u && ag == 94u && ab == 0u))
            wrong = 1; /* the retired fixed orange is back */
          if (q[0] == blend_ch(ar, 255) && q[1] == blend_ch(ag, 255) &&
              q[2] == blend_ch(ab, 255))
            found = 1;
        }
      }
      CHECK(found, "the selected sector is painted in the accent token");
      CHECK(wrong == 0, "no sector is painted in the retired fixed orange");
      CHECK(sel >= 0 && sel < n, "the selection is inside the ring");
    }
  }
  return g_failures;
}

/* ── gate: radial-selection-moves ─────────────────────────────────────────
 *
 * A detent is a step in the GRID: after every single detent the selection must
 * have moved to the ADJACENT item (exactly one place, either direction), never
 * skipped one and never stayed put — at every count from 3 to 16, forwards and
 * backwards, and with detents arriving in a batch. The wheel half proves the
 * same thing through the real sensor path (nt_wheel -> detent edges ->
 * nt_polar_i), so "one click is one item" is not true only for a synthetic
 * detent counter.
 */
/* ── gate: radial-wheel-direction ─────────────────────────────────────────
 *
 * A clockwise finger must reach a HIGHER index: sectors are painted at
 * `edge + k * spacing` with the index advancing clockwise (lk_radial_fill_
 * sectors), so the wheel path and the geometry path have to agree. This gate
 * pins that agreement two ways at every count:
 *
 *   1. the WHEEL path (lk_radial_turn_steps, the one the physical wheel and
 *      the wasm export share) moves the selection UP for positive steps and
 *      DOWN for negative ones, by exactly one item per sector of grid;
 *   2. it lands on the SAME item the ABSOLUTE path selects (lk_radial_select),
 *      which is the path a tap uses and which the ring's geometry defines.
 *
 * Before this gate existed the turn path pushed +steps into the model's phi,
 * which walks the selection BACKWARDS (item i sits at (i - 1) * spacing + phi),
 * so pressing and dragging clockwise moved the highlight away from the finger
 * and nothing caught it: the shipped test only asserted |delta| == 1.
 */
static int gate_wheel_direction(void) {
  int n;

  for (n = LK_RADIAL_ITEM_MIN; n <= LK_RADIAL_ITEM_MAX; n++) {
    /* One sector of the shared 96-grid, plus a step so the command angle
     * clears the sector midpoint and the nearest-item reselect is
     * unambiguous (96 / n alone lands ON the midpoint for n = 2, 3, 4...). */
    const int32_t one_sector = (int32_t)(96 / n + 1);
    int32_t cw, ccw;
    lk_radial_t wheel, absolute;
    int before;

    lk_radial_init(&wheel, n);
    before = lk_radial_selection(&wheel);
    cw = (int32_t)lk_radial_turn_steps(&wheel, one_sector);
    CHECK(cw == (before + 1) % n, "a clockwise step raises the index by one");
    CHECK(lk_radial_selection(&wheel) == cw, "the turn path reports where it landed");

    ccw = (int32_t)lk_radial_turn_steps(&wheel, -one_sector);
    CHECK(ccw == before, "a counter-clockwise step walks the index back down");

    /* The same one-sector move through the ABSOLUTE gear must land on the
     * same item: turn and select cannot disagree. */
    lk_radial_init(&absolute, n);
    CHECK(lk_radial_select(&absolute, 1) == 1,
          "the absolute path can set item 1 on a fresh ring");
    lk_radial_init(&wheel, n);
    (void)lk_radial_turn_steps(&wheel, one_sector);
    CHECK(lk_radial_selection(&wheel) == lk_radial_selection(&absolute),
          "one clockwise sector of wheel == selecting the next item");

    /* The shared grid is 96 steps per revolution, so one full turn must put
     * the selection back exactly where it started: a wheel cannot drift. */
    {
      int start;
      lk_radial_init(&wheel, n);
      start = lk_radial_selection(&wheel);
      (void)lk_radial_turn_steps(&wheel, 96);
      CHECK(lk_radial_selection(&wheel) == start,
            "a full 96-step turn returns the ring to its starting item");
    }

    printf("RDLDIRECTION n=%2d steps=%2d cw=%2d ccw=%2d\n", n,
           (int)one_sector, (int)cw, (int)ccw);
  }
  return g_failures;
}

static int gate_selection_moves(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  lk_radial_t r;
  lk_core *c;
  int n, k;

  c = fresh_n(arena, &r, 3);
  if (c == 0)
    return 1;

  for (n = LK_RADIAL_ITEM_MIN; n <= LK_RADIAL_ITEM_MAX; n++) {
    int dir;
    int steps_ok = 0;
    int steps = 0;

    for (dir = 0; dir < 2; dir++) {
      const int d = dir == 0 ? 1 : -1;
      lk_radial_init(&r, n);
      for (k = 0; k < 4 * n + 3; k++) {
        const int before = lk_radial_selection(&r);
        const int after = lk_radial_turn(&r, d);
        const int delta = ((after - before) % n + n) % n;
        steps += 1;
        CHECK(after >= 0 && after < n, "the selection never leaves the ring");
        if (delta == 1 || delta == n - 1)
          steps_ok += 1;
        else
          CHECK(0, "a detent moved the selection by more than one item");
      }
    }
    printf("RDLMOVE n=%2d detents=%3d adjacent=%3d\n", n, steps, steps_ok);
    CHECK(steps_ok == steps, "every detent is exactly one item");

    /* Batched detents are the same as one at a time: at speed the page drains
     * several clicks in one frame, and the model must not care. */
    {
      lk_radial_t a, b;
      int i;
      lk_radial_init(&a, n);
      lk_radial_init(&b, n);
      (void)lk_radial_turn(&a, 5);
      for (i = 0; i < 5; i++)
        (void)lk_radial_turn(&b, 1);
      CHECK(lk_radial_selection(&a) == lk_radial_selection(&b),
            "5 detents in one call == 5 single detents");
    }
  }

  /* The wheel: 8 detents a turn of a 96-step slider, so one detent is 12
   * slider steps. Every click must move the ring by one item for n = 3, 8 and
   * 16 — the sensor's detent count and the ring's item count are independent
   * by construction. */
  for (n = 3; n <= LK_RADIAL_ITEM_MAX; n += (n == 3 ? 5 : 8)) {
    int pos, prev = 0, moved = 0;
    lk_radial_init(&r, n);
    lk_wheel_config(c, 96, 8, 0);
    (void)lk_wheel_sample(c, 0, 1);
    for (pos = 12; pos <= 96; pos += 12) {
      /* One absolute slider sample per tick — the same call the event queue
       * makes for LK_EV_WHEEL_POS. */
      (void)lk_wheel_sample(c, pos, 1);
      {
        const int sel_now = lk_radial_wheel(c, &r);
        const int delta = ((sel_now - prev) % n + n) % n;
        const int edges = lk_wheel_take_detents(c);
        CHECK(edges == 0, "the click edge is consumed by the ring");
        if (delta == 1 || delta == n - 1)
          moved += 1;
        else
          CHECK(0, "a wheel detent did not move exactly one item");
        prev = sel_now;
      }
    }
    printf("RDLWHEEL n=%2d clicks=8 adjacent=%d\n", n, moved);
    CHECK(moved == 8, "eight wheel detents are eight items");
    (void)lk_wheel_sample(c, 0, 0);
  }
  return g_failures;
}

/* ── gate: radial-select-absolute ─────────────────────────────────────────
 *
 * OWNER DIRECTIVE (2026-10-31): "the ring is an absolute slider. On
 * pointerdown and every drag sample, map the pointer angle to the fixed
 * sector immediately and select it." That is only true if the core has a
 * verb that SETS the selection to an index instead of accumulating a step
 * cursor, so this gate measures that verb three ways:
 *
 *  1. every index (0..n-1) of every count (3..16) is reached EXACTLY, from
 *     two different starting selections and in both sweep orders — a push of
 *     `(index - sel) * spacing` must land on the index, not near it;
 *  2. an out-of-range index is a REFUSAL: nothing moves and the current
 *     selection comes back (a host's off-by-one must not read as a gesture);
 *  3. the PICTURE follows: the accent-at-full-alpha pixels of the alpha-255
 *     sector fill are exactly the pixels whose owner (lk_radial_sector_at,
 *     the same query the fill uses) is the selected index. "The highlight is
 *     on i" is then a measurement, not an assumption.
 */
static int gate_select_absolute(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  lk_radial_t r;
  lk_core *c;
  int n, i, dir;

  c = fresh_n(arena, &r, 3);
  if (c == 0)
    return 1;

  for (n = LK_RADIAL_ITEM_MIN; n <= LK_RADIAL_ITEM_MAX; n++) {
    int ok = 0;
    int tries = 0;
    for (dir = 0; dir < 2; dir++) {
      /* A deliberately off-item start, so "select" cannot pass by luck on a
       * freshly parked ring; the two directions also cover the short signed
       * path in each direction. */
      lk_radial_init(&r, n);
      (void)lk_radial_turn(&r, dir == 0 ? 1 : -2);
      for (i = 0; i < n; i++) {
        const int wanted = dir == 0 ? i : n - 1 - i;
        const int got = lk_radial_select(&r, wanted);
        tries += 1;
        if (got == wanted && lk_radial_selection(&r) == wanted)
          ok += 1;
        else
          printf("FAIL n=%d select(%d) -> %d (model %d)\n", n, wanted, got,
                 lk_radial_selection(&r));
      }
    }
    printf("RDLSEL n=%2d selects=%3d exact=%3d\n", n, tries, ok);
    CHECK(ok == tries, "lk_radial_select lands on the index it was given");

    /* Refusal, not clamp. */
    {
      const int before = lk_radial_selection(&r);
      CHECK(lk_radial_select(&r, -1) == before,
            "select(-1) returns the current selection");
      CHECK(lk_radial_select(&r, n) == before,
            "select(n) returns the current selection");
      CHECK(lk_radial_selection(&r) == before,
            "an out-of-range index moves nothing");
      CHECK(lk_radial_select(&r, n + 100) == before,
            "a wild index is a refusal too");
    }
  }

  /* THE PICTURE FOLLOWS THE INDEX (see the gate comment, claim 3). The
   * accent is read through the NAMED system colour (LK_TOKEN_SELECTION), not
   * off the struct fields, so this gate and the Look page's `selection` role
   * are provably the same slot (leafos_core.h LK_TOKEN_*). Since the sp_rays
   * ring the accent is a SUBSET of the owned pixels — gaps, spikes and the
   * spike annulus belong to no sector — so the claim is one direction only:
   * every accent pixel is owned by the selected index, and every owned
   * pixel that is NOT accent is ornament (annulus, or within 2.62 deg of a
   * boundary). */
  for (n = LK_RADIAL_ITEM_MIN; n <= LK_RADIAL_ITEM_MAX; n += 5) {
    const uint32_t sel_row = lk_tokens_get(c, LK_TOKEN_SELECTION);
    const uint8_t ar = (uint8_t)(sel_row >> 24);
    const uint8_t ag = (uint8_t)((sel_row >> 16) & 0xFFu);
    const uint8_t ab = (uint8_t)((sel_row >> 8) & 0xFFu);
    lk_radial_init(&r, n);
    lk_radial_labels(&r, g_labels, 16);
    for (i = 0; i < n; i++) {
      int x, y, bad = 0, painted = 0;
      (void)lk_radial_select(&r, i);
      clear_work(c);
      (void)lk_radial_fill_sectors(c, &r, -1, 255);
      for (y = 0; y < LK_COLOR_H; y++) {
        for (x = 0; x < LK_COLOR_W; x++) {
          const uint8_t *q;
          int accent, owned;
          if (!in_item_band(x, y))
            continue;
          q = px(c, x, y);
          accent = q[0] == blend_ch(ar, 255) && q[1] == blend_ch(ag, 255) &&
                   q[2] == blend_ch(ab, 255);
          owned = lk_radial_sector_at(&r, x, y) == i;
          if (accent)
            painted += 1;
          if (accent && !owned)
            bad += 1;
          if (!accent && owned) {
            /* Owned but not accent: ornament or it is a defect. */
            int64_t cross = 0;
            int r2 = 0;
            int ray = gate_nearest_ray(&r, n, x, y, &cross, &r2);
            int orn = r2 <= LK_RADIAL_SLICE_IN * LK_RADIAL_SLICE_IN;
            if (!orn && ray >= 0 &&
                cross * cross <= (int64_t)r2 * 3000 * 3000)
              orn = 1;
            if (!orn)
              bad += 1;
          }
        }
      }
      if (bad != 0 || painted == 0) {
        printf("FAIL n=%d sel=%d: %d pixels disagree with the sector owner, "
               "%d accent px\n",
               n, i, bad, painted);
        g_failures += 1;
      }
    }
    printf("RDLSELPIC n=%2d accent==owner for every index\n", n);
  }
  return g_failures;
}

/* ── gate: radial-cover-hub ───────────────────────────────────────────────
 *
 * THE MEDALLION PIPELINE (RADIAL_OS.md §10.2): the bound cover is
 * AREA-AVERAGED (box filter, integer) down to the medallion's own 2r
 * resolution at bind time and stored UNDITHERED at RGB444; the rotating draw
 * quantises each texel at the DESTINATION pixel it lands on. So this gate
 * measures the averaging, not a crop and not a point sample. Four claims, each
 * read out of the work buffer:
 *
 *  1. every snapshot texel is its source box averaged in expanded RGB888
 *     (rounded half up) and stored at four bits per channel — recomputed HERE
 *     from the source bytes, so the gate never asks the renderer what it
 *     meant — and the averaged snapshot is NOT the point sample
 *     (`crop_diff` counts the texels the average moved);
 *  2. the boxes reach BOTH EDGES: the first/last column and row are all
 *     inside the snapshot (a crop's span is [mid-r .. mid+r]), and the rim
 *     pixels average the edge boxes;
 *  3. every pixel OUTSIDE the medallion radius is untouched (the clip is
 *     the circle, not its bounding box — the rim ring at r+1..r+2 is the
 *     one deliberate exception, pinned SELECTION);
 *  4. the unbound core still paints the near-base DISC (the fallback is
 *     proven, not assumed), and the DISC wash is gone when a cover is bound.
 *
 * AND THE DITHER IS THE PANEL'S: the frame comparison in 2b decodes the texel
 * by hand and applies lk_color_quant_px at (x, y) — the DESTINATION — not at
 * (u, v). A tree that dithered at snapshot coordinates cannot satisfy it.
 *
 * A human-visible picture is checked too: a MARKED cover (white border, black
 * cross, four quadrant colours) must show its border AT the medallion's rim
 * and its quadrants in the medallion's quadrants — that is "the whole image
 * in the medallion" as a measurement, and it is the frame the PPM shows.
 *
 * It writes a PPM of the composed HOME frame (marked cover + all three bands)
 * to $LEAFOS_COVER_HUB_PPM or /tmp/leafos-home-cover.ppm.
 */
static uint8_t g_cover[LK_COLOR_W * LK_COLOR_H]; /* the mapping proof */
static uint8_t g_album[LK_COLOR_W * LK_COLOR_H]; /* the picture */

/* draw.c's documented mapping, restated independently: destination index d
 * (0..2r) of a source axis n texels wide. Edge to edge: d == 0 is texel 0,
 * d == 2r is texel n-1. */
static int hub_texel(int d, int den, int n) {
  return (int)(((int64_t)d * (int64_t)(n - 1)) / (int64_t)den);
}

static void write_ppm(const char *path, const lk_core *c) {
  FILE *f = fopen(path, "wb");
  int x, y;
  if (f == 0)
    return;
  fprintf(f, "P6\n%d %d\n255\n", LK_COLOR_W, LK_COLOR_H);
  for (y = 0; y < LK_COLOR_H; y++)
    for (x = 0; x < LK_COLOR_W; x++)
      fwrite(px(c, x, y), 1u, 3u, f);
  fclose(f);
}

/* Byte equality of a work-buffer pixel against a source RGB222 byte, through
 * the same quantise the panel uses (c_image's own decode). */
static int is_texel(const uint8_t *got, uint8_t texel) {
  const lk_rgba want = lk_rgba_from222(texel, (uint8_t)255u);
  return got[0] == want.r && got[1] == want.g && got[2] == want.b;
}

/* The medallion snapshot's texel (u, v), decoded BY HAND: it is UNDITHERED
 * RGB444, two bytes per texel, `(g << 4) | b` then `r` (the pica wire's byte
 * order), each nibble * 17. Deliberately not lk_image_at: this gate restates
 * the format from leafos_core.h's contract, so a snapshot that grew a second
 * representation would fail here rather than agree with itself. */
static lk_rgba snap444(const uint8_t *snap, int u, int v) {
  const size_t at = ((size_t)v * (size_t)LK_MEDALLION_D + (size_t)u) * 2u;
  lk_rgba o;
  o.r = (uint8_t)((uint32_t)(snap[at + 1u] & 15u) * 17u);
  o.g = (uint8_t)((uint32_t)(snap[at] >> 4) * 17u);
  o.b = (uint8_t)((uint32_t)(snap[at] & 15u) * 17u);
  o.a = 255u;
  return o;
}

/* A work-buffer pixel IS the quantiser's level for channel triple `c` at THIS
 * destination pixel. The medallion quantises after the inverse rotation, so
 * the expected byte is a function of (x, y) — the panel's lattice — and this
 * restates that independently of src/radial.c. */
static int is_panel_px(const uint8_t *got, lk_rgba c, int x, int y,
                       int dither) {
  const lk_rgba want =
      lk_rgba_from222(lk_color_quant_px(c.r, c.g, c.b, x, y, dither), 255u);
  return got[0] == want.r && got[1] == want.g && got[2] == want.b;
}

static int gate_cover_hub(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  lk_radial_t r;
  lk_core *c;
  const char *ppm = getenv("LEAFOS_COVER_HUB_PPM");
  const int R = LK_RADIAL_HUB_R;
  const int den = 2 * LK_RADIAL_HUB_R;
  const int hub2 = LK_RADIAL_HUB_R * LK_RADIAL_HUB_R;
  const int mid_x = (LK_COLOR_W - 1) / 2;
  const int mid_y = (LK_COLOR_H - 1) / 2;
  int x, y, rows;
  int inside_bad = 0, outside_bad = 0, disc_bad = 0;
  int rim_bad = 0, reach_bad = 0, crop_diff = 0, album_bad = 0;
  int seen_col[LK_COLOR_W];
  int seen_row[LK_COLOR_H];
  int cols = 0, rws = 0, outer = 0;

  /* The mapping cover: neighbouring texels differ, so a shifted, flipped,
   * zoomed or transposed sample cannot be mistaken for the documented one. */
  for (y = 0; y < LK_COLOR_H; y++)
    for (x = 0; x < LK_COLOR_W; x++)
      g_cover[y * LK_COLOR_W + x] = (uint8_t)((x * 7 + y * 13 + 5) & 0x3F);

  /* The picture cover: a 3 px white border, a black cross through the middle
   * and one colour per quadrant (RGB222: red 0x30, green 0x0C, blue 0x03,
   * magenta 0x33). At 2r+1 px the whole thing is inside the hub only if the
   * hub scales; a 1:1 crop shows its middle and nothing else. */
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      uint8_t v;
      if (x < 3 || x >= LK_COLOR_W - 3 || y < 3 || y >= LK_COLOR_H - 3)
        v = 0x3F;
      else if (x - LK_COLOR_W / 2 <= 1 && LK_COLOR_W / 2 - x <= 1)
        v = 0x00;
      else if (y - LK_COLOR_H / 2 <= 1 && LK_COLOR_H / 2 - y <= 1)
        v = 0x00;
      else if (x < LK_COLOR_W / 2)
        v = y < LK_COLOR_H / 2 ? 0x30 : 0x0C;
      else
        v = y < LK_COLOR_H / 2 ? 0x03 : 0x33;
      g_album[y * LK_COLOR_W + x] = v;
    }
  }

  build_font();
  c = fresh_n(arena, &r, 3);
  if (c == 0)
    return 1;
  /* The real composition carries labels; bind the synthetic face so the PPM
   * below is the frame a human would see, not a bare ring. */
  lk_text_bind_metrics(c, &g_font);
  CHECK(lk_text_bind_atlas(c, g_atlas, RATLAS_W, RATLAS_H) != 0, "atlas binds");
  settle(&r);

  /* 1. UNBOUND: the hub is the disc (+ label), i.e. NOT a cover texel. */
  clear_work(c);
  lk_radial_draw(c, &r, LK_RADIAL_BAND_HUB);
  if (is_texel(px(c, LK_RADIAL_CX, LK_RADIAL_CY),
               g_cover[mid_y * LK_COLOR_W + mid_x]) ||
      is_texel(px(c, LK_RADIAL_CX, LK_RADIAL_CY),
               g_album[mid_y * LK_COLOR_W + mid_x]))
    disc_bad += 1; /* the cover leaked in with nothing bound */

  /* 2. BOUND, through the RADIAL path (the wiring), not just the verb. The
   * bind area-averaged the source into the 176x176 snapshot; the draw only
   * rotated it (tick 0 here, so the angle is 0 and dest(dx,dy) reads snapshot
   * texel (88+dx, 88+dy)). Both halves are measured: the snapshot against
   * an independent box-average recompute, and the frame against the
   * snapshot. */
  lk_cover_bind(c, g_cover, LK_COLOR_W, LK_COLOR_H);
  for (x = 0; x < LK_COLOR_W; x++)
    seen_col[x] = 0;
  for (y = 0; y < LK_COLOR_H; y++)
    seen_row[y] = 0;
  /* 2a. The snapshot, recomputed HERE: each texel is its source box averaged
   * in expanded RGB888 (rounded half up) and stored at four bits per channel,
   * UNDITHERED — the contract draw.c documents, restated from the source
   * bytes. A tree that quantised to the panel at (u, v) again cannot pass. */
  {
    const uint8_t *snap = lk_med_small(c);
    int u, v;
    if (snap == 0)
      inside_bad += 1;
    else {
      for (v = 0; v < LK_MEDALLION_D; v++) {
        const int64_t y0 = (int64_t)v * LK_COLOR_H / LK_MEDALLION_D;
        const int64_t y1 = (int64_t)(v + 1) * LK_COLOR_H / LK_MEDALLION_D;
        for (u = 0; u < LK_MEDALLION_D; u++) {
          const int64_t x0 = (int64_t)u * LK_COLOR_W / LK_MEDALLION_D;
          const int64_t x1 = (int64_t)(u + 1) * LK_COLOR_W / LK_MEDALLION_D;
          int64_t sr = 0, sg = 0, sb = 0, n = 0, yy, xx;
          uint32_t r4, g4, b4;
          int nu, nv;
          for (yy = y0; yy < y1; yy++) {
            for (xx = x0; xx < x1; xx++) {
              const uint8_t s =
                  g_cover[(size_t)yy * LK_COLOR_W + (size_t)xx];
              sr += (int64_t)(((uint32_t)(s >> 4) & 3u) * 85u);
              sg += (int64_t)(((uint32_t)(s >> 2) & 3u) * 85u);
              sb += (int64_t)(((uint32_t)s & 3u) * 85u);
              n += 1;
              seen_col[xx] = 1;
              seen_row[yy] = 1;
            }
          }
          if (n <= 0)
            continue;
          /* The average, then the snapshot's own store: nearest 4-bit value,
           * ((ch + 8) / 17) — the inverse of nibble * 17, the same rule
           * lk_image_put applies (leafos_image.h). */
          r4 = (uint32_t)(((sr + n / 2) / n + 8) / 17);
          g4 = (uint32_t)(((sg + n / 2) / n + 8) / 17);
          b4 = (uint32_t)(((sb + n / 2) / n + 8) / 17);
          if (snap[((size_t)v * LK_MEDALLION_D + (size_t)u) * 2u] !=
                  (uint8_t)((g4 << 4) | b4) ||
              snap[((size_t)v * LK_MEDALLION_D + (size_t)u) * 2u + 1u] !=
                  (uint8_t)r4)
            inside_bad += 1;
          /* What a POINT sample would have carried instead: the nearest
           * source texel, in the snapshot's own depth (a 2-bit level l is
           * nibble 5*l, because l * 85 rounds to that under (ch + 8) / 17).
           * Every texel where the two differ is a texel the average moved. */
          nu = (int)((int64_t)u * (LK_COLOR_W - 1) + (LK_MEDALLION_D - 1) / 2) /
               (LK_MEDALLION_D - 1);
          nv = (int)((int64_t)v * (LK_COLOR_H - 1) + (LK_MEDALLION_D - 1) / 2) /
               (LK_MEDALLION_D - 1);
          {
            const uint8_t ps = g_cover[nv * LK_COLOR_W + nu];
            if (r4 != (uint32_t)(((ps >> 4) & 3u) * 5u) ||
                g4 != (uint32_t)(((ps >> 2) & 3u) * 5u) ||
                b4 != (uint32_t)((ps & 3u) * 5u))
              crop_diff += 1;
          }
        }
      }
    }
  }
  /* 2b. The draw reads the snapshot and QUANTISES AT THE DESTINATION: at
   * angle 0 dest(dx,dy) reads texel (88+dx, 88+dy) and the work pixel is that
   * texel's RGB444 decoded and quantised at (x, y) — the panel coordinate.
   * The destination square is 2r+1 wide for 2r texels, so the extreme rim
   * shares the last texel — the same clamp the sampler applies (radial.c),
   * restated here. */
  clear_work(c);
  lk_radial_draw(c, &r, LK_RADIAL_BAND_HUB);
  {
    const uint8_t *snap = lk_med_small(c);
    const int dith = (c->reg.tokens.dither != 0) ? 1 : 0;
    if (snap == 0)
      inside_bad += 1;
    else {
      for (y = 0; y < LK_COLOR_H; y++) {
        for (x = 0; x < LK_COLOR_W; x++) {
          const int dx = x - LK_RADIAL_CX;
          const int dy = y - LK_RADIAL_CY;
          const int r2 = dx * dx + dy * dy;
          const uint8_t *got = px(c, x, y);
          int uu, vv;
          if (r2 > hub2) {
            /* The medallion rim (r 89..90, SELECTION) edges the art; only
             * past it must the plane be the clear colour. */
            if (r2 <= (R + 2) * (R + 2)) {
              const uint8_t ar = (uint8_t)c->reg.tokens.ac_r;
              const uint8_t ag = (uint8_t)c->reg.tokens.ac_g;
              const uint8_t ab = (uint8_t)c->reg.tokens.ac_b;
              if (got[0] != ar || got[1] != ag || got[2] != ab)
                rim_bad += 1;
              continue;
            }
            /* Only the hub band was drawn, so everything outside it is the
             * clear colour. */
            if (got[0] != 0u || got[1] != 0u || got[2] != 0u)
              outside_bad += 1;
            continue;
          }
          uu = dx + R > LK_MEDALLION_D - 1 ? LK_MEDALLION_D - 1 : dx + R;
          vv = dy + R > LK_MEDALLION_D - 1 ? LK_MEDALLION_D - 1 : dy + R;
          if (uu < 0)
            uu = 0;
          if (vv < 0)
            vv = 0;
          if (!is_panel_px(got, snap444(snap, uu, vv), x, y, dith))
            inside_bad += 1;
        }
      }
    }
  }
  for (x = 0; x < LK_COLOR_W; x++) {
    cols += seen_col[x] != 0 ? 1 : 0;
    /* A 1:1 centre crop can only ever show source columns
     * [mid-r .. mid+r]; the averaged snapshot reaches outside that window. */
    if (seen_col[x] != 0 && (x - LK_COLOR_W / 2 > R || LK_COLOR_W / 2 - x > R))
      outer += 1;
  }
  for (y = 0; y < LK_COLOR_H; y++) {
    rws += seen_row[y] != 0 ? 1 : 0;
    if (seen_row[y] != 0 && (y - LK_COLOR_H / 2 > R || LK_COLOR_H / 2 - y > R))
      outer += 1;
  }

  /* The averaged span is the WHOLE source square: the cover's first and last
   * column and first and last row are all inside the snapshot. That is the
   * averaging claim — a crop's span is [mid-r .. mid+r] on both axes. */
  if (seen_col[0] == 0 || seen_col[LK_COLOR_W - 1] == 0 ||
      seen_row[0] == 0 || seen_row[LK_COLOR_H - 1] == 0)
    reach_bad += 1;
  if (outer == 0)
    reach_bad += 1;

  /* The four rim pixels average the cover's first/last columns and rows
   * (the 240 -> 176 edge boxes straddle the border), and the centre averages
   * the middle — the edge is reachable, not cropped away. */
  {
    struct {
      int x, y, u, v, edge;
    } probes[5];
    const uint8_t *snap = lk_med_small(c);
    int p;
    probes[0].x = LK_RADIAL_CX - R;
    probes[0].y = LK_RADIAL_CY;
    probes[0].u = 0;
    probes[0].v = LK_MEDALLION_R;
    probes[0].edge = 0;
    probes[1].x = LK_RADIAL_CX + R;
    probes[1].y = LK_RADIAL_CY;
    probes[1].u = LK_MEDALLION_D - 1;
    probes[1].v = LK_MEDALLION_R;
    probes[1].edge = LK_COLOR_W - 1;
    probes[2].x = LK_RADIAL_CX;
    probes[2].y = LK_RADIAL_CY - R;
    probes[2].u = LK_MEDALLION_R;
    probes[2].v = 0;
    probes[2].edge = 0;
    probes[3].x = LK_RADIAL_CX;
    probes[3].y = LK_RADIAL_CY + R;
    probes[3].u = LK_MEDALLION_R;
    probes[3].v = LK_MEDALLION_D - 1;
    probes[3].edge = LK_COLOR_H - 1;
    probes[4].x = LK_RADIAL_CX;
    probes[4].y = LK_RADIAL_CY;
    probes[4].u = LK_MEDALLION_R;
    probes[4].v = LK_MEDALLION_R;
    probes[4].edge = -1;
    for (p = 0; p < 5; p++) {
      if (snap == 0 ||
          !is_panel_px(px(c, probes[p].x, probes[p].y),
                       snap444(snap, probes[p].u, probes[p].v), probes[p].x,
                       probes[p].y, (c->reg.tokens.dither != 0) ? 1 : 0))
        rim_bad += 1;
    }
    printf("RDLHUB rim l=%d r=%d t=%d b=%d c=%d\n", probes[0].edge,
           probes[1].edge, probes[2].edge, probes[3].edge, probes[4].edge);
  }

  CHECK(inside_bad == 0,
        "every snapshot texel is its source box averaged at RGB444, and every "
        "hub pixel is that texel quantised at its DESTINATION pixel");
  CHECK(outside_bad == 0, "the hub circle clips; its bounding box does not");
  CHECK(reach_bad == 0,
        "the averaged span is the whole cover (first/last row and column), "
        "and it reaches source texels a 1:1 crop could not");
  CHECK(crop_diff > 0, "the averaged snapshot is NOT the point sample");
  CHECK(rim_bad == 0, "the rim ring is SELECTION and the edge pixels are the cover's edge");
  CHECK(disc_bad == 0, "no cover, no scale: the unbound hub is still the disc");

  /* 3. THE MARKED COVER: the border is at the rim, the quadrants are in the
   * hub's quadrants — the whole image, not a zoom. */
  lk_cover_bind(c, g_album, LK_COLOR_W, LK_COLOR_H);
  clear_work(c);
  lk_radial_draw(c, &r, LK_RADIAL_BAND_HUB);
  {
    struct {
      int x, y;
    } quad[4];
    quad[0].x = LK_RADIAL_CX - 20;
    quad[0].y = LK_RADIAL_CY - 20;
    quad[1].x = LK_RADIAL_CX + 20;
    quad[1].y = LK_RADIAL_CY - 20;
    quad[2].x = LK_RADIAL_CX - 20;
    quad[2].y = LK_RADIAL_CY + 20;
    quad[3].x = LK_RADIAL_CX + 20;
    quad[3].y = LK_RADIAL_CY + 20;
    int k;
    /* White border at all four rim points. */
    if (!is_texel(px(c, LK_RADIAL_CX - R, LK_RADIAL_CY), 0x3F) ||
        !is_texel(px(c, LK_RADIAL_CX + R, LK_RADIAL_CY), 0x3F) ||
        !is_texel(px(c, LK_RADIAL_CX, LK_RADIAL_CY - R), 0x3F) ||
        !is_texel(px(c, LK_RADIAL_CX, LK_RADIAL_CY + R), 0x3F))
      album_bad += 1;
    /* Each hub quadrant carries its source quadrant's colour. */
    if (!is_texel(px(c, quad[0].x, quad[0].y), 0x30) || /* red    */
        !is_texel(px(c, quad[1].x, quad[1].y), 0x03) || /* blue   */
        !is_texel(px(c, quad[2].x, quad[2].y), 0x0C) || /* green  */
        !is_texel(px(c, quad[3].x, quad[3].y), 0x33))   /* magenta*/
      album_bad += 1;
    /* And the cross is still the middle of the hub, not the middle of a
     * crop's window. */
    for (k = 0; k < 2; k++) {
      const int hx = k == 0 ? LK_RADIAL_CX - 6 : LK_RADIAL_CX + 6;
      if (!is_texel(px(c, hx, LK_RADIAL_CY), 0x00))
        album_bad += 1;
    }
  }
  CHECK(album_bad == 0, "the marked cover shows border, quadrants and cross");

  /* The draw verb's own contract: one painted row per hub row, 2r+1 of them. */
  rows = lk_cover_blit_hub(c, LK_RADIAL_CX, LK_RADIAL_CY, R);
  CHECK(rows == R * 2 + 1, "one painted span per hub row");
  /* The medallion radius reuses this verb at LK_PLAYING_COVER_R (88): same
   * mapping, so the radius is pinned here rather than trusted. 177 rows;
   * the centre is the source's centre texel and the rim is its last column
   * — the two probes a crop could not pass. */
  {
    const int pr = LK_PLAYING_COVER_R;
    const int pden = 2 * LK_PLAYING_COVER_R;
    int prow;
    lk_cover_bind(c, g_cover, LK_COLOR_W, LK_COLOR_H);
    clear_work(c);
    prow = lk_cover_blit_hub(c, LK_RADIAL_CX, LK_RADIAL_CY, pr);
    CHECK(prow == pr * 2 + 1, "the medallion radius paints 177 rows");
    CHECK(is_texel(px(c, LK_RADIAL_CX, LK_RADIAL_CY),
                   g_cover[119 * LK_COLOR_W + 119]),
          "r=88 centre is the source's centre texel");
    CHECK(hub_texel(2 * pr, pden, LK_COLOR_W) == LK_COLOR_W - 1,
          "the r=88 mapping reaches the last column");
    CHECK(is_texel(px(c, LK_RADIAL_CX + pr, LK_RADIAL_CY),
                   g_cover[119 * LK_COLOR_W + (LK_COLOR_W - 1)]),
          "r=88 rim is the source's last column");
    printf("RDLHUB playing_r=%d rows=%d\n", pr, prow);
  }
  /* Degenerate arguments draw nothing (and mark nothing). */
  CHECK(lk_cover_blit_hub(c, LK_RADIAL_CX, LK_RADIAL_CY, 0) == 0,
        "r = 0 draws nothing");
  CHECK(lk_cover_blit_hub(0, 0, 0, R) == 0, "a NULL core draws nothing");
  /* A hub entirely off the panel paints nothing either. */
  CHECK(lk_cover_blit_hub(c, -3 * LK_COLOR_W, LK_RADIAL_CY, R) == 0,
        "a hub off the panel draws nothing");

  printf("RDLHUB rows=%d (want %d) inside_bad=%d outside_bad=%d rim_bad=%d\n",
         rows, R * 2 + 1, inside_bad, outside_bad, rim_bad);
  printf("RDLHUB scale src_cols=%d src_rows=%d span=0..%d/0..%d "
         "outside_crop_window=%d crop_diff=%d album_bad=%d den=%d\n",
         cols, rws, LK_COLOR_W - 1, LK_COLOR_H - 1, outer, crop_diff, album_bad,
         den);
  CHECK(outer > 0, "the hub shows source texels outside the 1:1 crop window");

  /* 2c. THE DITHER PHASE IS THE PANEL'S, NOT THE ART'S — the property the
   * pipeline exists for, on the ROTATED path. The SAME art is drawn at two
   * KNOWN angles (the core's own 1 Hz step: angle 0, then a quarter turn =
   * 960 ticks = 16384 BAM), and every medallion pixel of BOTH frames is
   * compared against this gate's own restatement of the documented map:
   * inverse-rotate (dx, dy) by the angle, clamp into the snapshot, decode the
   * RGB444 texel, and quantise ONCE at the DESTINATION pixel (x, y).
   *
   * Three measurements keep it falsifiable rather than self-fulfilling:
   *   - art_diff > 0: the two frames are NOT identical, so the walk really
   *     rotated (the art is horizontal stripes, vertical after a quarter turn);
   *   - cell_diff > 0: at some destination pixel the per-cell decision
   *     quantise(texel, u, v) — what the snapshot used to STORE — differs from
   *     the panel one quantise(texel, x, y), and the frame carries the panel
   *     one. The old ordering cannot produce these two together;
   *   - same_diff == 0 with same_texel > 0: where the two angles happen to read
   *     the SAME texel value — stripes make that common — the two frames carry
   *     the same byte, so the pattern did not move with the art.
   *
   * A flat-stripe cover is the art because it is non-trivial under rotation
   * and its box averages are NOT all exact panel levels (a two-row box is
   * (0,255,255)+(0,0,0) halved = (0,127,127)), which is what makes the dither
   * decision observable at all: an exact level snaps identically in every
   * Bayer cell and would prove nothing. */
  {
    static uint8_t arn[LK_CORE_ARENA_BYTES];
    static uint8_t stripes[LK_COLOR_W * LK_COLOR_H];
    static uint16_t texel0[LK_COLOR_W * LK_COLOR_H];
    static uint8_t work0[LK_COLOR_WORK_BYTES];
    lk_core *p = lk_init(arn, sizeof(arn), 0);
    const int dth = 1;
    const int32_t q = (int32_t)LK_TURN / 4; /* a quarter turn, 16384 BAM */
    int32_t sn0 = 0, cs0 = 0, sn1 = 0, cs1 = 0;
    const uint8_t *snap;
    int i;
    int bad0 = 0, bad1 = 0, cell_diff = 0, same_texel = 0, same_diff = 0;
    int art_diff = 0;

    CHECK(p != 0, "(c) arena init for the dither-phase proof");
    for (i = 0; i < (int)sizeof(stripes); i++)
      stripes[i] = (uint8_t)((((i / LK_COLOR_W) & 1) != 0) ? 0x1Fu : 0x00u);
    if (p != 0) {
      lk_cover_bind(p, stripes, LK_COLOR_W, LK_COLOR_H);
      snap = lk_med_small(p);
      CHECK(snap != 0, "(c) the stripe cover has a snapshot");
      CHECK(lk_medallion_angle(p) == 0, "(c) the proof starts at angle 0");
      lk_bam_sincos(0, &sn0, &cs0);
      clear_work(p);
      CHECK(lk_radial_blit_medallion(p, snap, LK_RADIAL_CX, LK_RADIAL_CY,
                                     (int)LK_MEDALLION_R) ==
                LK_MEDALLION_D + 1,
            "(c) the angle-0 medallion draws its 2r+1 rows");
      memcpy(work0, p->cc.work, sizeof(work0));
      for (i = 0; i < LK_COLOR_W * LK_COLOR_H; i++) {
        const int x = i % LK_COLOR_W;
        const int y = i / LK_COLOR_W;
        const int dx = x - LK_RADIAL_CX;
        const int dy = y - LK_RADIAL_CY;
        int64_t u, v, rx, ry;
        if (dx * dx + dy * dy > LK_MEDALLION_R * LK_MEDALLION_R) {
          texel0[i] = 0xFFFFu; /* outside the circle: never painted */
          continue;
        }
        rx = (dx * (int64_t)cs0 + dy * (int64_t)sn0 + 32768) >> 16;
        ry = (-dx * (int64_t)sn0 + dy * (int64_t)cs0 + 32768) >> 16;
        u = rx + (int64_t)LK_MEDALLION_R;
        v = ry + (int64_t)LK_MEDALLION_R;
        if (u < 0)
          u = 0;
        else if (u > (int64_t)LK_MEDALLION_D - 1)
          u = (int64_t)LK_MEDALLION_D - 1;
        if (v < 0)
          v = 0;
        else if (v > (int64_t)LK_MEDALLION_D - 1)
          v = (int64_t)LK_MEDALLION_D - 1;
        texel0[i] = (uint16_t)(
            ((uint32_t)v * (uint32_t)LK_MEDALLION_D + (uint32_t)u));
        if (!is_panel_px(px(p, x, y), snap444(snap, (int)u, (int)v), x, y, dth))
          bad0 += 1;
        if (lk_color_quant_px(snap444(snap, (int)u, (int)v).r,
                              snap444(snap, (int)u, (int)v).g,
                              snap444(snap, (int)u, (int)v).b, (int)u, (int)v,
                              dth) !=
            lk_color_quant_px(snap444(snap, (int)u, (int)v).r,
                              snap444(snap, (int)u, (int)v).g,
                              snap444(snap, (int)u, (int)v).b, x, y, dth))
          cell_diff += 1;
      }
      CHECK(bad0 == 0,
            "(c) at angle 0 every medallion pixel is its texel quantised at "
            "the DESTINATION pixel");

      /* A KNOWN QUARTER TURN, through the core's own tick. */
      for (i = 0; i < 960; i++)
        lk_tick(p, 0, 0);
      CHECK(lk_medallion_angle(p) == q,
            "(c) 960 ticks are a quarter turn (16384 BAM)");
      lk_bam_sincos(q, &sn1, &cs1);
      clear_work(p);
      CHECK(lk_radial_blit_medallion(p, snap, LK_RADIAL_CX, LK_RADIAL_CY,
                                     (int)LK_MEDALLION_R) ==
                LK_MEDALLION_D + 1,
            "(c) the rotated medallion draws its 2r+1 rows");
      for (i = 0; i < LK_COLOR_W * LK_COLOR_H; i++) {
        const int x = i % LK_COLOR_W;
        const int y = i / LK_COLOR_W;
        const int dx = x - LK_RADIAL_CX;
        const int dy = y - LK_RADIAL_CY;
        int64_t u, v, rx, ry;
        const uint16_t at0 = texel0[i];
        uint16_t at1;
        int moved;
        if (dx * dx + dy * dy > LK_MEDALLION_R * LK_MEDALLION_R)
          continue;
        rx = (dx * (int64_t)cs1 + dy * (int64_t)sn1 + 32768) >> 16;
        ry = (-dx * (int64_t)sn1 + dy * (int64_t)cs1 + 32768) >> 16;
        u = rx + (int64_t)LK_MEDALLION_R;
        v = ry + (int64_t)LK_MEDALLION_R;
        if (u < 0)
          u = 0;
        else if (u > (int64_t)LK_MEDALLION_D - 1)
          u = (int64_t)LK_MEDALLION_D - 1;
        if (v < 0)
          v = 0;
        else if (v > (int64_t)LK_MEDALLION_D - 1)
          v = (int64_t)LK_MEDALLION_D - 1;
        at1 = (uint16_t)((uint32_t)v * (uint32_t)LK_MEDALLION_D + (uint32_t)u);
        if (!is_panel_px(px(p, x, y), snap444(snap, (int)u, (int)v), x, y, dth))
          bad1 += 1;
        if (lk_color_quant_px(snap444(snap, (int)u, (int)v).r,
                              snap444(snap, (int)u, (int)v).g,
                              snap444(snap, (int)u, (int)v).b, x, y, dth) !=
            lk_color_quant_px(snap444(snap, (int)u, (int)v).r,
                              snap444(snap, (int)u, (int)v).g,
                              snap444(snap, (int)u, (int)v).b, (int)u, (int)v,
                              dth))
          cell_diff += 1;
        moved = work0[(size_t)i * 3u] != p->cc.work[(size_t)i * 3u] ||
                work0[(size_t)i * 3u + 1u] != p->cc.work[(size_t)i * 3u + 1u] ||
                work0[(size_t)i * 3u + 2u] != p->cc.work[(size_t)i * 3u + 2u];
        if (moved)
          art_diff += 1;
        /* Do the two angles READ the same texel value at this pixel? */
        if (at0 == at1 ||
            ((uint16_t)(snap[(size_t)at0 * 2u] |
                        ((uint16_t)snap[(size_t)at0 * 2u + 1u] << 8)) ==
             (uint16_t)(snap[(size_t)at1 * 2u] |
                        ((uint16_t)snap[(size_t)at1 * 2u + 1u] << 8)))) {
          same_texel += 1;
          if (moved)
            same_diff += 1;
        }
      }
      CHECK(bad1 == 0,
            "(c) at a quarter turn every medallion pixel is STILL its texel "
            "quantised at the DESTINATION pixel");
      CHECK(art_diff > 0,
            "(c) the quarter turn really rotated the art");
      CHECK(cell_diff > 0,
            "(c) the panel-space and art-space dither decisions differ "
            "somewhere, so the frame's agreement is a choice");
      CHECK(same_texel > 0 && same_diff == 0,
            "(c) where the two angles read the same texel the frames agree "
            "byte for byte: the dither phase did not rotate with the art");
      printf("RDLHUB phase bad0=%d bad1=%d art_diff=%d cell_diff=%d "
             "same_texel=%d same_diff=%d\n",
             bad0, bad1, art_diff, cell_diff, same_texel, same_diff);
    }
  }

  /* 4. The composed frame a human looks at: the marked cover as the backdrop,
   * then the three bands over it. The hub shows the whole picture scaled. */
  clear_work(c);
  lk_radial_labels(&r, g_labels, 16);
  (void)lk_cover_blit_rows(c, 0, 0, 0, LK_COLOR_H);
  lk_radial_draw(c, &r, LK_RADIAL_BAND_ALL);
  write_ppm(ppm != 0 ? ppm : "/tmp/leafos-home-cover.ppm", c);
  printf("RDLHUB ppm=%s\n", ppm != 0 ? ppm : "/tmp/leafos-home-cover.ppm");
  return g_failures;
}

/* ── gate: radial-seam ────────────────────────────────────────────────────
 *
 * Two claims about the wrap, both at the PICTURE level as well as the model
 * level:
 *
 *  1. n detents in one direction visit every item exactly once, in order, and
 *     return to where they started — crossing the ring's seam (angle 0, which
 *     every grid boundary crosses once per revolution) skips nothing and
 *     repeats nothing.
 *  2. after each detent and the settle, the selected sector's OWN fixed
 *     bisector (at the band's mid radius) belongs to that sector. The sectors
 *     are fixed (docs/INTERACTION.md §2), so this is the geometry claim: a
 *     sweep that is off by one sector (or half of one) selects an item and
 *     paints the one next to it, and only this check sees it.
 */
static int gate_seam(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  lk_radial_t r;
  lk_core *c;
  int n;

  c = fresh_n(arena, &r, 3);
  if (c == 0)
    return 1;

  for (n = LK_RADIAL_ITEM_MIN; n <= LK_RADIAL_ITEM_MAX; n++) {
    int dir;
    for (dir = 0; dir < 2; dir++) {
      const int d = dir == 0 ? 1 : -1;
      int seen[LK_RADIAL_ITEM_MAX];
      int k;
      int start;
      for (k = 0; k < LK_RADIAL_ITEM_MAX; k++)
        seen[k] = 0;
      lk_radial_init(&r, n);
      settle(&r);
      start = lk_radial_selection(&r);
      CHECK(start == 0, "a fresh ring parks item 0");
      for (k = 0; k < n; k++) {
        const int s = lk_radial_turn(&r, d);
        int slot_owner;
        int32_t bis, sin_q16, cos_q16;
        int mx, my;
        CHECK(s >= 0 && s < n, "selection in range across the seam");
        CHECK(seen[s] == 0, "no item is selected twice in one revolution");
        seen[s] = 1;
        settle(&r);
        /* The selected sector's bisector is fixed in panel space; its mid-radius
         * point must be owned by that sector. The top slot is item 0's bisector,
         * not wherever the selection happens to be. */
        bis = lk_radial_bisector(&r, s);
        lk_bam_sincos(bis, &sin_q16, &cos_q16);
        mx = LK_RADIAL_CX +
             (int)(((int64_t)((LK_RADIAL_RING_IN + LK_RADIAL_RING_OUT) / 2) *
                        cos_q16 +
                    32768) >>
                   16);
        my = LK_RADIAL_CY +
             (int)(((int64_t)((LK_RADIAL_RING_IN + LK_RADIAL_RING_OUT) / 2) *
                        sin_q16 +
                    32768) >>
                   16);
        slot_owner = lk_radial_sector_at(&r, mx, my);
        if (slot_owner != s) {
          printf("FAIL n=%d dir=%d step=%d: selected bisector owned by %d, "
                 "selected %d\n",
                 n, d, k, slot_owner, s);
          g_failures += 1;
        }
      }
      {
        int all = 1;
        for (k = 0; k < n; k++)
          all = all && seen[k] != 0;
        CHECK(all, "a full revolution visits every item exactly once");
      }
      CHECK(lk_radial_selection(&r) == start,
            "a full revolution returns to the start");
      /* And the rendered angle stays inside one turn on every step. */
      for (k = 0; k < 4; k++) {
        const int32_t a = lk_radial_angle(&r);
        CHECK(a >= 0 && a < LK_TURN, "the ring angle is wrapped into a turn");
        (void)lk_radial_turn(&r, d);
      }
    }
  }
  printf("RDLSEAM n=%d..%d ok\n", LK_RADIAL_ITEM_MIN, LK_RADIAL_ITEM_MAX);
  return g_failures;
}

/* ── gate: radial-labels-rotated ──────────────────────────────────────────
 *
 * For each sector: its label runs must carry the sector's own run angle (the
 * bisector rotated a quarter turn, i.e. the TANGENT orientation, in BAM16 and
 * in the core's y-down frame), the runs must be laid out inside the item band,
 * and every painted pixel must be inside the aperture AND inside the band. The
 * em is varied because "does it fit" is a function of it — the numbers are
 * printed, so a count/size that does NOT fit is a measurement, not a mystery.
 */
static int gate_labels_rotated(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  static const int ems[3] = {10, 12, 16};
  lk_radial_t r;
  lk_core *c;
  int e, n;

  build_font();
  c = fresh_n(arena, &r, 3);
  if (c == 0)
    return 1;
  lk_text_bind_metrics(c, &g_font);
  CHECK(lk_text_bind_atlas(c, g_atlas, RATLAS_W, RATLAS_H) != 0, "atlas binds");

  for (e = 0; e < 3; e++) {
    for (n = LK_RADIAL_ITEM_MIN; n <= LK_RADIAL_ITEM_MAX; n++) {
      int item, ink = 0, outside_band = 0, outside_ap = 0, runs_total = 0;
      int ink_min_r2 = 1 << 30, ink_max_r2 = 0;
      int max_off_px = 0;

      lk_radial_init(&r, n);
      lk_radial_labels(&r, g_labels, 16);
      lk_radial_em(&r, ems[e]);
      settle(&r);
      clear_work(c);
      for (item = 0; item < n; item++) {
        int px0 = 0, py0 = 0;
        uint16_t ang = 0;
        uint8_t col = 0;
        int runs, i;
        int32_t bis, want;

        CHECK(lk_radial_label_pen(&r, item, &px0, &py0, &ang, &col) == 1,
              "every sector has a label pen");
        CHECK(lk_radial_draw_label(c, &r, item) > 0, "the label draws");
        runs = lk_text_run_count(c);
        runs_total += runs;
        /* The run angle: the bisector, and the bisector is the model's own
         * (SLOT + (i-1)*spacing + phi) + half a spacing. TANGENT adds a
         * quarter turn, and a run whose reading direction points leftwards is
         * flipped by half a turn so it is not upside down (RADIAL_OS.md §10).
         * This is the "wrong frame / degrees-vs-BAM" tripwire. */
        bis = lk_radial_bisector(&r, item);
        want = (bis + (int32_t)(LK_TURN / 4)) % (int32_t)LK_TURN;
        /* written out here, independently of radial.c: a reading direction of
         * (cos, sin) points leftwards iff cos < 0 iff the angle is in
         * (16384, 49152) BAM. */
        if (want > (int32_t)(LK_TURN / 4) &&
            want < (int32_t)(3 * (LK_TURN / 4)))
          want = (want + (int32_t)(LK_TURN / 2)) % (int32_t)LK_TURN;
        if ((int32_t)ang != want) {
          printf("FAIL n=%d item=%d run angle %d != bisector+90deg %d\n", n, item,
                 (int)ang, (int)want);
          g_failures += 1;
        }
        /* THE LABEL SITS ON ITS BISECTOR, not merely at its angle. The pen is
         * the anchor moved `cap` px along the run's own up-vector (radial.c
         * lk_radial_label_pen), so the pen pixel is not the anchor — but for a
         * TANGENT run that offset is RADIAL, which means the pen must still lie
         * on the bisector RAY, and inside the item band. Both are read off the
         * public API (the bisector the model reports, the pen the renderer
         * reports) and the core's own trigonometry; nothing here re-derives the
         * layout. The default mode is TANGENT (LK_RADIAL_LABEL_TANGENT); the
         * RADIAL mode deliberately anchors at the band's outer end and is
         * covered by the run-angle check above and by out_of_band below. */
        {
          int32_t bs = 0, bc = 0;
          int64_t cross, off_px;
          int pdx = px0 - LK_RADIAL_CX;
          int pdy = py0 - LK_RADIAL_CY;
          int pen_r2 = pdx * pdx + pdy * pdy;
          lk_bam_sincos(bis, &bs, &bc);
          cross = (int64_t)pdx * (int64_t)bs - (int64_t)pdy * (int64_t)bc;
          if (cross < 0)
            cross = -cross;
          off_px = cross >> 16; /* perpendicular distance, whole px */
          if (off_px > max_off_px)
            max_off_px = off_px;
          /* 4 px is the rounding budget, not a fudge: the anchor is projected
           * twice through integer truncation (polar_point, place_from) and the
           * run's up-vector through the sine table: at most 3 px measured over
           * every n and every em below. The nearest WRONG bisector is 22.5
           * degrees away at n = 16 — 40 px at the label radius — so the property
           * still separates "on its bisector" from "next to it" by 10x. */
          if (off_px > 4) {
            printf("FAIL n=%d item=%d label pen is %d px off its bisector "
                   "(pen %d,%d bisector %d)\n",
                   n, item, (int)off_px, px0, py0, (int)bis);
            g_failures += 1;
          }
          if (pen_r2 <= LK_RADIAL_RING_IN * LK_RADIAL_RING_IN ||
              pen_r2 > LK_RADIAL_RING_OUT * LK_RADIAL_RING_OUT) {
            printf("FAIL n=%d item=%d label pen (r2=%d) is not in the item "
                   "band\n",
                   n, item, pen_r2);
            g_failures += 1;
          }
        }
        for (i = 0; i < runs; i++) {
          const lk_glyph_run_t *run = &lk_text_runs(c)[i];
          if (run->angle_bam16 != ang) {
            printf("FAIL n=%d item=%d run %d angle %u != %u\n", n, item, i,
                   (unsigned)run->angle_bam16, (unsigned)ang);
            g_failures += 1;
          }
        }
      }

      /* Every painted pixel: inside the aperture, inside the item band. */
      for (int y = 0; y < LK_COLOR_H; y++) {
        for (int x = 0; x < LK_COLOR_W; x++) {
          const int dx = x - LK_RADIAL_CX;
          const int dy = y - LK_RADIAL_CY;
          const int r2 = dx * dx + dy * dy;
          if (!is_ink(c, x, y))
            continue;
          ink += 1;
          if (r2 < ink_min_r2)
            ink_min_r2 = r2;
          if (r2 > ink_max_r2)
            ink_max_r2 = r2;
          if (!in_aperture(x, y))
            outside_ap += 1;
          if (!in_item_band(x, y))
            outside_band += 1;
        }
      }
      printf("RDLLABEL n=%2d em=%2d runs=%3d ink=%4d r2=%5d..%5d "
             "out_of_band=%d out_of_aperture=%d max_pen_off=%d\n",
             n, ems[e], runs_total, ink, ink_min_r2, ink_max_r2, outside_band,
             outside_ap, max_off_px);
      CHECK(runs_total > 0, "the ring drew labels");
      CHECK(outside_ap == 0, "no label pixel leaves the aperture");
      CHECK(outside_band == 0, "every label pixel is inside the item band");
      CHECK(max_off_px <= 4,
            "every sector label's pen lies on its own bisector ray");
    }
  }
  return g_failures;
}

/* ── THE APERTURE EDGE: bare at rest, the ring only while the flash lives ─
 *
 * The composition that owns the bezel band is this one (radial.c band_bezel,
 * reached through lk_radial_draw(..., LK_RADIAL_BAND_BEZEL) — the same verb
 * tools/radialpreview composes with), so it is here that the edge's two-sided
 * claim can be measured rather than believed:
 *
 *   rest            the whole bezel annulus carries NO ink at all;
 *   flash armed     it carries ink in EVERY one of the 24 clock buckets — that
 *                   is what makes the ring a ring and not a stub, and it is
 *                   the positive control that the zero above is meaningful;
 *   flash expired   zero again, after the core's own countdown.
 *
 * A one-sided "nothing is painted there" would also be true of a flash that
 * never fired, which is why both halves are asserted. On the SHIPPED screens
 * the same annulus also holds the status band's arcs, so the shipped-side form
 * of this claim lives in tests/test_frame_golden.c (`FRAMEPROP`). */
#define RDL_EDGE_BUCKETS 24

/* Lit pixels and lit clock buckets in the bezel annulus
 * (LK_RADIAL_BEZEL_OUT +- 1), where the outline is printed. */
static int edge_buckets(const lk_core *c, int *lit_out) {
  const int lo = LK_RADIAL_BEZEL_OUT - 1;
  const int hi = LK_RADIAL_BEZEL_OUT + 1;
  uint32_t seen = 0u;
  int x, y, i, n = 0, buckets = 0;
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      int dx = x - LK_RADIAL_CX;
      int dy = y - LK_RADIAL_CY;
      int r2 = dx * dx + dy * dy;
      int clock, b;
      if (r2 < lo * lo || r2 > hi * hi)
        continue;
      if (!is_ink(c, x, y))
        continue;
      n++;
      if (dx == 0 && dy == 0)
        continue;
      clock = (int)((lk_atan2_bam((int32_t)dy, (int32_t)dx) +
                     (int32_t)(LK_TURN / 4)) &
                    (int32_t)(LK_TURN - 1));
      b = (clock * RDL_EDGE_BUCKETS) / (int)LK_TURN;
      seen |= (uint32_t)1u << (uint32_t)b;
    }
  }
  for (i = 0; i < RDL_EDGE_BUCKETS; i++)
    if ((seen & ((uint32_t)1u << (uint32_t)i)) != 0u)
      buckets++;
  if (lit_out != 0)
    *lit_out = n;
  return buckets;
}

/* ── gate: radial-frame-determinism ───────────────────────────────────────
 *
 * One state sequence, run twice from two fresh cores: the frames must be
 * byte-identical. "Same frame" is the claim; a hash over runs would let a
 * backend draw differently and still pass. The wasm half used to build a
 * separate unpublished module; it is gone, and the shipped module's
 * determinism is checked in the release lane.
 */
static int gate_frame_determinism(void) {
  static uint8_t arena_a[LK_CORE_ARENA_BYTES];
  static uint8_t arena_b[LK_CORE_ARENA_BYTES];
  lk_radial_t ra, rb;
  lk_core *ca, *cb;
  uint64_t ha[5], hb[5];
  int i;

  build_font();
  ca = fresh_n(arena_a, &ra, 8);
  cb = fresh_n(arena_b, &rb, 8);
  if (ca == 0 || cb == 0)
    return 1;
  lk_text_bind_metrics(ca, &g_font);
  CHECK(lk_text_bind_atlas(ca, g_atlas, RATLAS_W, RATLAS_H) != 0, "atlas a");
  lk_text_bind_metrics(cb, &g_font);
  CHECK(lk_text_bind_atlas(cb, g_atlas, RATLAS_W, RATLAS_H) != 0, "atlas b");

  /* The sequence: settled -> one detent, mid-damp -> settled -> index mode ->
   * two detents backwards. Nothing about it is special; it only has to be
   * IDENTICAL on both sides and to cover a moving ring, a settled ring, the
   * contextual glyph and a wrap. */
  settle(&ra);
  settle(&rb);

  ha[0] = radial_frame(ca, &ra, LK_RADIAL_BAND_ALL);
  hb[0] = radial_frame(cb, &rb, LK_RADIAL_BAND_ALL);

  (void)lk_radial_turn(&ra, 1);
  (void)lk_radial_turn(&rb, 1);
  (void)lk_radial_tick(&ra);
  (void)lk_radial_tick(&rb);
  ha[1] = radial_frame(ca, &ra, LK_RADIAL_BAND_ALL);
  hb[1] = radial_frame(cb, &rb, LK_RADIAL_BAND_ALL);

  settle(&ra);
  settle(&rb);
  ha[2] = radial_frame(ca, &ra, LK_RADIAL_BAND_ALL);
  hb[2] = radial_frame(cb, &rb, LK_RADIAL_BAND_ALL);

  lk_radial_set_index_mode(&ra, lk_radial_selection(&ra));
  lk_radial_set_index_mode(&rb, lk_radial_selection(&rb));
  ha[3] = radial_frame(ca, &ra, LK_RADIAL_BAND_ALL);
  hb[3] = radial_frame(cb, &rb, LK_RADIAL_BAND_ALL);

  lk_radial_set_index_mode(&ra, -1);
  lk_radial_set_index_mode(&rb, -1);
  (void)lk_radial_turn(&ra, -2);
  (void)lk_radial_turn(&rb, -2);
  settle(&ra);
  settle(&rb);
  ha[4] = radial_frame(ca, &ra, LK_RADIAL_BAND_ALL);
  hb[4] = radial_frame(cb, &rb, LK_RADIAL_BAND_ALL);

  for (i = 0; i < 5; i++) {
    printf("RDLDET f%d=0x%016llx\n", i, (unsigned long long)ha[i]);
    if (ha[i] != hb[i]) {
      printf("FAIL frame %d is not reproducible: 0x%016llx != 0x%016llx\n", i,
             (unsigned long long)ha[i], (unsigned long long)hb[i]);
      g_failures += 1;
    }
  }
  /* And the frames are not all the same frame (a renderer that drew nothing
   * would pass a determinism check trivially). */
  CHECK(ha[0] != ha[1], "moving the ring changes the frame");
  CHECK(ha[2] != ha[3], "index mode changes the frame");

  /* THE APERTURE EDGE, both halves (see edge_buckets above). */
  {
    int lit = 0, buckets;
    ca->flash_ticks = 0u;
    (void)radial_frame(ca, &ra, LK_RADIAL_BAND_ALL);
    buckets = edge_buckets(ca, &lit);
    printf("RDLEDGE rest lit=%d buckets=%d/%d\n", lit, buckets,
           RDL_EDGE_BUCKETS);
    CHECK(lit == 0 && buckets == 0,
          "at rest the bezel annulus is bare: the aperture edge carries no "
          "ink until something flashes");

    ca->flash_ticks = (uint16_t)LK_FLASH_TICKS;
    (void)radial_frame(ca, &ra, LK_RADIAL_BAND_ALL);
    buckets = edge_buckets(ca, &lit);
    printf("RDLEDGE flash lit=%d buckets=%d/%d ticks=%d\n", lit, buckets,
           RDL_EDGE_BUCKETS, (int)ca->flash_ticks);
    CHECK(buckets == RDL_EDGE_BUCKETS,
          "a live flash paints the WHOLE ring: the bezel annulus is lit in "
          "every clock bucket");

    while (ca->flash_ticks > 0u)
      lk_tick(ca, 0, 0);
    (void)radial_frame(ca, &ra, LK_RADIAL_BAND_ALL);
    buckets = edge_buckets(ca, &lit);
    printf("RDLEDGE expired lit=%d buckets=%d/%d\n", lit, buckets,
           RDL_EDGE_BUCKETS);
    CHECK(lit == 0 && buckets == 0,
          "when the flash countdown reaches 0 the edge is bare again");
  }
  return g_failures;
}

/* ── gate: radial-armed-flash-golden ──────────────────────────────────────
 *
 * THE GAP THIS CLOSES, MEASURED. The activation flash's visible surface is the
 * one 1 px accent ring at the bezel's outer radius (radial.c band_bezel): it
 * exists only while `flash_ticks` lives and paints nothing at rest. Until this
 * row, NOTHING in the tree pinned those pixels:
 *
 *   - radial-frame-determinism's RDLEDGE pair measures the ring's PRESENCE
 *     ("the annulus is lit in all 24 clock buckets") and never its INK, so
 *     before this row existed a trial pen migration of band_bezel —
 *     lk_pen_alpha + lk_pen_stroke + lk_pen_ring into this canvas — left
 *     ./scripts/gate.sh 105 of 105 GREEN while 47 RGB222 panel bytes moved.
 *     (The pen's colour field is RGB565 and this ink is the 8-bit SELECTION
 *     token: 80,140,255 becomes 82,142,255, and the green channel's dither
 *     threshold differs between 140 and 142.)
 *   - frame-golden-status' tap-flash check compares a LIVE core against a TWIN
 *     that carries the same moved bytes, so two cores agree with each other
 *     while both differ from what shipped. A live-vs-live comparison cannot
 *     see a move that lands on both sides.
 *
 * SO: this row arms the flash the way input.c arms it (src/input.c:436), spends
 * ONE tick through lk_tick — the countdown is in src/tick.c:176, which is the
 * only place that owns time — draws the same ALL-band frame radialpreview
 * composes, and compares the hash against a COMMITTED CONSTANT. The constant
 * is a literal here, not another core's answer, so the two halves cannot move
 * together.
 *
 * TEETH, BOTH DIRECTIONS: the armed frame must differ from the rest frame (a
 * pin that never arms would satisfy an equal-constant check by accident), the
 * ring must still be a full circle in the bezel annulus, and the pin itself is
 * what holds the ink. SEEN FAILING: radial.c band_bezel's ring ink stepped one
 * step down (LEAFOS_STYLE_ACCENT_ALPHA -> _DIM_ALPHA) leaves the two-sided
 * property and the bucket count GREEN and fails THIS pin alone — the exact
 * shape of the blind spot above; reverted, src/ carries none of it.
 */
static int gate_armed_flash_golden(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  /* The committed pin: the armed-flash frame, RGB222 240x240, FNV-1a. It is
   * still a literal — the row "radial_armed_flash" in tests/scenes_expect.c,
   * which this gate cannot compute and does not derive from another core's
   * answer; it just no longer lives inside this function. */
  const uint64_t k_pin = sce_expect_frame("radial_armed_flash");
  lk_radial_t r;
  lk_core *c;
  uint64_t h_rest;
  uint64_t h_flash;
  int lit = 0;
  int buckets;

  build_font();
  c = fresh_n(arena, &r, 8);
  if (c == 0)
    return 1;
  lk_text_bind_metrics(c, &g_font);
  CHECK(lk_text_bind_atlas(c, g_atlas, RATLAS_W, RATLAS_H) != 0, "atlas bind");

  /* The ring at rest: the flash is not armed, so band_bezel returns early and
   * the aperture edge carries no ink at all. */
  settle(&r);
  CHECK(c->flash_ticks == 0u, "a settled ring has no tap flash armed");
  h_rest = radial_frame(c, &r, LK_RADIAL_BAND_ALL);

  /* ARM: the same field input.c sets on every activation, then ONE tick of the
   * countdown — the state a tap's first real frame is drawn in. */
  c->flash_ticks = (uint16_t)LK_FLASH_TICKS;
  lk_tick(c, 0, 0);
  CHECK(c->flash_ticks == (uint16_t)(LK_FLASH_TICKS - 1),
        "one tick spends exactly one flash tick (src/tick.c:176)");
  h_flash = radial_frame(c, &r, LK_RADIAL_BAND_ALL);
  buckets = edge_buckets(c, &lit);
  printf("FLASHGOLDEN rest=0x%016llx armed=0x%016llx pin=0x%016llx "
         "lit=%d buckets=%d/%d ticks_left=%d\n",
         (unsigned long long)h_rest, (unsigned long long)h_flash,
         (unsigned long long)k_pin, lit, buckets, RDL_EDGE_BUCKETS,
         (int)c->flash_ticks);

  CHECK(h_flash != h_rest, "the armed flash moves the frame");
  CHECK(buckets == RDL_EDGE_BUCKETS,
        "the armed ring is still a full circle in the bezel annulus");
  CHECK(h_flash == k_pin,
        "the armed-flash frame is the committed pin: the ring's ink cannot "
        "move without this row going red");
  return g_failures;
}

/* ── gate: radial-budget ──────────────────────────────────────────────────
 *
 * RADIAL_OS.md §6: "the skeleton must be dirty-line aware: a selection change
 * repaints the ring band, not the hub". Measured here, not asserted by faith:
 *
 *   - a turn repaints LK_RADIAL_BAND_ITEM|BEZEL and the HUB's pixels are
 *     byte-identical afterwards (a dirty-line count alone cannot prove that:
 *     the ring spans 237 of the 240 rows, so lines are nearly useless on a
 *     round band and the PIXEL comparison is the real assertion);
 *   - a full recomposition's op and pixel counts are pinned over 20
 *     repetitions. Wall-clock cost is printed, never asserted: a shared runner
 *     measured 34.6 ms and 35.8 ms against 33.3 ms while this same
 *     deterministic work passed locally, so timing is a diagnostic here.
 */
static double now_us(void) {
  struct timespec ts;
  timespec_get(&ts, TIME_UTC);
  return (double)ts.tv_sec * 1000000.0 + (double)ts.tv_nsec / 1000.0;
}

#define FULL_FRAME_OPS 16991
#define FULL_FRAME_TOUCHED 116188

static int gate_budget(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  static uint8_t hub_before[LK_COLOR_W * LK_COLOR_H * 3];
  lk_radial_t r;
  lk_core *c;
  double t0, t1, full_us, turn_us;
  int rep, x, y, dirty_full, dirty_turn, touch_full, touch_turn, ops_full;
  int hub_diff = 0;

  build_font();
  c = fresh_n(arena, &r, 8);
  if (c == 0)
    return 1;
  lk_text_bind_metrics(c, &g_font);
  CHECK(lk_text_bind_atlas(c, g_atlas, RATLAS_W, RATLAS_H) != 0, "atlas binds");
  settle(&r);

  /* Full recomposition, 20x. */
  clear_work(c);
  t0 = now_us();
  for (rep = 0; rep < 20; rep++) {
    c_dirty_reset(&c->cc);
    c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
    lk_radial_draw(c, &r, LK_RADIAL_BAND_ALL);
  }
  t1 = now_us();
  full_us = (t1 - t0) / 20.0;
  dirty_full = c_dirty_lines(&c->cc);
  touch_full = c->cc.touched_pixels;
  ops_full = c->cc.gfx_ops;

  /* A turn: ITEM + BEZEL only, from the state the frame is already in (the
   * hub is left as the previous composition drew it). */
  memcpy(hub_before, c->cc.work, sizeof(hub_before));
  (void)lk_radial_turn(&r, 1);
  settle(&r);
  c_dirty_reset(&c->cc);
  t0 = now_us();
  for (rep = 0; rep < 20; rep++) {
    lk_radial_draw(c, &r, LK_RADIAL_BAND_ITEM | LK_RADIAL_BAND_BEZEL);
    if (rep != 19)
      c_dirty_reset(&c->cc);
  }
  t1 = now_us();
  turn_us = (t1 - t0) / 20.0;
  dirty_turn = c_dirty_lines(&c->cc);
  touch_turn = c->cc.touched_pixels;

  /* Did the hub survive the turn? Compare the hub's disc pixels, not the
   * lines: the ring crosses nearly every row. */
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      const int dx = x - LK_RADIAL_CX;
      const int dy = y - LK_RADIAL_CY;
      const size_t p = ((size_t)y * LK_COLOR_STRIDE + (size_t)x) * 3u;
      if (dx * dx + dy * dy > LK_RADIAL_HUB_R * LK_RADIAL_HUB_R)
        continue;
      if (memcmp(hub_before + p, c->cc.work + p, 3u) != 0)
        hub_diff += 1;
    }
  }

  printf("RDLBUDGET full: %.1f us/frame, dirty_lines=%d, touched=%d, "
         "gfx_ops=%d\n",
         full_us, dirty_full, touch_full, ops_full);
  printf("RDLBUDGET turn: %.1f us/frame, dirty_lines=%d, touched=%d, "
         "hub_pixels_changed=%d\n",
         turn_us, dirty_turn, touch_turn, hub_diff);
  printf("RDLBUDGET budget 33300 us (33.3 ms at 60 Hz), full frame at %.1f%% "
         "(diagnostic only)\n",
         100.0 * full_us / 33300.0);

  CHECK(ops_full == FULL_FRAME_OPS,
        "a full recomposition emits the pinned op count");
  CHECK(touch_full == FULL_FRAME_TOUCHED,
        "a full recomposition touches the pinned pixel count");
  CHECK(hub_diff == 0, "a selection change does not repaint the hub");
  CHECK(dirty_turn <= LK_COLOR_H, "a turn's dirty lines stay inside the panel");
  CHECK(dirty_turn < dirty_full || dirty_full == LK_COLOR_H,
        "a turn dirties no more lines than a full frame");
  CHECK(touch_turn < touch_full, "a turn touches fewer pixels than a full frame");

  /* Per-band cost, printed so "what each band costs" is a number. */
  {
    static const char *names[3] = {"hub", "item", "bezel"};
    unsigned masks[3] = {LK_RADIAL_BAND_HUB, LK_RADIAL_BAND_ITEM,
                         LK_RADIAL_BAND_BEZEL};
    int b;
    for (b = 0; b < 3; b++) {
      c_dirty_reset(&c->cc);
      t0 = now_us();
      for (rep = 0; rep < 50; rep++) {
        if (rep != 0)
          c_dirty_reset(&c->cc);
        lk_radial_draw(c, &r, masks[b]);
      }
      t1 = now_us();
      printf("RDLBUDGET band %-5s %.1f us, dirty_lines=%d, touched=%d, "
             "gfx_ops=%d\n",
             names[b], (t1 - t0) / 50.0, c_dirty_lines(&c->cc),
             c->cc.touched_pixels, c->cc.gfx_ops);
    }
  }
  return g_failures;
}

/* ── The wheel fixture: a real nt_wheel behind a real nt_scroll ───────────
 *
 * The staged gates drive the FULL path (absolute slider sample -> nt_wheel
 * detent edges -> nt_scroll items -> nt_polar_i selection -> index mode), not
 * the model in isolation: a gate that bypassed the conversion would not notice
 * the conversion being wrong, which is the defect RADIAL_OS.md §5's ownership
 * table exists to prevent.
 *
 * Numbers, all from the datasheet's domain rather than invented:
 *   W_PERIOD   4080 = the IQS7222A's maximum Slider Resolution (255 * 16), the
 *              largest period nautilus accepts (NT_WHEEL_MAX_PERIOD is 21845,
 *              so this is a real configuration and not the clamp).
 *   W_DETENTS  96   = one detent per grid step (NT_WHEEL_RANGE), so the steps a
 *              sample emits ARE the detents crossed and the gate can count
 *              clicks without reaching into the wheel's context.
 */
#define W_PERIOD 4080
#define W_DETENTS LK_WHEEL_RANGE

static int32_t g_pos;

static void wheel_reset_n(lk_core *c, int detents) {
  g_pos = 0;
  lk_wheel_config(c, W_PERIOD, detents, 0);
  (void)lk_wheel_sample(c, g_pos, 1); /* the press anchors here */
  (void)lk_wheel_take_detents(c);
}

static void wheel_reset(lk_core *c) { wheel_reset_n(c, W_DETENTS); }

/* The slider rate (units per tick) that makes `v_pm = velocity * 1000 / period`
 * land at or just above `pm`. Rounded UP, because that division truncates and a
 * gate that aimed at the rung exactly would sometimes test one rung lower. */
static int32_t rate_for_pm(int32_t pm) {
  return (int32_t)(((int64_t)pm * W_PERIOD + 999) / 1000);
}

/* One tick of the finger: advance the slider by `rate` units (modulo a turn,
 * which nt_wheel unwraps as a shortest arc) and return the grid steps emitted,
 * i.e. the detent clicks crossed. */
static int32_t wheel_tick(lk_core *c, int32_t rate) {
  g_pos += rate;
  if (g_pos >= W_PERIOD)
    g_pos -= W_PERIOD;
  return lk_wheel_sample(c, g_pos, rate > 0 ? 1 : 1);
}

/* A whole tick of the staged ring path: sample, let nt_scroll decide the
 * distance, let nt_polar_i move the selection, mirror the index latch. Returns
 * the steps emitted (`*steps`) and the items the ring moved (`*items`). */
static void scroll_tick(lk_core *c, lk_radial_t *r, int32_t rate,
                        int remaining, int32_t *steps, int32_t *items) {
  *steps = wheel_tick(c, rate);
  (void)lk_radial_wheel_scroll(c, r, remaining, 1u);
  /* The ITEMS the model emitted, read back from nt_scroll itself: the ring entry
   * point returns the SELECTION (like lk_radial_turn), and a gate that confused
   * the two would be measuring its own mistake. */
  *items = lk_wheel_scroll_out(c);
}

/* ── gate: radial-scroll-slow-exact ───────────────────────────────────────
 *
 * THE REGRESSION THAT MATTERS (RADIAL_OS.md §4: "one detent is one item at any
 * speed"). At a speed below the model's first rung the staged path must be the
 * identity: N detent clicks move exactly N items and the selection moves
 * exactly N places, at 3, 8, 12 and 16 items. Measured per push, not only in
 * total: a path that emitted 2 on one push and 0 on the next would sum
 * correctly and still be wrong.
 */
static int gate_scroll_slow_exact(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  static const int counts[4] = {3, 8, 12, 16};
  const int32_t rate = rate_for_pm(5); /* v_pm ~5 < the first rung (8) */
  int ci;

  build_font();
  for (ci = 0; ci < 4; ci++) {
    const int n = counts[ci];
    lk_core *c = lk_init(arena, LK_CORE_ARENA_BYTES, 0);
    lk_radial_t r;
    int32_t detents = 0, items = 0, worst = 0;
    int before, after, guard = 0;
    if (c == 0)
      return 1;
    lk_radial_init(&r, n);
    lk_radial_labels(&r, g_labels, 16);
    lk_radial_em(&r, 12);
    settle(&r);
    wheel_reset(c);
    before = lk_radial_selection(&r);
    while (detents < 9 && guard < 4000) {
      int32_t steps = 0, moved = 0;
      scroll_tick(c, &r, rate, n, &steps, &moved);
      detents += steps;
      items += moved;
      if (moved > worst)
        worst = moved;
      CHECK(moved == steps, "one detent is exactly one item at a slow speed");
      guard += 1;
    }
    after = lk_radial_selection(&r);
    printf("RDLSCROLL slow n=%2d rate=%d steps=%d items=%d worst_push=%d "
           "sel %d->%d stage=%d\n",
           n, (int)rate, (int)detents, (int)items, (int)worst, before, after,
           lk_wheel_scroll_stage(c));
    CHECK(detents == 9, "the fixture crosses the detents it means to");
    CHECK(items == 9, "9 detents move exactly 9 items at a slow speed");
    CHECK(worst == 1, "a slow push never moves more than one item");
    /* SIGN, stated rather than tolerated: pushing +spacing moves the command
     * angle up, which slides the ring DOWN by one item, so a forward detent
     * decrements `sel` (the model's own convention — nt_polar_i's
     * "item i sits at (i-1)*spacing + phi"). 9 detents are therefore -9 places. */
    CHECK(after == ((before - 9) % n + n) % n,
          "the selection moved exactly 9 places, one per detent");
    CHECK(lk_wheel_scroll_stage(c) == 0, "a slow turn stays in gear 0");
    CHECK(lk_radial_index_mode(&r) < 0, "a slow turn never enters index mode");
  }
  return g_failures;
}

/* ── gate: radial-scroll-accelerates ──────────────────────────────────────
 *
 * NT_SCROLL.md §2: content speed is the finger's speed times a gain that rises
 * with it. The claim is measured as ITEMS PER 8 DETENTS at each gear — the
 * same eight clicks, at each speed — so the number is a distance per click and
 * not a distance per second (which would also grow if the wheel were simply
 * sampled more often).
 */
static int gate_scroll_accelerates(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  int32_t items8[NT_SCROLL_STAGE_MAX + 1];
  int32_t pmof[NT_SCROLL_STAGE_MAX + 1];
  int gear;

  build_font();
  for (gear = 0; gear <= NT_SCROLL_STAGE_MAX; gear++) {
    const int32_t pm =
        gear == 0 ? 4 : (int32_t)(NT_SCROLL_ENTER_BASE_PM << (gear - 1));
    const int32_t rate = rate_for_pm(pm);
    lk_core *c = lk_init(arena, LK_CORE_ARENA_BYTES, 0);
    lk_radial_t r;
    int32_t detents = 0, items = 0;
    int i, guard = 0;
    if (c == 0)
      return 1;
    lk_radial_init(&r, 8);
    lk_radial_labels(&r, g_labels, 16);
    settle(&r);
    wheel_reset(c);
    /* Warm-up: 60 ticks. The ladder moves ONE gear per push by design, so the
     * stage must be allowed to climb before anything is measured. remaining is
     * 12 on purpose: a short ring never collapses, so this gate measures
     * DISTANCE and nothing else. */
    for (i = 0; i < 60; i++) {
      int32_t s = 0, m = 0;
      scroll_tick(c, &r, rate, 12, &s, &m);
    }
    pmof[gear] = lk_wheel_vel_pm(c);
    while (detents < 8 && guard < 20000) {
      int32_t s = 0, m = 0;
      scroll_tick(c, &r, rate, 12, &s, &m);
      detents += s;
      items += m;
      guard += 1;
    }
    /* Items per 8 detents, from the measured pair (a push can cross several
     * detents at once at speed, so the window is 8 detents ROUNDED UP and the
     * per-click distance is items/detents, never items/8). */
    items8[gear] = (int32_t)(((int64_t)items * 8) / detents);
    printf("RDLSCROLL gear %d: v_pm=%d (wanted >=%d) rate=%d units/tick, "
           "stage=%d gain=%d, %d detents -> %d items = %.2f per detent "
           "(%d per 8 detents)\n",
           gear, (int)pmof[gear], (int)pm, (int)rate, lk_wheel_scroll_stage(c),
           (int)(1 << lk_wheel_scroll_stage(c)), (int)detents, (int)items,
           (double)items / (double)detents, (int)items8[gear]);
    CHECK(lk_wheel_scroll_stage(c) == gear, "the ladder reached the gear asked for");
    CHECK(pmof[gear] >= pm, "the conversion produced the permille it aimed at");
    CHECK(detents >= 8, "the fixture crosses the 8 detents it measures");
    /* The gear applies to the DETENTS, so the emitted count is exactly
     * steps * gain with the carry empty at divisor 1 — measured, not assumed. */
    CHECK(items == (int32_t)(1 << gear) * detents,
          "one gear multiplies every detent by exactly its gain");
    /* The click cadence the same push reports (NT_SCROLL.md §5). REPORTED,
     * never played (decision 17): the numbers are printed here so the website's
     * client-side cadence can be compared with the model's, gear by gear. */
    printf("RDLSCROLL cadence gear %d: click_ticks=%d gap_pm=%d "
           "(page cadence: compare)\n",
           gear, lk_wheel_scroll_click_ticks(c),
           (int)lk_wheel_scroll_gap_pm(c));
  }
  for (gear = 1; gear <= NT_SCROLL_STAGE_MAX; gear++) {
    printf("RDLSCROLL ratio gear %d/%d = %.2f per 8 detents (%d -> %d)\n", gear,
           gear - 1, (double)items8[gear] / (double)items8[gear - 1],
           (int)items8[gear - 1], (int)items8[gear]);
    CHECK(items8[gear] > items8[gear - 1],
          "a faster spin moves strictly more items per detent");
    CHECK(items8[gear] >= 2 * items8[gear - 1],
          "each gear at least doubles the distance per detent");
  }
  CHECK(items8[NT_SCROLL_STAGE_MAX] >= 32 * items8[0],
        "the fastest spin covers 32x the slowest per click");
  return g_failures;
}

/* ── gate: radial-scroll-index-trigger ────────────────────────────────────
 *
 * RADIAL_OS.md §4: "past the index stage the item labels are replaced by one
 * large glyph: the initial of the range being crossed". Three claims, and the
 * third is the one a threshold test would fail:
 *
 *   - a FLING on a long list collapses the ring, and the glyph follows the
 *     range (it equals the selection on every tick, and more than one initial
 *     appears as the range moves);
 *   - a SLOW turn never collapses, however long the list;
 *   - a SHORT list never collapses, however fast the spin (NT_SCROLL.md §4:
 *     "a five-item menu must never collapse to a letter index — there is
 *     nothing to index").
 */
static int gate_scroll_index_trigger(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  lk_core *c;
  lk_radial_t r;
  char glyph[LK_RADIAL_INITIAL_MAX];
  int distinct = 0, g, i, mismatches = 0;

  build_font();
  c = lk_init(arena, LK_CORE_ARENA_BYTES, 0);
  if (c == 0)
    return 1;

  /* 1. THE FLING, on a list far longer than the ring. */
  lk_radial_init(&r, 8);
  lk_radial_labels(&r, g_labels, 16);
  settle(&r);
  wheel_reset(c);
  for (i = 0; i < 80; i++) {
    int32_t s = 0, m = 0;
    int g2;
    scroll_tick(c, &r, rate_for_pm(160), 200, &s, &m);
    g2 = lk_radial_index_mode(&r);
    if (lk_wheel_scroll_fast(c) != 0) {
      /* "The glyph is the initial of the range being crossed": while the ring
       * is collapsed the glyph index IS the item the range has reached. */
      if (g2 != lk_radial_selection(&r))
        mismatches += 1;
    }
  }
  g = lk_radial_index_mode(&r);
  (void)distinct;
  printf("RDLSCROLL fling: fast=%d glyph_item=%d sel=%d stage=%d\n",
         lk_wheel_scroll_fast(c), g, lk_radial_selection(&r),
         lk_wheel_scroll_stage(c));
  CHECK(lk_wheel_scroll_fast(c) != 0, "a fling on a long list latches index mode");
  CHECK(g >= 0, "the ring collapsed to one glyph");
  CHECK(mismatches == 0, "the glyph tracks the range it crosses, every tick");
  CHECK(lk_radial_initial(&r, g, glyph) > 0, "the ring can derive an initial");
  CHECK(glyph[0] == (char)('A' + (g & 15)),
        "the glyph is the ring's OWN label initial, uppercased");
  printf("RDLSCROLL glyph: item %d of 8, initial '%s'\n", g, glyph);

  /* 1b. The ASCII fold, on a label that is actually LOWERCASE. The check above
   * cannot prove it: this fixture's labels already start with a capital, so the
   * fold is a no-op and the gate passed with the ASCII uppercase step deleted —
   * found by mutating it. Latin-1 was covered and ASCII was not. */
  {
    static const char *lower[] = {"apple", "beats", "core", "disc"};
    lk_radial_t lr;
    char b[LK_RADIAL_INITIAL_MAX];
    lk_radial_init(&lr, 4);
    lk_radial_labels(&lr, lower, 4);
    CHECK(lk_radial_initial(&lr, 0, b) == 1 && b[0] == 'A',
          "a lowercase ASCII label's initial is folded to uppercase");
    CHECK(lk_radial_initial(&lr, 2, b) == 1 && b[0] == 'C',
          "every lowercase ASCII label folds, not just the first");
    printf("RDLSCROLL lowercase fold: '%s' from 'apple'\n", b);
  }

  /* 2. A SLOW TURN on the same long list: never collapses. */
  lk_radial_init(&r, 8);
  lk_radial_labels(&r, g_labels, 16);
  settle(&r);
  wheel_reset(c);
  for (i = 0; i < 300; i++) {
    int32_t s = 0, m = 0;
    scroll_tick(c, &r, rate_for_pm(4), 200, &s, &m);
  }
  printf("RDLSCROLL slow-list: fast=%d glyph=%d stage=%d\n",
         lk_wheel_scroll_fast(c), lk_radial_index_mode(&r),
         lk_wheel_scroll_stage(c));
  CHECK(lk_wheel_scroll_fast(c) == 0, "a slow turn never enters index mode");
  CHECK(lk_radial_index_mode(&r) < 0, "a slow turn keeps the ring's labels");

  /* 3. A SHORT LIST at top speed: nothing to index, so nothing collapses. */
  lk_radial_init(&r, 8);
  lk_radial_labels(&r, g_labels, 16);
  settle(&r);
  wheel_reset(c);
  for (i = 0; i < 120; i++) {
    int32_t s = 0, m = 0;
    scroll_tick(c, &r, rate_for_pm(200), 12, &s, &m);
  }
  printf("RDLSCROLL short-list: fast=%d glyph=%d stage=%d (remaining=12 < %d)\n",
         lk_wheel_scroll_fast(c), lk_radial_index_mode(&r),
         lk_wheel_scroll_stage(c), NT_SCROLL_INDEX_MIN_ITEMS);
  CHECK(lk_wheel_scroll_stage(c) >= NT_SCROLL_INDEX_STAGE,
        "the short-list case really is at top speed");
  CHECK(lk_wheel_scroll_fast(c) == 0, "a short list never collapses, even at speed");
  CHECK(lk_radial_index_mode(&r) < 0, "a short list keeps its labels");

  /* 4. NON-LETTER INITIALS are derived, not crash: digits, punctuation and a
   * symbol are one scalar each and are left as written. */
  {
    static const char odd_ber[] = {(char)0xC3, (char)0xBC, 'b', 'e', 'r', '\0'};
    static const char *const odd[3] = {"01", "#tags", odd_ber};
    lk_radial_t q;
    lk_radial_init(&q, 3);
    lk_radial_labels(&q, odd, 3);
    CHECK(lk_radial_initial(&q, 0, glyph) == 1 && glyph[0] == '0',
          "a numeric label collapses to its digit");
    CHECK(lk_radial_initial(&q, 1, glyph) == 1 && glyph[0] == '#',
          "a punctuation label collapses to its glyph");
    CHECK(lk_radial_initial(&q, 2, glyph) == 2 && glyph[0] == (char)0xC3 &&
              (unsigned char)glyph[1] == 0x9C,
          "a Latin-1 lowercase initial is folded to uppercase (u-umlaut)");
    printf("RDLSCROLL odd initials: '%s'\n", glyph);
    CHECK(lk_radial_initial(&q, 3, glyph) == 0, "an item past the table has no glyph");
    CHECK(lk_radial_initial(&q, -1, glyph) == 0, "a negative item has no glyph");
    lk_radial_labels(&q, 0, 0);
    CHECK(lk_radial_initial(&q, 0, glyph) == 0, "an unlabelled ring has no glyph");
    CHECK(lk_radial_initial(0, 0, glyph) == 0, "a NULL ring has no glyph");
  }
  return g_failures;
}

/* ── gate: radial-scroll-index-dwell ──────────────────────────────────────
 *
 * "The view does not flicker" (NT_SCROLL.md §4). A single slow sample after a
 * fling must NOT tear the ring back open, and leaving must take the dwell.
 * Measured: how many low-stage pushes index mode survives, and that it is at
 * least NT_SCROLL_INDEX_DWELL.
 */
static int gate_scroll_index_dwell(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  lk_core *c;
  lk_radial_t r;
  int i, pushes = 0;

  build_font();
  c = lk_init(arena, LK_CORE_ARENA_BYTES, 0);
  if (c == 0)
    return 1;
  lk_radial_init(&r, 8);
  lk_radial_labels(&r, g_labels, 16);
  settle(&r);
  wheel_reset(c);
  for (i = 0; i < 80; i++) {
    int32_t s = 0, m = 0;
    scroll_tick(c, &r, rate_for_pm(160), 200, &s, &m);
  }
  CHECK(lk_wheel_scroll_fast(c) != 0, "the dwell gate starts inside index mode");

  /* ONE slow sample: lift the finger (which zeroes the velocity window at once,
   * NT_WHEEL.md) and push. The stage falls by at most one gear. */
  (void)lk_wheel_sample(c, g_pos, 0);
  {
    const int32_t out = lk_radial_wheel_scroll(c, &r, 200, 1u);
    printf("RDLSCROLL dwell: after 1 slow sample fast=%d glyph=%d stage=%d "
           "items=%d\n",
           lk_wheel_scroll_fast(c), lk_radial_index_mode(&r),
           lk_wheel_scroll_stage(c), (int)out);
  }
  CHECK(lk_wheel_scroll_fast(c) != 0,
        "a single slow sample does not exit index mode (no flicker)");
  CHECK(lk_radial_index_mode(&r) >= 0, "the glyph survives the single slow sample");
  CHECK(lk_wheel_scroll_stage(c) >= NT_SCROLL_INDEX_STAGE - 1,
        "one slow sample costs at most one gear");

  /* Every push that the MODEL still reports as collapsed must still be showing
   * the glyph. This is the flicker half: a caller that decides "collapsed" from
   * a bare gear comparison tears the ring back open 3 pushes before the model
   * says it may, and the view flickers between two pictures. */
  while (lk_wheel_scroll_fast(c) != 0 && pushes < 200) {
    (void)lk_wheel_sample(c, g_pos, 0);
    (void)lk_radial_wheel_scroll(c, &r, 200, 1u);
    pushes += 1;
    if (lk_wheel_scroll_fast(c) != 0) {
      CHECK(lk_radial_index_mode(&r) >= 0,
            "the glyph stays up for every push the model calls collapsed");
    }
  }
  printf("RDLSCROLL dwell: exit after %d slow pushes at stage %d (dwell=%d)\n",
         pushes, lk_wheel_scroll_stage(c), NT_SCROLL_INDEX_DWELL);
  CHECK(lk_wheel_scroll_fast(c) == 0, "index mode does exit once the speed is gone");
  CHECK(pushes >= NT_SCROLL_INDEX_DWELL,
        "the exit takes at least the model's dwell, not one sample");
  CHECK(lk_radial_index_mode(&r) < 0, "the ring's labels come back on exit");
  return g_failures;
}

/* ── gate: radial-scroll-inert ────────────────────────────────────────────
 *
 * RADIAL_OS.md §5 / NT_SCROLL.md §1: the consumer owns the division, and `period
 * == 0` (an UNCONFIGURED wheel — nautilus is inert there) must make the WHOLE
 * staged path inert rather than divide by zero. This gate runs under the
 * host-debug preset's ASan+UBSan, so an integer division by zero on this path
 * aborts the process (UBSan's integer-divide-by-zero is part of -fsanitize=
 * undefined); the source-level check is the fallback, not the proof.
 */
static int gate_scroll_inert(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  lk_core *c;
  lk_radial_t r;
  int i, before;

  build_font();
  c = lk_init(arena, LK_CORE_ARENA_BYTES, 0);
  if (c == 0)
    return 1;
  lk_radial_init(&r, 8);
  lk_radial_labels(&r, g_labels, 16);
  settle(&r);
  /* The wheel is left UNCONFIGURED on purpose (period 0), which is also the
   * state lk_init leaves it in (NT_WHEEL_PERIOD_DEFAULT). */
  lk_wheel_config(c, 0, W_DETENTS, 0);
  before = lk_radial_selection(&r);
  g_pos = 0;
  (void)lk_wheel_sample(c, g_pos, 1);
  for (i = 0; i < 400; i++) {
    int32_t steps = 0, items = 0;
    scroll_tick(c, &r, rate_for_pm(200), 200, &steps, &items);
    CHECK(steps == 0, "an unconfigured wheel emits no steps");
    CHECK(items == 0, "an unconfigured wheel moves nothing through nt_scroll");
  }
  printf("RDLSCROLL inert: period=%d vel_pm=%d vel=%d stage=%d fast=%d "
         "glyph=%d sel %d->%d click_ticks=%d\n",
         (int)lk_wheel_period(c), (int)lk_wheel_vel_pm(c),
         (int)lk_wheel_velocity(c), lk_wheel_scroll_stage(c),
         lk_wheel_scroll_fast(c), lk_radial_index_mode(&r), before,
         lk_radial_selection(&r), lk_wheel_scroll_click_ticks(c));
  CHECK(lk_wheel_period(c) == 0, "the fixture really is unconfigured");
  CHECK(lk_wheel_vel_pm(c) == 0, "vel_pm is 0, not a division by period 0");
  CHECK(lk_radial_selection(&r) == before, "the selection did not move");
  CHECK(lk_wheel_scroll_stage(c) == 0, "the gear never left 0");
  CHECK(lk_wheel_scroll_fast(c) == 0, "index mode never latched on an inert wheel");
  CHECK(lk_radial_index_mode(&r) < 0, "the ring never collapsed on an inert wheel");
  CHECK(lk_wheel_scroll_click_ticks(c) == NT_SCROLL_CLICK_BASE,
        "the click cadence is the gear-0 cadence");
  CHECK(lk_radial_wheel_scroll(0, &r, 8, 1u) == -1, "a NULL core is refused");
  CHECK(lk_radial_wheel_scroll(c, 0, 8, 1u) == -1, "a NULL ring is refused");
  return g_failures;
}

/* ── gate: radial-scroll-budget ───────────────────────────────────────────
 *
 * RADIAL_OS.md §6/§10: "a selection change repaints the ring band, not the
 * hub". In INDEX MODE the claim gets sharper, and the honest form of it is
 * narrower than "a fling never touches the hub" — measured, then stated:
 *
 *   - every tick whose mask excludes the hub (LK_RADIAL_BAND_ITEM|BEZEL, which
 *     is the caller's policy when the glyph did not change) leaves every hub
 *     pixel BYTE-IDENTICAL. The glyph in the hub is not smeared, not half
 *     redrawn, not lost: it is simply not touched;
 *   - index mode makes the RING band cheaper, and "cheaper" is stated as WORK
 *     — the draw calls issued and the work pixels composited — not as
 *     microseconds. The suppression removes the same 12 glyph draws on every
 *     machine, so the work counts are the honest invariant: CI reported
 *     labelled 1486.9 us and index 1668.4 us — index 12.2% SLOWER — while the
 *     identical tree measures 433.6 us vs 267.1 us on the development
 *     machine. The timings are still PRINTED, as the perf trend a human
 *     watches, and they are not the verdict;
 *   - a ring-only frame's work stays under a full recomposition's, which is
 *     the work-side form of "the fling stays inside the 33.3 ms frame".
 *
 * WHY THE COUNTS AND NOT THE CLOCK: gfx_ops and touched_pixels are properties
 * of the draw path (one increment per public draw call, one per composited
 * work pixel — gyrfalcon src/ccanvas.c c_op_begin / c_span_fill), so they are
 * identical on every runner at every -O level. A microsecond comparison
 * between two loops on one machine measures the machine's noise as much as the
 * code, which is what made this gate red on CI while the behaviour it claims
 * was intact.
 *
 * WHEEL CADENCE, stated because it decides how often the hub may be redrawn:
 * this ring's staged path moves `gain` items per DETENT, so the glyph changes
 * on every tick that crosses a detent and cannot change on a tick that crosses
 * none. A gate that spun a 96-detent wheel at top gear would cross ~12 detents
 * a tick and therefore repaint the glyph every frame — true, but it would say
 * nothing about the mask. So this gate uses an 8-detent wheel (one click is a
 * 45-degree step, which is what the 2001 device's wheel was) and a finger at
 * gear 3 (the index-entry gear): a detent every ~4 ticks, so most ticks are
 * ring-only. Both facts are printed.
 */
static int gate_scroll_budget(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  static uint8_t hub_before[LK_COLOR_W * LK_COLOR_H * 3];
  static uint8_t ring_before[LK_COLOR_W * LK_COLOR_H * 3];
  lk_core *c;
  lk_radial_t r;
  double t0, t1, frame_us, ring_us, labelled_us;
  int i, x, y, hub_repaints = 0, ring_only = 0, hub_diff = 0;
  int last_glyph = -1, items_total = 0, ticks = 120;
  /* WORK, not wall-clock: the counters the verdict rides on. */
  int labelled_ops, labelled_pixels, ring_ops, ring_pixels;
  int all_ops, all_pixels, fling_ops, fling_pixels, ring_dirty;
  int band_px, item_ops;
  int ops0, pixels0;

  build_font();
  c = lk_init(arena, LK_CORE_ARENA_BYTES, 0);
  if (c == 0)
    return 1;
  lk_text_bind_metrics(c, &g_font);
  CHECK(lk_text_bind_atlas(c, g_atlas, RATLAS_W, RATLAS_H) != 0, "atlas binds");
  lk_radial_init(&r, 12);
  lk_radial_labels(&r, g_labels, 16);
  lk_radial_em(&r, 12);
  settle(&r);

  /* The LABELLED ring's own cost, as the reference the collapse is measured
   * against (radial-budget measures the same thing for a turn). */
  clear_work(c);
  c_dirty_reset(&c->cc);
  t0 = now_us();
  for (i = 0; i < 20; i++) {
    if (i != 0)
      c_dirty_reset(&c->cc);
    lk_radial_draw(c, &r, LK_RADIAL_BAND_ITEM | LK_RADIAL_BAND_BEZEL);
  }
  t1 = now_us();
  labelled_us = (t1 - t0) / 20.0;
  /* c_dirty_reset zeroes both work counters (gyrfalcon ccanvas.c), so after
   * the loop they hold ONE labelled ring-band draw's work. */
  labelled_ops = c->cc.gfx_ops;
  labelled_pixels = c->cc.touched_pixels;

  wheel_reset_n(c, 8);
  clear_work(c);
  lk_radial_draw(c, &r, LK_RADIAL_BAND_ALL);
  ops0 = c->cc.gfx_ops;
  pixels0 = c->cc.touched_pixels;

  t0 = now_us();
  for (i = 0; i < ticks; i++) {
    int32_t s = 0, m = 0;
    int glyph;
    unsigned bands;
    scroll_tick(c, &r, rate_for_pm(40), 200, &s, &m);
    items_total += m;
    glyph = lk_radial_index_mode(&r);
    /* The caller's mask: the hub is in the frame only when the thing it shows
     * changed — the same policy radial-budget states for the hub's label. */
    bands = (glyph == last_glyph || glyph < 0)
                ? (LK_RADIAL_BAND_ITEM | LK_RADIAL_BAND_BEZEL)
                : (unsigned)LK_RADIAL_BAND_ALL;
    if ((bands & LK_RADIAL_BAND_HUB) != 0u) {
      hub_repaints += 1;
      lk_radial_draw(c, &r, bands);
      last_glyph = glyph;
      continue;
    }
    ring_only += 1;
    memcpy(hub_before, c->cc.work, sizeof(hub_before));
    lk_radial_draw(c, &r, bands);
    for (y = 0; y < LK_COLOR_H; y++) {
      for (x = 0; x < LK_COLOR_W; x++) {
        const int dx = x - LK_RADIAL_CX;
        const int dy = y - LK_RADIAL_CY;
        const size_t p = ((size_t)y * LK_COLOR_STRIDE + (size_t)x) * 3u;
        if (dx * dx + dy * dy > LK_RADIAL_HUB_R * LK_RADIAL_HUB_R)
          continue;
        if (memcmp(hub_before + p, c->cc.work + p, 3u) != 0)
          hub_diff += 1;
      }
    }
  }
  t1 = now_us();
  frame_us = (t1 - t0) / ticks;
  fling_ops = c->cc.gfx_ops - ops0;
  fling_pixels = c->cc.touched_pixels - pixels0;
  CHECK(lk_radial_index_mode(&r) >= 0, "the spin ended in index mode");

  /* The ring band alone in index mode: the cheapest the ring ever gets. */
  memcpy(ring_before, c->cc.work, sizeof(ring_before));
  c_dirty_reset(&c->cc);
  t0 = now_us();
  for (i = 0; i < 50; i++) {
    if (i != 0)
      c_dirty_reset(&c->cc);
    lk_radial_draw(c, &r, LK_RADIAL_BAND_ITEM | LK_RADIAL_BAND_BEZEL);
  }
  t1 = now_us();
  ring_us = (t1 - t0) / 50.0;
  ring_ops = c->cc.gfx_ops;
  ring_pixels = c->cc.touched_pixels;
  ring_dirty = c_dirty_lines(&c->cc);
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      const int dx = x - LK_RADIAL_CX;
      const int dy = y - LK_RADIAL_CY;
      const size_t p = ((size_t)y * LK_COLOR_STRIDE + (size_t)x) * 3u;
      if (dx * dx + dy * dy > LK_RADIAL_HUB_R * LK_RADIAL_HUB_R)
        continue;
      if (memcmp(ring_before + p, c->cc.work + p, 3u) != 0)
        hub_diff += 1;
    }
  }

  /* THE BAND'S OWN REGION, counted by the predicate the rest of this file
   * already uses (in_item_band: 88^2 < r^2 <= 116^2). lk_radial_band_fill
   * issues ONE c_point per pixel it paints (src/radial.c, the composed-band
   * walk: "never a second composite of the same pixel"), so a band that
   * issues more calls than its region holds pixels has painted a pixel
   * TWICE — it walked the ring twice. That is the work-side form of "the
   * ring is walked once", and it needs no clock to be true. */
  band_px = 0;
  for (y = 0; y < LK_COLOR_H; y++)
    for (x = 0; x < LK_COLOR_W; x++)
      if (in_item_band(x, y))
        band_px += 1;

  /* ITEM alone, for the bezel-at-rest claim below: band_bezel returns without
   * drawing anything while no tap flash is live (src/radial.c, "the aperture
   * edge is bare at rest"), so ITEM|BEZEL must cost exactly ITEM here. */
  c_dirty_reset(&c->cc);
  lk_radial_draw(c, &r, LK_RADIAL_BAND_ITEM);
  item_ops = c->cc.gfx_ops;

  /* ONE full recomposition, in the same index mode the fling ran in: the
   * ceiling a ring-only frame must stay under. It is measured, not assumed, so
   * a mask that silently did the hub's work too shows up as a ring frame with
   * the full frame's work, not as a claim nobody checked. */
  c_dirty_reset(&c->cc);
  lk_radial_draw(c, &r, LK_RADIAL_BAND_ALL);
  all_ops = c->cc.gfx_ops;
  all_pixels = c->cc.touched_pixels;
  printf("RDLSCROLL budget: %.1f us/tick over %d fling ticks (%.2f%% of 33300), "
         "items crossed=%d, hub repaints=%d, ring-only ticks=%d, "
         "hub_pixels_changed=%d, dirty_lines=%d\n",
         frame_us, ticks, 100.0 * frame_us / 33300.0, items_total, hub_repaints,
         ring_only, hub_diff, ring_dirty);
  printf("RDLSCROLL budget: ring band labelled %.1f us -> index mode %.1f us "
         "(%.1f%% cheaper, %d labels suppressed)\n",
         labelled_us, ring_us, 100.0 * (labelled_us - ring_us) / labelled_us,
         (int)lk_radial_count(&r));
  /* The work numbers, beside the timings: the same suppression, stated as
   * calls and pixels. These are what the checks below read. */
  printf("RDLSCROLL work: ring band labelled gfx_ops=%d touched_pixels=%d -> "
         "index gfx_ops=%d touched_pixels=%d (%d labels suppressed, saving "
         "%d ops / %d pixels)\n",
         labelled_ops, labelled_pixels, ring_ops, ring_pixels,
         (int)lk_radial_count(&r), labelled_ops - ring_ops,
         labelled_pixels - ring_pixels);
  printf("RDLSCROLL work: full recomposition gfx_ops=%d touched_pixels=%d; "
         "fling %d gfx_ops / %d touched_pixels over %d ticks\n",
         all_ops, all_pixels, fling_ops, fling_pixels, ticks);
  printf("RDLSCROLL work: item band gfx_ops=%d (bezel adds %d) against "
         "%d pixels in its region 88<r<=116\n",
         item_ops, ring_ops - item_ops, band_px);
  CHECK(ring_only >= 5, "the fling spends ticks NOT repainting the hub");
  CHECK(hub_repaints >= 1, "the glyph does advance during a fling");
  CHECK(hub_diff == 0, "a ring-only repaint leaves every hub pixel byte-identical");
  CHECK(ring_ops < labelled_ops,
        "index mode issues fewer draw calls than the labelled ring");
  CHECK(ring_pixels < labelled_pixels,
        "index mode composites fewer pixels than the labelled ring");
  CHECK(ring_ops == item_ops,
        "the bezel paints nothing at rest: ITEM|BEZEL costs exactly ITEM");
  CHECK(item_ops <= band_px,
        "the item band paints each pixel at most once: the ring is walked "
        "once, not twice");
  CHECK(ring_ops < all_ops && ring_pixels < all_pixels,
        "a ring-only frame costs less work than a full recomposition");
  CHECK(fling_ops < ticks * all_ops,
        "no fling tick costs more draw calls than a full recomposition");
  return g_failures;
}

/* ── main ───────────────────────────────────────────────────────────────── */
/* ── gate: radial-shadow-off-golden (v0.10.0, re-based v0.12.0) ───────────
 *
 * The sector labels ride the drop-shadow path (lk_radial_shadow /
 * lk_text_draw_shadowed). The ring's shadow is OFF by default — an all-zero
 * record — and this gate is the proof that "off" is a real state rather than a
 * build option: it pins the FIVE frames radial-frame-determinism prints (same
 * sequence, same order), so a shadow pass that leaked into the default path
 * would move a hash here instead of shipping quietly.
 *
 * RE-BASED, NOT RE-PINNED BLINDLY (2026-11-01). Until v0.11.0 this gate's
 * stated claim was "off IS the pre-shadow renderer", and the pins were the
 * frames captured before the shadow existed. v0.12.0 changed the PALETTE
 * (RADIAL_OS §10: unselected sectors paint the BASE token; the 52%/20% parity
 * tints are gone), which legitimately moves every one of these five frames.
 * The old claim is therefore no longer true and pasting new numbers under it
 * would have left the gate asserting a falsehood with fresh constants.
 *
 * The claim this gate now makes, and the only one it can honestly make:
 *   OFF is byte-identical to the committed renderer of THIS version.
 * The five hashes below are the one-medallion (88) sp_rays frames: the
 * unbound medallion is the dark disc + rim + pip placeholder, the ring
 * starts at 88 (dark slices r 91..116, dim boundary spikes, tangential
 * labels at r 103), and the shadow is still off. The shadow's own
 * invariants are unchanged and still have teeth: arming one must change
 * the frame (a shadow knob that draws nothing would otherwise pass), and
 * clearing it must return to the pinned value exactly.
 *
 * RE-BASED 2026-11-09 FOR THE BARE APERTURE EDGE. The permanent 1 px rim
 * outline that band_bezel painted at r 118 is gone (the ring is drawn only
 * while the tap flash lives), so all FIVE frames move — WHAT MOVED is that
 * one 1 px circle and nothing else: differencing HEAD against this tree puts
 * every changed pixel in the annulus r 117.32..118.60 around (120,120), over
 * the band_bezel ring, and 0 px anywhere else in the frame. The slices,
 * spikes, labels at r 103 and the medallion are byte-identical, which is what
 * makes this a re-baseline of the rim rather than a repaint of the ring.
 */
static int gate_shadow_off_golden(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  /* THE FIVE COMMITTED FRAMES, from the SCE_DESIGN rows named here rather
   * than from five literals in this function: radial_rest, radial_after_turn,
   * radial_settled, radial_index_mode, radial_turned_back
   * (tests/scenes_expect.c). */
  const uint64_t k_pin[5] = {sce_expect_frame("radial_rest"),
                             sce_expect_frame("radial_after_turn"),
                             sce_expect_frame("radial_settled"),
                             sce_expect_frame("radial_index_mode"),
                             sce_expect_frame("radial_turned_back")};
  lk_radial_t r;
  lk_core *c;
  uint64_t h[5];
  uint64_t h_on;
  uint64_t h_back;
  lk_text_shadow_t sh = LK_TEXT_SHADOW_NONE;
  int i;

  build_font();
  c = fresh_n(arena, &r, 8);
  if (c == 0)
    return 1;
  lk_text_bind_metrics(c, &g_font);
  CHECK(lk_text_bind_atlas(c, g_atlas, RATLAS_W, RATLAS_H) != 0, "atlas bind");
  /* The record a fresh context carries is the OFF value. */
  CHECK(r.shadow.enable == 0u && r.shadow.opacity == 0u,
        "a fresh radial context has no shadow armed");

  /* The SAME sequence radial-frame-determinism runs, so the hashes are the
   * same five it prints. */
  settle(&r);
  h[0] = radial_frame(c, &r, LK_RADIAL_BAND_ALL);
  (void)lk_radial_turn(&r, 1);
  (void)lk_radial_tick(&r);
  h[1] = radial_frame(c, &r, LK_RADIAL_BAND_ALL);
  settle(&r);
  h[2] = radial_frame(c, &r, LK_RADIAL_BAND_ALL);
  lk_radial_set_index_mode(&r, lk_radial_selection(&r));
  h[3] = radial_frame(c, &r, LK_RADIAL_BAND_ALL);
  lk_radial_set_index_mode(&r, -1);
  (void)lk_radial_turn(&r, -2);
  settle(&r);
  h[4] = radial_frame(c, &r, LK_RADIAL_BAND_ALL);

  for (i = 0; i < 5; i++) {
    printf("RDLGOLDEN f%d=0x%016llx pin=0x%016llx\n", i,
           (unsigned long long)h[i], (unsigned long long)k_pin[i]);
    if (h[i] != k_pin[i]) {
      printf("FAIL frame %d moved: 0x%016llx != the pre-shadow pin "
             "0x%016llx\n",
             i, (unsigned long long)h[i], (unsigned long long)k_pin[i]);
      g_failures += 1;
    }
  }

  /* TEETH: an armed shadow must change the frame (offset + grow + blur + a
   * partial opacity, the accent token). */
  sh.enable = 1u;
  sh.colour = 2u;
  sh.opacity = 200u;
  sh.angle_bam16 = 8192u;
  sh.distance_q8 = 512; /* 2 px */
  sh.blur_q8 = 256u;
  sh.grow_q8 = 128;
  lk_radial_shadow(&r, &sh);
  h_on = radial_frame(c, &r, LK_RADIAL_BAND_ALL);
  CHECK(h_on != h[4], "an armed label shadow changes the frame");
  /* And it is normalised on the way in: enable 7 reads back as 1 and the
   * reserved byte is pinned 0 (so two cores cannot disagree about a byte the
   * renderer never reads). */
  {
    lk_text_shadow_t odd = sh;
    lk_text_shadow_t back;
    odd.enable = 7u;
    odd.reserved = 0x5Au;
    lk_radial_shadow(&r, &odd);
    CHECK(lk_radial_shadow_get(&r, &back) == 1, "the record reads back");
    CHECK(back.enable == 1u, "enable is normalised to 0/1");
    CHECK(back.reserved == 0u, "the reserved byte is pinned 0");
    CHECK(back.opacity == sh.opacity && back.distance_q8 == sh.distance_q8 &&
              back.blur_q8 == sh.blur_q8 && back.grow_q8 == sh.grow_q8 &&
              back.colour == sh.colour && back.angle_bam16 == sh.angle_bam16,
          "the other fields are copied verbatim");
  }
  /* OFF IS A STATE: clearing returns the pinned frame exactly. */
  lk_radial_shadow(&r, 0);
  h_back = radial_frame(c, &r, LK_RADIAL_BAND_ALL);
  CHECK(h_back == h[4], "clearing the shadow returns the pre-shadow frame");
  printf("RDLSHADOW off=0x%016llx on=0x%016llx back=0x%016llx\n",
         (unsigned long long)h[4], (unsigned long long)h_on,
         (unsigned long long)h_back);
  return g_failures;
}

/* ── gate: status-band-clock ──────────────────────────────────────────────
 *
 * The status band's CLOCK is the one indicator whose ink comes from the text
 * engine rather than from a primitive, so "it draws" is not a given: with no
 * font bound the draw is a documented no-op, and the band shipped once without
 * anyone ever seeing a clock. This gate pins the two properties that matter —
 * the clock REACHES PIXELS on the ring band when a font is bound (tangential
 * at the mid radius, layers.c lk_status_arc_bam), and it CHANGES
 * as the tick index advances (it is a clock, not a label) — plus the
 * relocation: the old hub line (pen CX, CY + 22) carries no clock ink.
 *
 * IT CARRIES ITS OWN FONT, and it has to: the shared fixture above is space +
 * 'A'..'P', and the clock is digits and a colon — a string the fixture cannot
 * lay out, so the first version of this gate measured "0:01" against a font with
 * no digits and saw zero runs. Rather than grow the shared table (every atlas
 * and golden in this unit reads it), this gate builds a small digit font over the
 * same synthetic atlas: '0'..'9' and ':', one cell each.
 */
static sepia_glyph_t g_num_glyphs[11];
static sepia_font_t g_num_font;

static void build_digit_font(void) {
  static const unsigned char cells[4][2] = {{0, 0}, {32, 0}, {0, 32}, {32, 32}};
  int i;
  for (i = 0; i < 11; i++) {
    sepia_glyph_t *g = &g_num_glyphs[i];
    g->codepoint = (uint16_t)(0x0030 + i); /* '0'..'9', then ':' at 0x3A */
    g->adv_fu = 500;
    g->bear_x_fu = 0;
    g->bear_y_fu = 600;
    g->atlas_x = cells[i & 3][0];
    g->atlas_y = cells[i & 3][1];
    g->w_px = RCELL;
    g->h_px = RCELL;
    g->atlas_index = (uint16_t)(i + 1);
    g->flags = 1u;
    g->reserved = 0u;
  }
  g_num_font.glyphs = g_num_glyphs;
  g_num_font.glyph_count = 11u;
  g_num_font.kerns = 0;
  g_num_font.kern_count = 0u;
  g_num_font.upm = R_UPM;
  g_num_font.ascender_fu = 700;
  g_num_font.descender_fu = -200;
  g_num_font.linegap_fu = 0;
  g_num_font.pxrange_q8 = 1024;
  g_num_font.bake_px = (uint8_t)RBAKE;
  g_num_font.reserved[0] = 0;
  g_num_font.reserved[1] = 0;
  g_num_font.reserved[2] = 0;
}

/* Work-buffer diff between the bound core and its unbound twin, restricted
 * to a zone. The twin ran identical ticks, so every differing pixel is
 * text ink the binding added — and with the digit font bound, no sector
 * word can lay out (lowercase has no cells), so the diff is the clock
 * alone. */
static int band_diff_ink(const lk_core *a, const lk_core *b) {
  int x, y, n = 0;
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      int dx = x - LK_RADIAL_CX;
      int dy = y - LK_RADIAL_CY;
      int r2 = dx * dx + dy * dy;
      const uint8_t *pa = px(a, x, y);
      const uint8_t *pb = px(b, x, y);
      if (r2 <= 88 * 88 || r2 > 116 * 116)
        continue;
      if (pa[0] != pb[0] || pa[1] != pb[1] || pa[2] != pb[2])
        n += 1;
    }
  }
  return n;
}

/* The old hub line's zone (pen CX, CY + 22): must carry no clock ink since
 * the line moved to the ring band. */
static int hub_box_diff(const lk_core *a, const lk_core *b) {
  int x, y, n = 0;
  for (y = LK_RADIAL_CY + 10; y <= LK_RADIAL_CY + 34; y++) {
    for (x = LK_RADIAL_CX - 30; x <= LK_RADIAL_CX + 30; x++) {
      const uint8_t *pa = px(a, x, y);
      const uint8_t *pb = px(b, x, y);
      if (pa[0] != pb[0] || pa[1] != pb[1] || pa[2] != pb[2])
        n += 1;
    }
  }
  return n;
}

static int gate_status_clock(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  static uint8_t arena2[LK_CORE_ARENA_BYTES];
  /* tick_hz = 1 so the clock reaches "10:00" (FIVE glyphs) in 600 ticks instead
   * of 36,000 — every tick is a full draw, so the real rate would make this gate
   * minutes long for no extra coverage. */
  static const lk_profile k_fast = {"clock-test", 1, 240, 240, 240, 48};
  lk_core *a;
  lk_core *b;
  uint64_t h0, h1, hnb;

  build_font();
  build_digit_font();
  a = lk_init(arena, sizeof(arena), &k_fast);
  b = lk_init(arena2, sizeof(arena2), &k_fast);
  if (a == 0 || b == 0) {
    printf("FAIL arena\n");
    return 1;
  }
  lk_text_bind_metrics(a, &g_num_font);
  CHECK(lk_text_bind_atlas(a, g_atlas, RATLAS_W, RATLAS_H) != 0, "atlas binds");
  /* b keeps the core's default (unbound) font state: the control. */

  lk_tick(a, 0, 0);
  lk_tick(b, 0, 0);

  /* The clock rides the ring band now (layers.c lk_status_arc_bam), not
   * the hub line: the bound-vs-unbound work diff must ink the band and
   * leave the old CY + 22 box untouched. The digit font binds no sector
   * word (lowercase has no cells), so the band diff is the clock alone. */
  CHECK(band_diff_ink(a, b) > 0,
        "the clock draws ink on the band when a font is bound");
  CHECK(hub_box_diff(a, b) == 0,
        "the clock left the hub line (the old CY+22 box is untouched)");
  /* CAPTURE BEFORE ANY PROBE. An earlier version drew the string as a
   * reachability probe and THEN hashed, which made h0 identical to the frame the
   * clock produces by itself — the check compared a picture to itself. */
  h0 = lk_frame_hash(a);
  hnb = lk_frame_hash(b);
  CHECK(h0 != hnb, "a bound digit font changes the frame");

  /* Reachability: the digit font really lays the clock string out (drawn on a
   * THIRD core, never on `a`). The pen is the band pen the layer uses
   * (radial.h LK_STATUS_HOME_BAM), not the old hub anchor. */
  {
    static uint8_t arena3[LK_CORE_ARENA_BYTES];
    lk_core *probe = lk_init(arena3, sizeof(arena3), &k_fast);
    lk_text_style_t st;
    st.tracking_q8 = 0;
    st.word_q8 = 0;
    st.align = LK_TEXT_ALIGN_CENTRE;
    st.flags = 0;
    if (probe != 0) {
      int ppx, ppy;
      uint16_t pang = 0;
      lk_text_bind_metrics(probe, &g_num_font);
      CHECK(lk_text_bind_atlas(probe, g_atlas, RATLAS_W, RATLAS_H) != 0,
            "probe atlas binds");
      lk_status_band_pen((int32_t)LK_STATUS_HOME_BAM, 11, &ppx, &ppy, &pang);
      CHECK(lk_text_draw_styled(probe, ppx, ppy, "0:01", 4, 11, pang,
                                (uint8_t)LK_TOKEN_TEXT, &st) > 0,
            "the digit font lays the clock string out");
    }
  }

  /* A CLOCK MUST TICK, and the assertion is about LENGTH, not glyph identity.
   * The synthetic atlas is a ramp with period 16 in x, so cells (0,0) and (32,0)
   * are BYTE-IDENTICAL — '0' and '1' draw the same pixels here, and a
   * "0:00 vs 0:01" comparison would fail on a fixture degeneracy rather than a
   * bug (measured, then replaced). At 10:00 the string gains a FIFTH glyph, so
   * the centred layout shifts whatever the glyphs look like. */
  {
    int i;
    for (i = 0; i < 600; i++)
      lk_tick(a, 0, 0);
  }
  h1 = lk_frame_hash(a);
  CHECK(h1 != h0, "the clock re-renders from the tick index (0:00 -> 10:00)");
  return g_failures;
}

/* ── gate: status-band-hint ───────────────────────────────────────────────
 *
 * A circle has no back affordance and long-press is the only exit, so the panel
 * must SAY so — otherwise the exit is undiscoverable (INTERACTION §1, recognition
 * over recall). This pins the two halves of the shape: the hint appears on
 * ARRIVAL at a non-HOME screen, and it LEAVES on its own so the clock gets its
 * line back (the owner asked for the clock to be always available, so a permanent
 * hint would have been a different bug).
 *
 * It also pins the priority rule: a REFUSAL outranks the hint. Both want the
 * status line's single slot, and the refusal is the one that must not be missed.
 * The two frame-hash comparisons measured the retired C status line; the hint
 * ticks and refusal text are still asserted.
 */
static int gate_status_hint(void) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  lk_core *c;
  int i;

  build_font();
  c = lk_init(arena, sizeof(arena), 0);
  if (c == 0) {
    printf("FAIL arena\n");
    return 1;
  }
  lk_text_bind_metrics(c, &g_font);
  CHECK(lk_text_bind_atlas(c, g_atlas, RATLAS_W, RATLAS_H) != 0, "atlas binds");

  lk_tick(c, 0, 0);
  CHECK(lk_hint_ticks(c) == 0, "HOME carries no hint: holding on HOME has nothing to undo");

  lk_screen_request(c, LK_SCREEN_BROWSE);
  CHECK(lk_hint_ticks(c) == (int)LK_HINT_TICKS, "arriving at BROWSE arms the hint");
  lk_tick(c, 0, 0);

  /* It expires by itself, and the clock takes the line back. */
  for (i = 0; i < (int)LK_HINT_TICKS + 2; i++)
    lk_tick(c, 0, 0);
  CHECK(lk_hint_ticks(c) == 0, "the hint expires without being acknowledged");

  /* Arriving HOME clears it. */
  lk_screen_request(c, LK_SCREEN_BROWSE);
  lk_tick(c, 0, 0);
  lk_screen_request(c, LK_SCREEN_HOME);
  CHECK(lk_hint_ticks(c) == 0, "returning to HOME disarms the hint");

  /* PRIORITY: a refusal beats the hint (both want the hub's second line). */
  lk_screen_request(c, LK_SCREEN_BROWSE);
  lk_refuse(c, (int)LK_REASON_EMPTY_CRATE);
  CHECK(lk_reason_ticks(c) > 0 && lk_hint_ticks(c) > 0,
        "both the refusal and the hint are armed");
  CHECK(strcmp(lk_reason_text(lk_reason(c)), "NO RECORDS") == 0,
        "the refusal names itself while the hint is still armed");
  return g_failures;
}

int main(int argc, char **argv) {
  const char *gate = argc > 1 && strcmp(argv[1], "--gate") == 0 && argc > 2
                         ? argv[2]
                         : "";

  if (design_gate(gate))
    return design_goldens_skip(gate);


  if (strcmp(gate, "status-band-hint") == 0) {
    gate_status_hint();
  } else if (strcmp(gate, "status-band-clock") == 0) {
    gate_status_clock();
  } else if (strcmp(gate, "radial-sectors-tile") == 0) {
    gate_sectors_tile();
  } else if (strcmp(gate, "radial-selection-moves") == 0) {
    gate_selection_moves();
  } else if (strcmp(gate, "radial-wheel-direction") == 0) {
    gate_wheel_direction();
  } else if (strcmp(gate, "radial-select-absolute") == 0) {
    gate_select_absolute();
  } else if (strcmp(gate, "radial-cover-hub") == 0) {
    gate_cover_hub();
  } else if (strcmp(gate, "radial-seam") == 0) {
    gate_seam();
  } else if (strcmp(gate, "radial-labels-rotated") == 0) {
    gate_labels_rotated();
  } else if (strcmp(gate, "radial-frame-determinism") == 0) {
    gate_frame_determinism();
  } else if (strcmp(gate, "radial-armed-flash-golden") == 0) {
    gate_armed_flash_golden();
  } else if (strcmp(gate, "radial-budget") == 0) {
    gate_budget();
  } else if (strcmp(gate, "radial-scroll-slow-exact") == 0) {
    gate_scroll_slow_exact();
  } else if (strcmp(gate, "radial-scroll-accelerates") == 0) {
    gate_scroll_accelerates();
  } else if (strcmp(gate, "radial-scroll-index-trigger") == 0) {
    gate_scroll_index_trigger();
  } else if (strcmp(gate, "radial-scroll-index-dwell") == 0) {
    gate_scroll_index_dwell();
  } else if (strcmp(gate, "radial-scroll-inert") == 0) {
    gate_scroll_inert();
  } else if (strcmp(gate, "radial-scroll-budget") == 0) {
    gate_scroll_budget();
  } else if (strcmp(gate, "radial-shadow-off-golden") == 0) {
    gate_shadow_off_golden();
  } else {
    printf("usage: leafos-radial-tests --gate <name>\n"
           "  radial-sectors-tile\n"
           "  radial-selection-moves\n"
           "  radial-select-absolute\n"
           "  radial-cover-hub\n"
           "  radial-seam\n"
           "  radial-labels-rotated\n"
           "  radial-frame-determinism\n"
           "  radial-armed-flash-golden\n"
           "  radial-budget\n"
           "  radial-shadow-off-golden\n"
           "  radial-scroll-slow-exact\n"
           "  radial-scroll-accelerates\n"
           "  radial-scroll-index-trigger\n"
           "  radial-scroll-index-dwell\n"
           "  radial-scroll-inert\n"
           "  radial-scroll-budget\n");
    return 2;
  }
  if (g_failures != 0) {
    printf("%s: FAIL (%d check%s)\n", gate, g_failures,
           g_failures == 1 ? "" : "s");
    return 1;
  }
  printf("%s: PASS\n", gate);
  return 0;
}
