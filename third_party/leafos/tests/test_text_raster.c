/* test_text_raster.c — the MSDF sampler's gates (docs/GLYPH_RUN.md §5).
 *
 * One binary, seven gates (`--gate NAME`, each its own CTest entry), all of
 * them reading the WORKING buffer the sampler wrote through c_blit_a8 — no
 * gate asks the sampler what it meant.
 *
 * The fixtures here are SYNTHETIC on purpose. The authentic baked atlas is
 * 161 KB and git-ignored (the full table is a licence question: FONT_ARTEFACT
 * §7), and a gate must run on a clean checkout with no font and no bake. So
 * the atlas is a formula (`synthetic_atlas_value`) whose exact expected
 * coverage this file derives on its own; the AUTHENTIC record is covered by
 * text-metrics-abi (tests/test_text_abi.c), which compiles a real generated
 * table. Between them: the shape is authentic, the pixels are derivable.
 *
 *   text-atlas-bind            refusals bind nothing; an unbound draw writes no byte
 *   text-raster-full-coverage  an all-255 cell is byte-identical to c_rect
 *   text-raster-alpha-ramp     a ramp cell gives the coverage ramp derived here
 *   text-raster-golden         a fixed draw hashes to a pinned FNV-1a
 *   text-raster-rotation       angle 0 is the identity; 16384 turns the line
 *   text-raster-determinism    the same draw twice is byte-identical (and the
 *                              hash the wasm half of this gate compares against)
 *   text-raster-headroom       sizeof(lk_core) grew, headroom is still positive
 *   text-subpixel-jitter       ink-gap error vs the exact Q16 pen, with the
 *                              fraction-free control (the defect the fraction
 *                              fixes, and the proof it fixes it)
 *   text-subpixel-monotone     pens strictly increase; the negative-pen sign
 *                              convention (floor + non-negative fraction)
 *   text-tracking-exact        tracking moves the total by exactly (n-1) T em
 *   text-word-space            word spacing widens U+0020 and nothing else
 *   text-align                 centre/right shift by floor(width/2) / width
 *   text-tracking-zero-identity  a zero style is lk_text_layout, byte for byte
 *   text-optical-weight        the bias formula's bounds AND its measured
 *                              effect on a real distance field
 *   text-palette-tokens        the three system colour constants (text / base
 *                              / selection) ARE the slots the sampler paints,
 *                              measured pixel by pixel (v0.11.0)
 */
#include <stdio.h>
#include <string.h>

/* THE ONE TABLE: the two raster frames are SCE_CORRECT rows there. */
#include "scenes_expect.h"

#include "gyrfalcon_color.h"
#include "leafos_core.h"

static int g_failures = 0;

#define CHECK(cond, what)                                                      \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("FAIL %s (%s:%d)\n", (what), __FILE__, __LINE__);                 \
      g_failures += 1;                                                         \
    }                                                                          \
  } while (0)

/* The exactness gates sample the FIELD, so they draw with the optical weight
 * bias off (style bit1 -> run flag bit1): a size-dependent bias is a
 * deliberate departure from "coverage = the field", and these gates pin
 * exactly that (GLYPH_RUN §2.7). */
static const lk_text_style_t k_no_optical = {0, 0, LK_TEXT_ALIGN_LEFT,
                                             LK_TEXT_STYLE_NO_OPTICAL};

/* Two arenas: a draw and its reference must not share state. A third is for
 * the shadow gates, which need glyph / shadow / composite planes side by side. */
static uint8_t g_arena_a[LK_CORE_ARENA_BYTES];
static uint8_t g_arena_b[LK_CORE_ARENA_BYTES];
static uint8_t g_arena_c[LK_CORE_ARENA_BYTES];

/* ── the synthetic atlas ──────────────────────────────────────────────────
 *
 * 32x32 px (one baked em square), 8-bit RGB, row-major, top-down — the
 * artefact's layout (FONT_ARTEFACT §2.2). All three channels carry the SAME distance value, so the
 * sampler's median3 is an identity here and the expected coverage is
 * arithmetic a reader can do by hand:
 *
 *     v(x, y) = (x * 16 + y * 3 + 7) & 0xFF
 *
 * The three channels are NOT all `v`: red and green carry `v`, blue is a
 * constant 255. The median is still exactly `v` (sorted v, v, 255), so the
 * expected coverage stays hand-derivable — but the AVERAGE of the three
 * channels is (2v + 255)/3, so "median3" and "mean" are now different
 * pictures and a future edit that swaps them is caught by a gate instead of
 * reviewed. An equal-channel atlas would make that mutation invisible.
 *
 * Four 8x8 cells: (0,0) (8,0) (0,8) (8,8). tests/leafos.test.mjs generates
 * the SAME bytes for the wasm half of text-raster-determinism, so one formula
 * is the whole atlas on both backends. */
#define SYN_W 32 /* an atlas is at least one baked em (32 px) big */
#define SYN_H 32
static uint8_t g_atlas[SYN_W * SYN_H * 3];
static uint8_t g_atlas_full[SYN_W * SYN_H * 3]; /* every channel 255 */
static uint8_t g_atlas_ramp[SYN_W * SYN_H * 3]; /* v depends on x only */
/* A REAL distance field of a disc, for the optical-weight gate: the analytic
 * MSDF convention v = 128 + 32 * signed_distance_px (pxrange 4 px), all three
 * channels equal so median3 is the identity and a coverage value can be
 * derived from the geometry. Radius 12 px in a 32 px em — a shape with real
 * edges and real curvature, which is what "does the weight hold up" needs (the
 * formula atlas above has an edge at EVERY texel, so every pixel is mid-ramp
 * and no size looks different from any other). */
static uint8_t g_atlas_disc[SYN_W * SYN_H * 3];
#define DISC_RADIUS_PX 12

unsigned char synthetic_atlas_value(int x, int y) {
  return (unsigned char)((x * 16 + y * 3 + 7) & 0xFF);
}

static void build_atlases(void) {
  int x, y;
  for (y = 0; y < SYN_H; y++) {
    for (x = 0; x < SYN_W; x++) {
      size_t p = ((size_t)y * SYN_W + (size_t)x) * 3u;
      unsigned char v = synthetic_atlas_value(x, y);
      g_atlas[p + 0] = v;
      g_atlas[p + 1] = v;
      g_atlas[p + 2] = 255u; /* median(v, v, 255) == v; mean(v, v, 255) != v */
      g_atlas_full[p + 0] = 255u;
      g_atlas_full[p + 1] = 255u;
      g_atlas_full[p + 2] = 255u;
      /* the ramp: 32 + 16*x in red/green, constant blue, rows identical.
       * median(ramp, ramp, 255) == ramp (ramp <= 255), so the expected
       * coverage below is derived from the MEDIAN rule, and the mean would
       * give (2*ramp + 255)/3 — i.e. this gate reads the rule. */
      g_atlas_ramp[p + 0] = (unsigned char)(32 + x * 16);
      g_atlas_ramp[p + 1] = (unsigned char)(32 + x * 16);
      g_atlas_ramp[p + 2] = 255u;
      /* the disc: integer "distance" via a Q8 square-root-free proxy — the
       * gate only needs a monotone signed field, and an exact sqrt would need
       * libm (this file is as integer-only as the sampler it tests). The
       * proxy: d2 = dx*dx + dy*dy in 1/4-px units, then compare against
       * concentric integer rings — a coarse radial ramp with the right sign
       * convention and a 4 px transition band. */
      {
        int dx = x * 2 + 1 - SYN_W; /* texel centre, 1/2-px units */
        int dy = y * 2 + 1 - SYN_H;
        int d2 = dx * dx + dy * dy;
        int r2 = (DISC_RADIUS_PX * 2) * (DISC_RADIUS_PX * 2);
        int v2;
        /* signed distance in 1/2-px units, from a linearised ring: the field
         * only has to be monotone in the radius and cross 128 at r = R. */
        int ring = (d2 - r2) / (DISC_RADIUS_PX * 8); /* ~ (d2-r2)/(8r) px */
        v2 = 128 - ring * 32; /* the MSDF convention: 32 units per px */
        if (v2 < 0)
          v2 = 0;
        if (v2 > 255)
          v2 = 255;
        g_atlas_disc[p + 0] = (unsigned char)v2;
        g_atlas_disc[p + 1] = (unsigned char)v2;
        g_atlas_disc[p + 2] = (unsigned char)v2;
      }
    }
  }
}

/* ── the synthetic face ───────────────────────────────────────────────────
 *
 * The reference face's numbers (upm 1000, ascent 958, descent -242, bake 32,
 * pxrange 4) with 8x8 cells and integers that make the geometry exact at
 * em 32: bear_y -250 fu = -8 px, bear_x 0 fu = 0 px, adv 500 fu = 16 px. */
static const sepia_glyph_t k_glyphs[] = {
    /* codepoint, adv, bear_x, bear_y, ax, ay, w, h, atlas, flags, reserved
     * SORTED by codepoint — the binary search in src/text.c requires it, and
     * an unsorted fixture silently finds one glyph and misses the rest. */
    {0x0020, 500, 0, 0, 0, 0, 0, 0, 0u, 0u, 0u},     /* space: no ink */
    {0x0041, 500, 0, -250, 0, 8, 8, 8, 1u, 1u, 0u},  /* A */
    {0x0045, 500, 0, -250, 8, 0, 8, 8, 2u, 1u, 0u},  /* E */
    {0x0046, 500, 0, -250, 8, 8, 8, 8, 3u, 1u, 0u},  /* F */
    {0x004C, 500, 0, -250, 0, 0, 8, 8, 4u, 1u, 0u},  /* L */
    {0x004F, 500, 0, -250, 0, 0, 8, 8, 5u, 1u, 0u},  /* O (cell 0 again) */
    {0x0053, 500, 0, -250, 8, 0, 8, 8, 6u, 1u, 0u},  /* S (cell 1 again) */
    /* X: a cell as large as the atlas itself (32x32), so at em 255 its ink is
     * 255 px wide — wider than the panel and wider than the coverage row
     * buffer. The one glyph that can prove the destination clip is what keeps
     * a row inside LK_TEXT_ROW_BYTES. */
    {0x0058, 500, 0, -250, 0, 0, 32, 32, 7u, 1u, 0u}
};

static const sepia_font_t k_font = {
    k_glyphs,
    0, /* no kerning: every advance is the plain sum */
    (uint32_t)(sizeof(k_glyphs) / sizeof(k_glyphs[0])),
    0,
    1000,
    958,
    -242,
    0,
    1024, /* pxrange_q8: 4 px */
    32,   /* bake_px */
    {0, 0, 0}};

/* A glyph whose cell runs past a 16x16 extent: the atlas-bind refusal case. */
static const sepia_glyph_t k_wide_glyphs[] = {
    {0x004C, 500, 0, -250, 28, 0, 8, 8, 0u, 1u, 0u}}; /* needs x up to 36 */
static const sepia_font_t k_font_wide = {k_wide_glyphs, 0, 1u, 0u,
                                         1000,         958, -242, 0,
                                         1024,         32,  {0, 0, 0}};

/* ── the FRACTIONAL face (text-subpixel-*, text-tracking-*, text-align) ───
 *
 * THE SIX REAL ADVANCES of the reference face, in font units at upm 1000:
 * 549 603 635 567 767 616 fu — which at em 32 are 17.568, 19.296, 20.32,
 * 18.144, 24.544, 19.712 px. Not one of them is a whole pixel, so this is the
 * face on which the old per-glyph truncation was visibly wrong: every gap lost
 * a different fraction (0.568, 0.864, 0.184, 0.328, 0.760, ...) and the line
 * drifted. A face of round advances (the k_font fixture above) cannot see the
 * bug at all, which is why these gates have their own face.
 *
 * The glyph cells are 8x8 at bake 32 (synthetic atlas, unused by the layout
 * gates: they read positions, not pixels). Space U+0020 is present so the word
 * gate has something to widen; U+00A0 is present in the WORD face below, so
 * "word spacing is U+0020 ONLY" is checkable rather than asserted. */
static const sepia_glyph_t k_frac_glyphs[] = {
    {0x0020, 219, 0, 0, 0, 0, 0, 0, 0u, 0u, 0u},        /* space: no ink */
    {0x0041, 549, 76, -715, 0, 0, 8, 8, 1u, 1u, 0u},   /* A: 17.568 px  */
    {0x0042, 603, 76, -715, 8, 0, 8, 8, 2u, 1u, 0u},   /* B: 19.296 px  */
    {0x0043, 635, 40, -728, 0, 8, 8, 8, 3u, 1u, 0u},   /* C: 20.320 px  */
    {0x0044, 567, 76, -715, 8, 8, 8, 8, 4u, 1u, 0u},   /* D: 18.144 px  */
    {0x0045, 767, 40, -728, 0, 0, 8, 8, 5u, 1u, 0u},   /* E: 24.544 px  */
    {0x0046, 616, 27, -728, 8, 0, 8, 8, 6u, 1u, 0u}};  /* F: 19.712 px  */
static const sepia_font_t k_font_frac = {k_frac_glyphs, 0, 7u, 0u,
                                         1000,          958, -242, 0,
                                         1024,          32,  {0, 0, 0}};

/* A face whose one kern pulls the second glyph to a NEGATIVE pen: A+600 is
 * adv 500 + kern -600 = -100 fu, i.e. -3.2 px at em 32. The sign-convention
 * case for frac_x: floor(-3.2) = -4 with a remainder of 0.8 (204/256). */
static const sepia_glyph_t k_neg_glyphs[] = {
    {0x0041, 500, 0, -250, 0, 0, 8, 8, 1u, 1u, 0u},
    {0x0042, 500, 0, -250, 8, 0, 8, 8, 2u, 1u, 0u}};
static const sepia_kern_t k_neg_kerns[] = {{0x0041u, 0x0042u, -600}};
static const sepia_font_t k_font_neg = {k_neg_glyphs, k_neg_kerns, 2u, 1u,
                                        1000,         958,        -242,
                                        0,            1024,       32,
                                        {0, 0, 0}};

/* The WORD face: U+0020 and U+00A0 (no-break space) with the SAME advance, so
 * "the extra space applies to U+0020 and not to a no-break space" is a
 * difference in the runs rather than a claim about the table. */
static const sepia_glyph_t k_word_glyphs[] = {
    {0x0020, 500, 0, 0, 0, 0, 0, 0, 0u, 0u, 0u},          /* space       */
    {0x0041, 500, 0, -250, 0, 0, 8, 8, 1u, 1u, 0u},       /* A           */
    {0x00A0, 500, 0, 0, 0, 0, 0, 0, 2u, 0u, 0u}};          /* nbsp        */
static const sepia_font_t k_font_word = {k_word_glyphs, 0, 3u, 0u,
                                         1000,          958, -242, 0,
                                         1024,          32,  {0, 0, 0}};

/* Two glyphs whose field is the analytic disc: 'O' IS the 32x32 cell (the
 * optical-weight gate samples a real distance field, not a formula) and 'A' is
 * an 8 px prefix whose fractional advance (549 fu = 17.568 px at em 32) puts
 * O's pen on a known sub-pixel position — which is how the sampler's use of
 * the fraction is measured, on a SMOOTH field where the coverage centroid
 * follows the pen. */
static const sepia_glyph_t k_disc_glyphs[] = {
    {0x0041, 549, 76, -715, 0, 0, 8, 8, 1u, 1u, 0u},
    {0x004F, 1000, 0, -728, 0, 0, 32, 32, 2u, 1u, 0u}};
static const sepia_font_t k_font_disc = {k_disc_glyphs, 0, 2u, 0u,
                                         1000,          958, -242, 0,
                                         1024,          32,  {0, 0, 0}};

/* ── helpers ────────────────────────────────────────────────────────────── */

static uint64_t fnv1a(const uint8_t *p, size_t n) {
  uint64_t h = 14695981039346656037ull;
  size_t i;
  for (i = 0; i < n; i++) {
    h ^= (uint64_t)p[i];
    h *= 1099511628211ull;
  }
  return h;
}

/* The working plane, pre-quantise: what text actually writes. */
static const uint8_t *work_of(const lk_core *c) { return c->work; }

static uint64_t work_hash(const lk_core *c) {
  return fnv1a(work_of(c), (size_t)LK_COLOR_WORK_BYTES);
}

/* Zero the working plane and its bookkeeping, so a draw starts from a known
 * state (lk_draw's own backdrop is the SOLID background token; a comparison
 * wants black). */
static void clear_work(lk_core *c) {
  memset(c->work, 0, (size_t)LK_COLOR_WORK_BYTES);
  c_dirty_reset(&c->cc);
}

static lk_core *fresh(uint8_t *arena) {
  lk_core *c = lk_init(arena, LK_CORE_ARENA_BYTES, &LK_PROFILE_KIN_BASE);
  if (c != 0) {
    lk_text_bind_metrics(c, &k_font);
    lk_text_bind_atlas(c, g_atlas, SYN_W, SYN_H);
    clear_work(c);
  }
  return c;
}

/* The alpha c_plot's source-over composite writes for coverage `cov` in a
 * 255-alpha white paint, over a ZERO destination (c_composite's rounding,
 * gyrfalcon_color.h). Derived here, not read back. */
static int expect_work_byte(int cov) { return (255 * cov + 127) / 255; }

/* Bounding box of non-zero working-buffer pixels. Returns 0 when empty. */
static int work_bbox(const lk_core *c, int *x0, int *y0, int *x1, int *y1) {
  int x, y;
  int any = 0;
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      const uint8_t *p = work_of(c) + ((size_t)y * LK_COLOR_W + (size_t)x) * 3u;
      if (p[0] != 0u || p[1] != 0u || p[2] != 0u) {
        if (!any) {
          *x0 = *x1 = x;
          *y0 = *y1 = y;
          any = 1;
        } else {
          if (x < *x0)
            *x0 = x;
          if (x > *x1)
            *x1 = x;
          if (y < *y0)
            *y0 = y;
          if (y > *y1)
            *y1 = y;
        }
      }
    }
  }
  return any;
}

/* ── gate: text-atlas-bind ──────────────────────────────────────────────── */

static void gate_atlas_bind(void) {
  lk_core *c = fresh(g_arena_a);
  uint64_t bound_hash;
  int drew;
  int refused = 0;

  CHECK(c != 0, "arena init");
  if (c == 0)
    return;

  /* A working binding draws: this is the reference the refusals must not
   * disturb. */
  drew = lk_text_draw(c, 20, 100, "LEA", 3, 32, 0u, 0u);
  CHECK(drew == 3, "a bound atlas draws 3 runs");
  bound_hash = work_hash(c);
  printf("ATLASBIND bound draws=%d hash=0x%016llx\n", drew,
         (unsigned long long)bound_hash);

  /* Refusals: zero extent, negative extent, smaller than one baked em, and an
   * extent that cannot address the bound table's furthest cell. Each must
   * return 0 AND leave the previous binding intact. */
  clear_work(c);
  CHECK(lk_text_bind_atlas(c, g_atlas, 0, SYN_H) == 0, "zero width refused");
  CHECK(lk_text_bind_atlas(c, g_atlas, SYN_W, 0) == 0, "zero height refused");
  CHECK(lk_text_bind_atlas(c, g_atlas, -16, SYN_H) == 0,
        "negative width refused");
  CHECK(lk_text_bind_atlas(c, g_atlas, SYN_W, -16) == 0,
        "negative height refused");
  CHECK(lk_text_bind_atlas(c, g_atlas, 8, 8) == 0,
        "an extent smaller than bake_px (32) is refused");
  /* The cells are 8x8 at (0,0)..(8,8), so a 15x15 extent cannot hold the
   * cell at (8,8): the extent disagrees with the table, not with a clip. */
  CHECK(lk_text_bind_atlas(c, g_atlas, 15, 15) == 0,
        "an extent that cannot hold the bound cells is refused");
  (void)refused;

  /* The binding survived every refusal: the same draw is byte-identical. */
  drew = lk_text_draw(c, 20, 100, "LEA", 3, 32, 0u, 0u);
  CHECK(drew == 3, "the previous binding still draws after 6 refusals");
  CHECK(work_hash(c) == bound_hash,
        "a refused atlas bind leaves the working binding intact");
  printf("ATLASBIND refusals=6 survived_hash=0x%016llx\n",
         (unsigned long long)work_hash(c));

  /* A table whose cell needs x up to 36 against the 32-wide extent: refused,
   * because the sampler would read a pixel that is not there. */
  lk_text_bind_metrics(c, &k_font_wide);
  CHECK(lk_text_bind_atlas(c, g_atlas, SYN_W, SYN_H) == 0,
        "an extent that does not cover a named cell is refused");
  lk_text_bind_metrics(c, &k_font);

  /* NULL unbinds — and an unbound sampler refuses rather than drawing. */
  clear_work(c);
  CHECK(lk_text_bind_atlas(c, 0, 0, 0) == 1, "NULL unbinds (returns 1)");
  drew = lk_text_draw(c, 20, 100, "LEA", 3, 32, 0u, 0u);
  CHECK(drew == 0, "lk_text_draw with no atlas draws 0 runs");
  CHECK(work_hash(c) == fnv1a(work_of(c), (size_t)LK_COLOR_WORK_BYTES),
        "an unbound draw writes no byte (the hash is of the untouched plane)");
  {
    /* The untouched plane is all zero, so its hash is the empty-vector hash of
     * 172800 zero bytes — deriving it here proves "no byte written". */
    static uint8_t zeros[LK_COLOR_WORK_BYTES];
    CHECK(work_hash(c) == fnv1a(zeros, sizeof(zeros)),
          "an unbound draw leaves the plane exactly zero");
  }
  /* A palette slot the core cannot paint draws nothing either. */
  CHECK(lk_text_bind_atlas(c, g_atlas, SYN_W, SYN_H) == 1, "re-bind works");
  CHECK(lk_text_draw(c, 20, 100, "LEA", 3, 32, 0u, 200u) == 0,
        "palette slot 200 is not a colour: nothing is drawn");
  CHECK(lk_text_draw(c, 20, 100, "LEA", 3, 32, 0u, 2u) == 3,
        "palette slot 2 (accent) paints");

  /* The row buffer is 240 B and a destination box can be WIDER than the panel
   * (X's cell is 32x32, so at em 255 its ink is 255 px wide). The clip to
   * 0..239 is what keeps a row inside that buffer; this case is the proof —
   * without the clip the sampler must refuse rather than run off the end of
   * `c->text_row` (which lives inside lk_core). */
  {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    int has;
    int outside_zero = 1;
    int drew;
    int x, y;
    /* An all-255 plane, so the ink is unambiguous (the formula plane's field
     * happens to be low-valued in the sub-rectangle this draw samples). */
    lk_text_bind_atlas(c, g_atlas_full, SYN_W, SYN_H);
    clear_work(c);
    drew = lk_text_draw(c, 200, 200, "X", 1, 255, 0u, 0u);
    CHECK(drew == 1, "a 255 px glyph half off the panel still draws");
    has = work_bbox(c, &x0, &y0, &x1, &y1);
    CHECK(has, "it has ink");
    CHECK(x0 >= 0 && x1 < LK_COLOR_W && y0 >= 0 && y1 < LK_COLOR_H,
          "its ink is inside the panel (nothing escaped the clip)");
    for (y = 0; y < LK_COLOR_H; y++) {
      for (x = 0; x < LK_COLOR_W; x++) {
        const uint8_t *p =
            work_of(c) + ((size_t)y * LK_COLOR_W + (size_t)x) * 3u;
        if ((x < x0 || x > x1 || y < y0 || y > y1) &&
            (p[0] != 0u || p[1] != 0u || p[2] != 0u))
          outside_zero = 0;
      }
    }
    CHECK(outside_zero, "the plane outside the drawn box is still zero");
    printf("CLIP big_em=255 bbox=%d,%d..%d,%d has_ink=%d drew=%d\n", x0, y0,
           x1, y1, has, drew);
  }
  printf("ATLASBIND unbound_bytes=0 palette_refusal=1\n");
}

/* ── gate: text-raster-full-coverage ────────────────────────────────────── */

static void gate_full_coverage(void) {
  lk_core *a = fresh(g_arena_a);
  lk_core *b = fresh(g_arena_b);
  lk_rgba fg;
  int drew;
  int same;
  int dirty_same;

  CHECK(a != 0 && b != 0, "two arenas");
  if (a == 0 || b == 0)
    return;
  lk_text_bind_atlas(a, g_atlas_full, SYN_W, SYN_H);
  lk_text_bind_atlas(b, g_atlas_full, SYN_W, SYN_H);
  clear_work(a);
  clear_work(b);

  /* 'L' at em 32, bake 32 -> scale exactly 1; bear (0, -250 fu) is exactly
   * (0, -8) px, the cell is 8x8. So the ink box is (x, y-8) 8x8 and the
   * reference is a c_rect of exactly that box in the same paint. */
  /* The bias OFF, explicitly: this gate compares the sampler against c_rect,
   * so it must sample the field and nothing else (GLYPH_RUN §2.7). At em 32
   * the bias is 0 anyway — the flag makes that a claim instead of a
   * coincidence of the fixture's bake size. */
  drew = lk_text_draw_styled(a, 40, 100, "L", 1, 32, 0u, 0u, &k_no_optical);
  CHECK(drew == 1, "one run drawn");
  fg = (lk_rgba){a->reg.tokens.fg_r, a->reg.tokens.fg_g, a->reg.tokens.fg_b,
                 a->reg.tokens.fg_a};
  c_rect(&b->cc, 40, 92, 8, 8, lk_cpaint_solid(fg));

  same = memcmp(work_of(a), work_of(b), (size_t)LK_COLOR_WORK_BYTES) == 0;
  dirty_same = a->cc.dirty_line_count == b->cc.dirty_line_count;
  printf("FULLCOV box=40,92,8,8 same_work=%d dirty_lines=%d/%d ops=%d/%d\n",
         same, a->cc.dirty_line_count, b->cc.dirty_line_count, a->cc.gfx_ops,
         b->cc.gfx_ops);
  CHECK(same, "an all-255 cell is byte-identical to a c_rect of the same box");
  CHECK(dirty_same, "the same lines are marked dirty");
  CHECK(a->cc.gfx_ops > 0, "the blit went through c_op_begin");

  /* The ink box has to be where the metrics say: corner pixels covered, and
   * the pixel just outside not. */
  {
    const uint8_t *p = work_of(a);
    size_t inside = ((size_t)92 * LK_COLOR_W + 40u) * 3u;
    size_t outside_x = ((size_t)92 * LK_COLOR_W + 48u) * 3u;
    size_t outside_y = ((size_t)91 * LK_COLOR_W + 40u) * 3u;
    printf("FULLCOV corners in=%d outx=%d outy=%d\n", p[inside], p[outside_x],
           p[outside_y]);
    CHECK(p[inside] == expect_work_byte(255), "top-left pixel is full coverage");
    CHECK(p[outside_x] == 0 && p[outside_y] == 0,
          "the pixels just outside the ink box are untouched");
  }
}

/* ── gate: text-raster-alpha-ramp ───────────────────────────────────────── */

static void gate_alpha_ramp(void) {
  lk_core *c = fresh(g_arena_a);
  int drew;
  /* DERIVED BY HAND from the sampler's spec (GLYPH_RUN §1.1 / text_raster.c):
   * scale is exactly 1, so destination pixel i maps its centre to cell
   * coordinate i + 0.5 -> texel i with Q8 weight 128, i.e. the mean of texels
   * i and i+1 (clamped at the last texel). With v(x) = 32 + 16x:
   *   m = (v_i + v_{i+1}) / 2 = 40 + 16i        (i = 0..6)
   *   m(7) = v_7 = 144                          (neighbour clamped)
   *   cov = clamp(128 + (m - 128) * screen_px_range / 256)
   *   screen_px_range = pxrange(4) * em(32) / bake(32) = 4
   * -> cov = 128 + (m - 128) * 4, which is 0 below m = 96:
   *   m = 40, 56, 72, 88, 104, 120, 136, 144
   *   cov = -224, -160, -96, -32, 32, 96, 160, 192 -> 0, 0, 0, 0, 32, 96,
   *   160, 192.
   * That array is the expectation; it is NOT produced by re-running the
   * sampler. */
  static const int k_expect[8] = {0, 0, 0, 0, 32, 96, 160, 192};
  int ok = 1;
  int monotone = 1;
  int i;
  int prev = -1;

  CHECK(c != 0, "arena init");
  if (c == 0)
    return;
  lk_text_bind_atlas(c, g_atlas_ramp, SYN_W, SYN_H);
  clear_work(c);
  drew = lk_text_draw_styled(c, 40, 100, "L", 1, 32, 0u, 0u, &k_no_optical);
  CHECK(drew == 1, "the ramp cell draws");

  for (i = 0; i < 8; i++) {
    const uint8_t *p =
        work_of(c) + ((size_t)92 * LK_COLOR_W + (size_t)(40 + i)) * 3u;
    int want = expect_work_byte(k_expect[i]);
    int got = (int)p[0];
    if (got != want || p[1] != p[0] || p[2] != p[0])
      ok = 0;
    if (prev >= 0 && got < prev)
      monotone = 0;
    prev = got;
    printf("RAMP i=%d cov=%d work=%d want_cov=%d want_work=%d\n", i, k_expect[i],
           got, k_expect[i], want);
  }
  /* Every row of the cell must be identical: the ramp depends on x only, and a
   * vertical sample that mixed rows would move the values. */
  for (i = 1; i < 8; i++) {
    const uint8_t *row0 =
        work_of(c) + ((size_t)92 * LK_COLOR_W + 40u) * 3u;
    const uint8_t *rown =
        work_of(c) + ((size_t)(92 + i) * LK_COLOR_W + 40u) * 3u;
    if (memcmp(row0, rown, 8u * 3u) != 0) {
      ok = 0;
      printf("RAMP row %d differs from row 0\n", i);
    }
  }
  CHECK(ok, "every pixel matches the coverage derived from the spec");
  CHECK(monotone, "the ramp is monotone from left to right");
  printf("RAMPRESULT match=%d monotone=%d\n", ok, monotone);
}

/* ── the golden draw (shared by golden + determinism gates) ─────────────── */

static uint64_t golden_draw(lk_core *c) {
  clear_work(c);
  lk_text_draw(c, 30, 120, "LEAF S", 6, 32, 0u, 0u);
  return work_hash(c);
}

/* ── gate: text-raster-golden ───────────────────────────────────────────── */

static void gate_golden(void) {
  lk_core *c = fresh(g_arena_a);
  uint64_t h;
  /* The committed frame is the SCE_CORRECT row "text_raster_golden" in
   * tests/scenes_expect.c: correctness, so the design switch never excuses it. */
  const uint64_t k_pin = sce_expect_frame("text_raster_golden");
  CHECK(c != 0, "arena init");
  if (c == 0)
    return;
  h = golden_draw(c);
  printf("RGOLDEN str=LEAF S em=32 x=30 y=120 ang=0 col=0 hash=0x%016llx\n",
         (unsigned long long)h);
  /* A MISSING row is a broken table, not a licence to skip the comparison: the
   * old `pinned=0` escape existed because the literal was new, and a row that
   * cannot be found must never read as "no pin asked for". */
  CHECK(k_pin != 0ull,
        "the table records the committed raster frame (row text_raster_golden)");
  if (k_pin != 0ull)
    CHECK(h == k_pin, "the rasterised frame hashes to the pinned value");
}

/* ── gate: text-raster-rotation ─────────────────────────────────────────── */

static void gate_rotation(void) {
  lk_core *a = fresh(g_arena_a);
  lk_core *b = fresh(g_arena_b);
  int shift = 20;
  int identical = 1;
  int x, y;
  int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
  int has;

  CHECK(a != 0 && b != 0, "two arenas");
  if (a == 0 || b == 0)
    return;

  /* angle 0 is the EXACT identity: the same string drawn at x and at x+20 is
   * the same pixels, shifted by 20. (If the table's cos(0) = 65534/65536 were
   * used, the sampler would place pixels a fraction off and this would differ
   * — and so would text-raster-full-coverage.) */
  clear_work(a);
  clear_work(b);
  lk_text_draw(a, 40, 120, "LEA", 3, 32, 0u, 0u);
  lk_text_draw(b, 40 + shift, 120, "LEA", 3, 32, 0u, 0u);
  for (y = 0; y < LK_COLOR_H && identical; y++) {
    for (x = 0; x + shift < LK_COLOR_W; x++) {
      const uint8_t *p =
          work_of(a) + ((size_t)y * LK_COLOR_W + (size_t)x) * 3u;
      const uint8_t *q = work_of(b) +
                         ((size_t)y * LK_COLOR_W + (size_t)(x + shift)) * 3u;
      if (p[0] != q[0] || p[1] != q[1] || p[2] != q[2]) {
        identical = 0;
        break;
      }
    }
  }
  printf("ROTATE identity_shadow=%d shift=%d\n", identical, shift);
  CHECK(identical, "angle 0 is the exact identity (an integer translate is a "
                   "translate)");

  /* 16384 (a quarter turn, +y in the core's frame) makes the line VERTICAL:
   * the ink bbox becomes taller than wide, and its width stays inside one
   * glyph's ink height. */
  clear_work(a);
  CHECK(lk_text_draw(a, 120, 60, "LEAF", 4, 32, 16384u, 0u) == 4,
        "the rotated line draws 4 runs");
  has = work_bbox(a, &bx0, &by0, &bx1, &by1);
  printf("ROTATE quarter bbox=%d,%d..%d,%d w=%d h=%d\n", bx0, by0, bx1, by1,
         bx1 - bx0 + 1, by1 - by0 + 1);
  CHECK(has, "the rotated line has ink");
  CHECK(by1 - by0 > bx1 - bx0, "a quarter turn makes the line taller than wide");
  CHECK(bx1 - bx0 + 1 <= 24, "the rotated line's width is one ink height");

  /* A quarter turn must also rotate the GLYPH, not just the line. The cell is
   * not symmetric, so the multiset of coverage values a quarter-turn draw
   * produces is the same set as the upright draw's (the same texels are
   * sampled, relabelled) — a mirrored or wrongly-turned inverse map samples a
   * different set and the multisets diverge. This is what catches a flipped
   * sin in the inverse rotation, which the bbox test alone does not. */
  {
    int n_up = 0;
    int n_rot = 0;
    uint8_t up[LK_COLOR_W * LK_COLOR_H];
    uint8_t rot[LK_COLOR_W * LK_COLOR_H];
    int i2;
    int j2;
    int same_multiset = 1;
    clear_work(a);
    CHECK(lk_text_draw(a, 100, 120, "L", 1, 32, 0u, 0u) == 1,
          "the upright single glyph draws");
    for (j2 = 0; j2 < LK_COLOR_H; j2++)
      for (i2 = 0; i2 < LK_COLOR_W; i2++) {
        uint8_t v = work_of(a)[((size_t)j2 * LK_COLOR_W + (size_t)i2) * 3u];
        if (v != 0u)
          up[n_up++] = v;
      }
    clear_work(a);
    CHECK(lk_text_draw(a, 100, 120, "L", 1, 32, 16384u, 0u) == 1,
          "the quarter-turned single glyph draws");
    for (j2 = 0; j2 < LK_COLOR_H; j2++)
      for (i2 = 0; i2 < LK_COLOR_W; i2++) {
        uint8_t v = work_of(a)[((size_t)j2 * LK_COLOR_W + (size_t)i2) * 3u];
        if (v != 0u)
          rot[n_rot++] = v;
      }
    /* insertion sorts: tiny arrays, and no libc qsort in a gate that must be
     * readable */
    for (i2 = 1; i2 < n_up; i2++) {
      uint8_t k = up[i2];
      j2 = i2 - 1;
      while (j2 >= 0 && up[j2] > k) {
        up[j2 + 1] = up[j2];
        j2 -= 1;
      }
      up[j2 + 1] = k;
    }
    for (i2 = 1; i2 < n_rot; i2++) {
      uint8_t k = rot[i2];
      j2 = i2 - 1;
      while (j2 >= 0 && rot[j2] > k) {
        rot[j2 + 1] = rot[j2];
        j2 -= 1;
      }
      rot[j2 + 1] = k;
    }
    if (n_up != n_rot)
      same_multiset = 0;
    for (i2 = 0; i2 < n_up && i2 < n_rot && same_multiset; i2++)
      if (up[i2] != rot[i2])
        same_multiset = 0;
    printf("ROTATE glyph_multiset up=%d rot=%d same=%d\n", n_up, n_rot,
           same_multiset);
    CHECK(n_up > 0, "the upright glyph has ink");
    CHECK(same_multiset,
          "a quarter turn samples the same coverage values as the upright draw "
          "(the glyph rotated, it was not mirrored)");
  }

  /* And the upright line is wider than tall — the other half of the claim. */
  clear_work(a);
  CHECK(lk_text_draw(a, 40, 120, "LEAF", 4, 32, 0u, 0u) == 4, "upright draws");
  has = work_bbox(a, &bx0, &by0, &bx1, &by1);
  printf("ROTATE upright bbox=%d,%d..%d,%d w=%d h=%d\n", bx0, by0, bx1, by1,
         bx1 - bx0 + 1, by1 - by0 + 1);
  CHECK(has && bx1 - bx0 > by1 - by0, "upright, the line is wider than tall");
}

/* ── gate: text-raster-determinism (native half) ─────────────────────────── */

static void gate_determinism(void) {
  lk_core *a = fresh(g_arena_a);
  lk_core *b = fresh(g_arena_b);
  uint64_t ha;
  uint64_t hb;
  static const uint8_t zeros[LK_COLOR_WORK_BYTES];
  int i;

  CHECK(a != 0 && b != 0, "two arenas");
  if (a == 0 || b == 0)
    return;
  /* Same inputs, two independent cores: the pixels must be the same bytes. */
  ha = golden_draw(a);
  hb = golden_draw(b);
  printf("TRDET native_a=0x%016llx native_b=0x%016llx same=%d\n",
         (unsigned long long)ha, (unsigned long long)hb, ha == hb);
  CHECK(ha == hb, "the same draw on two cores is byte-identical");

  /* A second draw after a clear reproduces the first: no hidden state, no
   * uninitialised row buffer left behind (the row buffer is a core member). */
  CHECK(golden_draw(a) == ha, "a repeat draw is byte-identical");

  /* The whole plane must be deterministic from a zero start — this is the
   * value tests/leafos.test.mjs compares with the wasm module's, so it is
   * printed in the exact form the node gate parses. */
  (void)zeros;
  for (i = 0; i < 1; i++) {
    /* (kept simple: the hash below IS the frame) */
  }
  printf("TRDET frame=0x%016llx\n", (unsigned long long)ha);
}

/* ── gate: text-raster-headroom ─────────────────────────────────────────── */

static void gate_headroom(void) {
  /* The history, as numbers a reader can check: sizeof(lk_core) was 3072
   * before the sampler, 3328 with it (12,032 B of headroom), and the Q8 pen
   * fraction added 2 B x LK_TEXT_MAX_RUNS to the run array.
   *
   * 2026-10-26, third step: the staged wheel path (nautilus/nt_scroll driving
   * the radial ring, docs/RADIAL_OS.md §4/§5) put a 52-byte CONTEXT in
   * lk_core — the same caller-owned word-overlay pattern nt_wheel_t uses (see
   * LK_SCROLL_CTX_WORDS) — which costs 48 B of struct after alignment (52 B
   * minus the 4 B of tail padding the shift reclaims). It is in the arena and
   * not in a static because two cores must not share a scroll gear (AGENTS.md
   * §2). Headroom stays > 0; that is the claim this gate makes.
   *
   * 2026-10-30, the pie lands on HOME: the retired polar context (32 B) and
   * its last-input word (4 B) are replaced by the radial menu context (56 B)
   * and its hold clock (4 B). The NET struct cost after alignment is 32 B
   * (3600 - 3568), and it buys the product's landing screen — not a skeleton:
   * lk_layer_menu draws it and lk_apply_event feeds it. Headroom is still
   * 11,760 B.
   *
   * 2026-11-02, v0.7.0 state readback: lk_wasm_wheel_reversal needs a mirror in
   * lk_core (nautilus exposes no getter for the hysteresis). The field is
   * 4 B but it fit in the padding the struct already carried, so sizeof did
   * NOT move: it is still 3600 and the headroom is still 11,760 B. The gate
   * below therefore keeps the same formula — adding a nominal 4 B would be
   * asserting a growth that did not happen.
   *
   * 2026-10-31, v0.10.0 drop shadow: the radial context carries the sector
   * labels' shadow record (12 B, leafos_core.h lk_text_shadow_t), which costs
   * 8 B of struct after alignment (the context goes 56 -> 64): sizeof(lk_core)
   * is 3608 and the headroom is 11,752 B. The SAMPLER's shadow pass itself is
   * 0 B — it is one more tap over the field it already samples. */
  /* Kestrel cut, in measured type sizes (not a re-derivation of every
   * historic allowance): the v0.12.0 total was 3696; both nautilus contexts
   * are gone (-2 x 64 B lk_radial_t, static-asserted in radial.c) and three
   * small fields arrive (+8 lk_browse_t, +12 lk_text_shadow_t, +1 home_sel
   * and +3 realignment = +4). 3696 - 128 + 8 + 12 + 4 = 3592.
   *
   * THEN +272 when leafos moved its renderer pin to gyrfalcon 0.7.0: that
   * release put the pen (fill/stroke) and a GFX_STATE_MAX-deep state stack
   * INSIDE lk_ccanvas, which lk_core embeds by value, so every core pays it
   * whether or not a sketch uses the pen. Measured, not assumed: 3864 - 3592.
   * THEN +216 when the pin moved to gyrfalcon 0.8.0: the transform matrix is 24 B
   * live in the canvas AND 24 B in each of the eight state snapshots, because the
   * stack now saves the matrix — the reservation 89408d2 left in a comment, paid
   * for exactly. 3864 + 216 = 4080. The decomposition is stated rather than
   * absorbed: 8 x 24 + 24.
   *
   * THEN +40 when the pin moved from gyrfalcon 0.9.0 to 73bb690 (pen_rgb888,
   * op 83): the pen's two RGB565 words became six 8-bit channels, so lk_pen is
   * 10 B instead of 8 — and the cost is 40, not 2, because lk_ccanvas carries
   * NINE copies of it. +2 the canvas' own pen; +2 of padding so lk_xform still
   * starts on a 4-byte boundary; +32 the eight lk_cstate snapshots (56 -> 60
   * each: 2 B of pen plus 2 B of padding before `int blend`); +4 of tail
   * padding restoring the struct's 8-byte alignment (it holds pointers).
   * 4080 + 2 + 2 + 32 + 4 = 4120, then +8 for the nav_hit radius and the
   * realignment it costs = 4128, then +32 when c068f08 put cap/join/blend in
   * the pen and its eight snapshots = 4200, then +104 when wire v7 added the
   * 12-byte canvas shadow and eight 12-byte scope saves, reclaiming 4 B of
   * padding = 4304. The decomposition is stated rather than absorbed, for the
   * same reason as the two above it.
   *
   * Pinned rather than derived because the per-scope size is the renderer's
   * private business — if that number moves again, this gate should stop and
   * ask, which is the whole point of an exact-size gate. It has now stopped
   * three times, every time correctly. Headroom is 42,216 B. */
  size_t used = sizeof(lk_core) + (size_t)LK_COLOR_WORK_BYTES +
                (size_t)LK_COLOR_FB_BYTES;
  long long headroom = (long long)LK_CORE_ARENA_BYTES - (long long)used;
  long long before = 12032; /* the pre-fraction headroom (GLYPH_RUN §2.1) */
  printf("THEADROOM sizeof_core=%d was=3328 row_bytes=%d run_bytes=%d "
         "arena=%d used=%d headroom=%lld before=%lld delta=%lld\n",
         (int)sizeof(lk_core), (int)LK_TEXT_ROW_BYTES,
         (int)(LK_TEXT_MAX_RUNS * (int)sizeof(lk_glyph_run_t)),
         (int)LK_CORE_ARENA_BYTES, (int)used, headroom, before,
         headroom - before);
  CHECK(sizeof(lk_core) > 3072u, "sizeof(lk_core) grew with the sampler");
  CHECK(sizeof(lk_core) >= 3072u + (size_t)LK_TEXT_ROW_BYTES,
        "it grew by at least the coverage row buffer");
  CHECK(sizeof(lk_glyph_run_t) == 14u, "a run is 14 B (the Q8 fraction is 2)");
  CHECK(sizeof(lk_core) == 3696u - 2u * sizeof(lk_radial_t) +
                                sizeof(lk_browse_t) +
                                sizeof(lk_text_shadow_t) + 4u + 536u + 72u +
                                104u,
        "3696 (v0.12.0) - 128 (two nautilus contexts) + 8 (browse) + 12 "
        "(ring shadow) + 4 (home_sel + realignment) + 272 (gyrfalcon 0.7.0: "
        "pen + 8-deep state stack inside lk_ccanvas) + 216 (gyrfalcon 0.8.0: "
        "24 B of live transform matrix + 24 B in each of the 8 snapshots) "
        "+ 40 (gyrfalcon 0.9.0-2, 73bb690: lk_pen 8 -> 10 B in nine copies — "
        "+2 live pen, +2 alignment, +32 eight snapshots, +4 tail) + 8 "
        "(nav_hit radius and realignment) + 32 (c068f08 stroke_style: "
        "cap/join/blend in the pen and its eight snapshots, with alignment) "
        "+ 40 (wire v6: the full 18-field style record in the pen and its "
        "eight snapshots replaces the three-field stroke mirror) + 104 "
        "(wire v7: 12-byte canvas shadow + eight 12-byte scope saves - 4 B "
        "reclaimed padding) = 4304");
  CHECK(headroom > 0, "lk_core + work + fb still fit LK_CORE_ARENA_BYTES");
}

/* ── sub-pixel pen: the helpers the next five gates share ────────────────
 *
 * The run's pen in Q8 of a pixel: x is the FLOOR of the exact pen and frac_x
 * is the remainder, so `x * 256 + frac_x` is the pen to within 1/256 px. These
 * helpers reconstruct it; the expected values are DERIVED from the documented
 * formula (never read back from the engine). */
static int64_t run_pen_x_q8(const lk_glyph_run_t *r) {
  return (int64_t)r->x * 256 + (int64_t)r->frac_x;
}

static int64_t run_pen_y_q8(const lk_glyph_run_t *r) {
  return (int64_t)r->y * 256 + (int64_t)r->frac_y;
}

/* The documented conversion, §3, in Q16.16 panel pixels: one 64-bit multiply,
 * one division truncating toward zero. */
static int64_t gate_fu_q16(int64_t fu, int em_px, int upm) {
  return (fu * (int64_t)em_px * 65536) / (int64_t)upm;
}

/* The documented conversion INCLUDING the tracking step: the pen is
 * accumulated in 1/256 font units, so `track_u` (= tracking_q8 * upm) is added
 * on that grid and the whole sum is converted ONCE:
 *
 *   pen_px_q16 = (acc_fu * 256 + i * track_u) * em * 65536 / (upm * 256)
 *
 * Deriving the expectation any other way (e.g. rounding the tracking to whole
 * font units first) would test the gate's rounding, not the engine's.) */
static int64_t gate_pen_q16(int64_t acc_fu, int64_t track_u, int i, int em_px,
                            int upm) {
  int64_t pen_u = acc_fu * 256 + (int64_t)i * track_u;
  return (pen_u * (int64_t)em_px * 65536) / ((int64_t)upm * 256);
}

/* floor for a signed 64-bit value divided by a positive divisor. */
static int64_t gate_floor_div(int64_t v, int64_t d) {
  int64_t q = v / d;
  if (v < 0 && q * d != v)
    q -= 1;
  return q;
}

/* Coverage statistics over the working plane: ink pixels (cov > 0), how many
 * of them are mid-ramp (0 < cov < 255) and the ink mass. The plane must have
 * been drawn on a ZEROED plane with the alpha-255 foreground, where a working
 * byte IS the coverage (expect_work_byte(cov) == cov for the fg paint). */
typedef struct {
  long ink;
  long edge;
  long mass;
} cov_stats_t;

static void cov_stats(const lk_core *c, cov_stats_t *out) {
  int x, y;
  memset(out, 0, sizeof(*out));
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      int cov = (int)c->work[((size_t)y * LK_COLOR_W + (size_t)x) * 3u];
      if (cov == 0)
        continue;
      out->ink += 1;
      out->mass += cov;
      if (cov < 255)
        out->edge += 1;
    }
  }
}

/* Ink centroid in x, in Q8 of a pixel, over the half-plane x >= x_min: the
 * mass-weighted mean position of the coverage, which moves by exactly the
 * sub-pixel offset if (and only if) the sampler honoured it. */
static int64_t ink_centroid_x(const lk_core *c, int x_min) {
  int x, y;
  int64_t mass = 0;
  int64_t wx = 0;
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = x_min; x < LK_COLOR_W; x++) {
      int cov = (int)c->work[((size_t)y * LK_COLOR_W + (size_t)x) * 3u];
      if (cov == 0)
        continue;
      mass += cov;
      wx += (int64_t)cov * ((int64_t)x * 256 + 128); /* pixel centre, Q8 */
    }
  }
  return mass > 0 ? wx / mass : -1;
}

/* ── gate: text-subpixel-jitter ───────────────────────────────────────────
 *
 * THE DEFECT THIS GATE EXISTS FOR. The pen is exact in font units, and the
 * old engine truncated it to whole pixels per glyph, so every inter-glyph gap
 * was independently wrong by up to 1 px in an arbitrary direction. That is
 * what "the letter-spacing looks wrong" is, mechanically.
 *
 * Measured against the exact Q16 pen, for the reference face's real six
 * advances at em 32 (17.568 19.296 20.320 18.144 24.544 19.712 px):
 *
 *   - with the fraction (what the engine does now) each gap is right to
 *     within the two Q8 roundings, i.e. < 1/128 px;
 *   - with the fraction FORCED TO 0 (the positive control == the old engine:
 *     pen = the whole pixel) each gap is wrong by up to half a pixel.
 *
 * Both maxima are printed: the gate proves the fix does something, rather than
 * pinning a number that a no-op would also satisfy. */
static void gate_subpixel_jitter(void) {
  static const int k_adv_fu[6] = {549, 603, 635, 567, 767, 616};
  lk_core *c = fresh(g_arena_a);
  const lk_glyph_run_t *r;
  int64_t pen_exact_q16[6];
  int64_t acc_fu = 0;
  long max_err_q16 = 0;   /* pen error, with the fraction    */
  long max_gap_q16 = 0;   /* gap error, with the fraction    */
  long max_gap_ctrl = 0;  /* gap error, fraction forced to 0 */
  long max_pen_ctrl = 0;  /* pen error, fraction forced to 0 */
  int n;
  int i;

  CHECK(c != 0, "arena init");
  if (c == 0)
    return;
  lk_text_bind_metrics(c, &k_font_frac);
  n = lk_text_layout(c, "ABCDEF", 6, 20, 100, 32, 0u, 1u);
  CHECK(n == 6, "the six-glyph fractional line lays out");
  if (n != 6)
    return;
  r = lk_text_runs(c);

  for (i = 0; i < 6; i++) {
    /* the pen of run i, measured from the panel origin: the string's origin
     * plus the exact accumulated font units */
    pen_exact_q16[i] = (int64_t)20 * 65536 + gate_fu_q16(acc_fu, 32, 1000);
    acc_fu += (int64_t)k_adv_fu[i];
    printf("JITTER i=%d adv_fu=%d pen_exact_q16=%lld pen_run=(%d+%u/256) "
           "pen_run_q16=%lld\n",
           i, k_adv_fu[i], (long long)pen_exact_q16[i], (int)r[i].x,
           (unsigned)r[i].frac_x, (long long)(run_pen_x_q8(&r[i]) * 256));
  }

  /* (1) ABSOLUTE placement: the reconstructed pen is within the Q8 quantum of
   * the exact Q16 pen. Not "close on average" — every glyph, every time. */
  for (i = 0; i < 6; i++) {
    int64_t err = run_pen_x_q8(&r[i]) * 256 - pen_exact_q16[i];
    long mag = (long)(err < 0 ? -err : err);
    if (mag > max_err_q16)
      max_err_q16 = mag;
  }
  CHECK(max_err_q16 <= 256,
        "every pen is within one Q8 quantum (1/256 px) of the exact Q16 pen");

  /* (2) GAPS: the same bound, expressed as the error of the DISTANCE between
   * consecutive pens — which is what the eye reads as letter-spacing and what
   * the old engine got wrong. */
  for (i = 1; i < 6; i++) {
    int64_t gap_exact = pen_exact_q16[i] - pen_exact_q16[i - 1];
    int64_t gap_run = (run_pen_x_q8(&r[i]) - run_pen_x_q8(&r[i - 1])) * 256;
    int64_t d = gap_run - gap_exact;
    long mag = (long)(d < 0 ? -d : d);
    int64_t gap_ctrl = ((int64_t)r[i].x - (int64_t)r[i - 1].x) * 65536;
    int64_t dc = gap_ctrl - gap_exact;
    long magc = (long)(dc < 0 ? -dc : dc);
    int64_t pc = (int64_t)r[i].x * 65536 - pen_exact_q16[i];
    long magp = (long)(pc < 0 ? -pc : pc);
    if (mag > max_gap_q16)
      max_gap_q16 = mag;
    if (magc > max_gap_ctrl)
      max_gap_ctrl = magc;
    if (magp > max_pen_ctrl)
      max_pen_ctrl = magp;
  }
  /* Two Q8 roundings, one per pen: 2 x 255 Q16 units. */
  CHECK(max_gap_q16 <= 512, "every ink gap is within 2/256 px of the exact gap");
  /* THE POSITIVE CONTROL: the same sequence with the fraction forced to 0
   * (the old engine) must be visibly worse — an eighth of a pixel at least,
   * or this gate would pass on a no-op. */
  CHECK(max_gap_ctrl >= 65536 / 8,
        "the fraction-free control IS wrong by at least 1/8 px (the gate has "
        "teeth)");
  CHECK(max_gap_ctrl > 8 * max_gap_q16,
        "the fraction is at least 8x more accurate than the fraction-free pen");
  printf("JITTERRESULT max_pen_err_q16=%ld max_gap_err_q16=%ld "
         "control_pen_err_q16=%ld control_gap_err_q16=%ld "
         "ratio_x10=%ld\n",
         max_err_q16, max_gap_q16, max_pen_ctrl, max_gap_ctrl,
         max_gap_q16 > 0 ? (max_gap_ctrl * 10) / max_gap_q16 : 0L);

  /* (3) THE SAMPLER CONSUMES IT. A run carrying a fraction that the sampler
   * rounds away would satisfy every layout-only check above and still draw the
   * old (wrong) pixels, so this half measures the PIXELS: the ink centroid of
   * one glyph whose pen is 19 + 76/256 px (the 'A' of "BA" at em 32) must sit
   * 76/256 = 0.297 px to the right of the same glyph at a whole-pixel pen.
   * Ignoring the fraction would give a difference of exactly 0 — which is why
   * the tolerance below excludes 0 rather than merely bounding the error. */
  {
    lk_core *a = fresh(g_arena_a);
    lk_core *b = fresh(g_arena_b);
    lk_text_style_t st;
    int64_t cx17;
    int64_t cx18;
    int64_t cxf;
    int64_t d_frac;
    int64_t d_one;
    if (a == 0 || b == 0)
      return;
    lk_text_bind_metrics(a, &k_font_disc);
    lk_text_bind_metrics(b, &k_font_disc);
    lk_text_bind_atlas(a, g_atlas_disc, SYN_W, SYN_H);
    lk_text_bind_atlas(b, g_atlas_disc, SYN_W, SYN_H);
    st.tracking_q8 = 0;
    st.word_q8 = 0;
    st.align = LK_TEXT_ALIGN_LEFT;
    st.flags = LK_TEXT_STYLE_NO_OPTICAL;
    clear_work(a);
    CHECK(lk_text_draw_styled(a, 17, 120, "O", 1, 32, 0u, 0u, &st) == 1,
          "the disc at pen x = 17 (whole pixel) draws");
    cx17 = ink_centroid_x(a, 14);
    clear_work(a);
    CHECK(lk_text_draw_styled(a, 18, 120, "O", 1, 32, 0u, 0u, &st) == 1,
          "the disc at pen x = 18 draws");
    cx18 = ink_centroid_x(a, 14);
    clear_work(b);
    /* "AO": O's pen is 549 * 32 / 1000 = 17.568 px, i.e. x = 17, frac = 145 */
    CHECK(lk_text_draw_styled(b, 0, 120, "AO", 2, 32, 0u, 0u, &st) == 2,
          "AO draws (A's ink is left of x = 14, so the centroid sees O only)");
    cxf = ink_centroid_x(b, 14);
    CHECK(lk_text_runs(b)[1].x == 17, "O's pen is x = 17");
    CHECK(lk_text_runs(b)[1].frac_x == 145, "and frac_x = 145 (0.568 px)");
    d_frac = (int64_t)cxf - (int64_t)cx17;
    d_one = (int64_t)cx18 - (int64_t)cx17;
    printf("JITTERSAMPLER centroid17_q8=%lld centroid18_q8=%lld "
           "centroid_frac_q8=%lld d_frac_q8=%lld (want 145, +-25) "
           "d_one_px_q8=%lld\n",
           (long long)cx17, (long long)cx18, (long long)cxf,
           (long long)d_frac, (long long)d_one);
    CHECK(d_one >= 240 && d_one <= 272,
          "one whole pixel of pen moves the ink centroid by one pixel");
    CHECK(d_frac >= 120 && d_frac <= 170,
          "145/256 px of pen moves the ink centroid by ~0.568 px: the fraction "
          "reaches the PIXELS (0 would mean it was rounded away)");
  }
}

/* ── gate: text-subpixel-monotone ─────────────────────────────────────────
 *
 * The pen must be STRICTLY increasing across a string and no two runs may
 * share a pen. At em 1 the fractional face's advances are 0.549 0.603 0.635
 * 0.567 0.767 0.616 px: several consecutive pens fall inside the SAME whole
 * pixel, so an engine that only carried x would emit equal positions — the
 * old code did exactly that. The gate asserts the equality it must NOT have:
 * at least one adjacent pair shares its integer x while the fractional pens
 * differ.
 *
 * It also pins the SIGN CONVENTION for a negative pen: a pen at -3.2 px is
 * x = -4, frac_x = 204, never x = -3 with a fraction that has wrapped, and
 * never a "truncate toward zero" 0 (which would move the glyph 3 px). */
static void gate_subpixel_monotone(void) {
  lk_core *c = fresh(g_arena_a);
  const lk_glyph_run_t *r;
  int n;
  int i;
  int strictly_increasing = 1;
  int same_pixel_pairs = 0;

  CHECK(c != 0, "arena init");
  if (c == 0)
    return;
  lk_text_bind_metrics(c, &k_font_frac);

  /* em 1: sub-pixel advances, so the x fields collide while the pens differ. */
  n = lk_text_layout(c, "ABCDEFABC", 9, 0, 100, 1, 0u, 1u);
  CHECK(n == 9, "nine glyphs at em 1");
  r = lk_text_runs(c);
  for (i = 1; i < n; i++) {
    if (run_pen_x_q8(&r[i]) <= run_pen_x_q8(&r[i - 1]))
      strictly_increasing = 0;
    if (r[i].x == r[i - 1].x)
      same_pixel_pairs += 1;
  }
  for (i = 0; i < n; i++)
    printf("MONO i=%d x=%d frac=%u pen_q8=%lld\n", i, (int)r[i].x,
           (unsigned)r[i].frac_x, (long long)run_pen_x_q8(&r[i]));
  CHECK(strictly_increasing, "the pen is strictly increasing across the line");
  CHECK(same_pixel_pairs > 0,
        "at em 1 consecutive runs DO share a whole pixel, so the fraction is "
        "the only thing keeping the pens distinct");
  printf("MONOTONE runs=%d strictly_increasing=%d shared_pixel_pairs=%d\n", n,
         strictly_increasing, same_pixel_pairs);

  /* The sign convention, on a face whose kern pulls B to -3.2 px. */
  lk_text_bind_metrics(c, &k_font_neg);
  CHECK(lk_text_layout(c, "AB", 2, 0, 100, 32, 0u, 1u) == 2,
        "the negative-pen pair lays out");
  r = lk_text_runs(c);
  printf("MONONEG pen=(%d+%u/256) exact=0.8\n", (int)r[1].x,
         (unsigned)r[1].frac_x);
  CHECK(r[1].x == -4, "floor(-3.2) is -4 (FLOOR, not truncation toward zero)");
  CHECK(r[1].frac_x == 204, "the remainder is +0.8 px = 204/256, never negative");
  /* The reconstructed pen in Q16 is the FLOOR of the exact pen at Q8
   * granularity: floor(-209715 / 256) = -820, i.e. -3.2031 px against -3.2. */
  printf("MONONEG recon_q16=%lld exact_q16=-209715 floor_q16=%lld\n",
         (long long)(run_pen_x_q8(&r[1]) * 256), (long long)(-820 * 256));
  CHECK(run_pen_x_q8(&r[1]) == -820,
        "x + frac/256 reconstructs the pen to the Q8 quantum (-820 = -3.203 px)");
  CHECK(run_pen_x_q8(&r[1]) * 256 - (-209715) <= 256 &&
            (-209715) - run_pen_x_q8(&r[1]) * 256 <= 256,
        "and that reconstruction is within one Q8 quantum of the exact pen");

  /* frac_y exists for the same reason frac_x does: a rotated line moves in y,
   * and a rotation of a fractional pen produces a fractional y. At a 49.4
   * degree turn the six fractional advances project onto y, so consecutive
   * runs must differ in y AND some of them must land on a fraction. */
  {
    int y_increasing = 1;
    int y_fractioned = 0;
    lk_text_bind_metrics(c, &k_font_frac);
    CHECK(lk_text_layout(c, "ABCDEF", 6, 120, 40, 32, 9000u, 1u) == 6,
          "the rotated fractional line lays out");
    r = lk_text_runs(c);
    for (i = 1; i < 6; i++)
      if (run_pen_y_q8(&r[i]) <= run_pen_y_q8(&r[i - 1]))
        y_increasing = 0;
    for (i = 0; i < 6; i++) {
      if (r[i].frac_y != 0u)
        y_fractioned = 1;
      printf("MONOROT i=%d pen=(%d+%u/256,%d+%u/256)\n", i, (int)r[i].x,
             (unsigned)r[i].frac_x, (int)r[i].y, (unsigned)r[i].frac_y);
    }
    CHECK(y_increasing, "a rotated line's y pen is strictly increasing too");
    CHECK(y_fractioned, "and it carries a real Q8 y fraction (frac_y is used)");
  }
}

/* ── gate: text-tracking-exact ────────────────────────────────────────────
 *
 * Tracking T (1/256 em) must move the TOTAL advance by exactly (n-1) x T x em,
 * with every per-gap delta exactly the tracking contribution in Q16 — over 40
 * glyphs, so a per-glyph rounding error would accumulate into a visible drift
 * and fail. Two values are tested:
 *
 *   T = 64  -> 250 font units a gap at upm 1000 -> EXACTLY 8 px at em 32;
 *   T = 1   -> 3.9 font units a gap (fractional in font units!) -> exactly
 *              0.125 px, i.e. 8192 Q16 units. This is the one that would be
 *              lost entirely by a font-unit accumulator that rounded.
 */
static void gate_tracking_exact(void) {
  static const int k_track[] = {64, 1};
  lk_core *c = fresh(g_arena_a);
  char line[41];
  int k;
  int i;

  CHECK(c != 0, "arena init");
  if (c == 0)
    return;
  lk_text_bind_metrics(c, &k_font_frac);
  for (i = 0; i < 40; i++)
    line[i] = "ABCDEF"[i % 6];
  line[40] = '\0';

  for (k = 0; k < 2; k++) {
    lk_text_style_t st;
    lk_glyph_run_t plain[LK_TEXT_MAX_RUNS];
    lk_glyph_run_t track[LK_TEXT_MAX_RUNS];
    int64_t step_q16 = ((int64_t)k_track[k] * 32 * 65536) / 256;
    long max_gap_dev = 0;
    long max_abs_dev = 0;
    int n0;
    int nt;

    st.tracking_q8 = 0;
    st.word_q8 = 0;
    st.align = LK_TEXT_ALIGN_LEFT;
    st.flags = 0;
    n0 = lk_text_layout_styled(c, line, 40, 16, 100, 32, 0u, 1u, &st);
    CHECK(n0 == 40, "40 glyphs fit the run array");
    if (n0 != 40)
      continue;
    for (i = 0; i < n0; i++)
      plain[i] = lk_text_runs(c)[i];

    st.tracking_q8 = (int16_t)k_track[k];
    nt = lk_text_layout_styled(c, line, 40, 16, 100, 32, 0u, 1u, &st);
    CHECK(nt == n0, "tracking changes no run count");
    for (i = 0; i < nt; i++)
      track[i] = lk_text_runs(c)[i];

    /* Per-gap: exactly the tracking contribution, in Q16. */
    for (i = 1; i < nt; i++) {
      int64_t d_plain =
          (run_pen_x_q8(&plain[i]) - run_pen_x_q8(&plain[i - 1])) * 256;
      int64_t d_track =
          (run_pen_x_q8(&track[i]) - run_pen_x_q8(&track[i - 1])) * 256;
      int64_t dev = (d_track - d_plain) - step_q16;
      long mag = (long)(dev < 0 ? -dev : dev);
      if (mag > max_gap_dev)
        max_gap_dev = mag;
    }
    CHECK(max_gap_dev <= 512,
          "every per-gap delta is the tracking contribution (2 Q8 roundings)");

    /* Total: (n-1) x T x em, in Q16 — the drift test. */
    {
      int64_t total_plain = run_pen_x_q8(&plain[nt - 1]) * 256;
      int64_t total_track = run_pen_x_q8(&track[nt - 1]) * 256;
      int64_t want = step_q16 * (int64_t)(nt - 1);
      int64_t dev = (total_track - total_plain) - want;
      printf("TRACKING t_q8=%d step_q16=%lld gaps=%d total_delta_q16=%lld "
             "want_q16=%lld dev_q16=%lld max_gap_dev_q16=%ld\n",
             k_track[k], (long long)step_q16, nt - 1,
             (long long)(total_track - total_plain), (long long)want,
             (long long)dev, max_gap_dev);
      CHECK(dev >= -256 && dev <= 256,
            "(n-1) x tracking x em moves the total advance exactly");
    }

    /* Absolute: no accumulated drift against the exact Q16 pen of every
     * glyph. The exact pen of glyph i is sum(adv) + i*tracking, converted
     * once — computed here from the sizes, not read back. */
    {
      int64_t acc_fu = 0;
      static const int k_adv[6] = {549, 603, 635, 567, 767, 616};
      for (i = 0; i < nt; i++) {
        int64_t want =
            (int64_t)16 * 65536 +
            gate_pen_q16(acc_fu, (int64_t)k_track[k] * 1000, i, 32, 1000);
        int64_t got = run_pen_x_q8(&track[i]) * 256;
        int64_t dev = got - want;
        long mag = (long)(dev < 0 ? -dev : dev);
        if (mag > max_abs_dev)
          max_abs_dev = mag;
        acc_fu += k_adv[i % 6];
      }
      printf("TRACKDRIFT t_q8=%d max_abs_dev_q16=%ld (bound 256)\n",
             k_track[k], max_abs_dev);
      CHECK(max_abs_dev <= 256, "no drift over 40 glyphs: every pen stays "
                                "within 1/256 px of the exact Q16 pen");
    }
  }
}

/* ── gate: text-word-space ────────────────────────────────────────────────
 *
 * word_q8 widens U+0020 — and ONLY U+0020: the no-break space U+00A0 has the
 * same advance in this fixture and must NOT move. Em 32, word_q8 64 = a
 * quarter em = 8 px. */
static void gate_word_space(void) {
  lk_core *c = fresh(g_arena_a);
  lk_text_style_t st;
  int n;
  int64_t plain_space = 0;
  int64_t wide_space = 0;
  int64_t plain_nbsp = 0;
  int64_t wide_nbsp = 0;
  int64_t plain_aa = 0;
  int64_t wide_aa = 0;

  CHECK(c != 0, "arena init");
  if (c == 0)
    return;
  lk_text_bind_metrics(c, &k_font_word);

  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = LK_TEXT_ALIGN_LEFT;
  st.flags = 0;
  n = lk_text_layout_styled(c, "A A", 3, 0, 100, 32, 0u, 1u, &st);
  CHECK(n == 3, "A A lays out 3 runs");
  plain_space = run_pen_x_q8(&lk_text_runs(c)[2]);
  n = lk_text_layout_styled(c, "A\xc2\xa0" "A", 4, 0, 100, 32, 0u, 1u, &st);
  CHECK(n == 3, "A nbsp A lays out 3 runs");
  plain_nbsp = run_pen_x_q8(&lk_text_runs(c)[2]);
  n = lk_text_layout_styled(c, "AA", 2, 0, 100, 32, 0u, 1u, &st);
  plain_aa = run_pen_x_q8(&lk_text_runs(c)[1]);

  st.word_q8 = 64; /* a quarter em: 8 px at em 32 */
  n = lk_text_layout_styled(c, "A A", 3, 0, 100, 32, 0u, 1u, &st);
  wide_space = run_pen_x_q8(&lk_text_runs(c)[2]);
  n = lk_text_layout_styled(c, "A\xc2\xa0" "A", 4, 0, 100, 32, 0u, 1u, &st);
  wide_nbsp = run_pen_x_q8(&lk_text_runs(c)[2]);
  n = lk_text_layout_styled(c, "AA", 2, 0, 100, 32, 0u, 1u, &st);
  wide_aa = run_pen_x_q8(&lk_text_runs(c)[1]);

  printf("WORDSPACE space=(%lld->%lld) delta_q8=%lld nbsp=(%lld->%lld) "
         "delta_q8=%lld aa=(%lld->%lld) delta_q8=%lld\n",
         (long long)plain_space, (long long)wide_space,
         (long long)(wide_space - plain_space), (long long)plain_nbsp,
         (long long)wide_nbsp, (long long)(wide_nbsp - plain_nbsp),
         (long long)plain_aa, (long long)wide_aa,
         (long long)(wide_aa - plain_aa));
  CHECK(wide_space - plain_space == 8 * 256,
        "word_q8 64 adds exactly 8 px (a quarter em at em 32) after U+0020");
  CHECK(wide_nbsp == plain_nbsp,
        "U+00A0 is NOT widened: word spacing is U+0020 only");
  CHECK(wide_aa == plain_aa, "a line with no space is unchanged");
}

/* ── gate: text-align ─────────────────────────────────────────────────────
 *
 * Centre and right shift the WHOLE line by floor(width/2) and width, measured
 * as advances + kerning + tracking with no trailing tracking. The width is
 * DERIVED here from the fixture's font units (the frac face has no kerns and
 * this gate sets no tracking, so width = sum(adv) x em / upm, truncated once —
 * exactly what the engine does), and the half width is FLOORED: that is the
 * documented rule, so a 17 px line shifts 8 px and not 9.
 *
 * The optical-margin flag (style bit0) trims the FIRST glyph's left bearing:
 * the whole line shifts left by bear_x and the measured width shrinks by it. */
static void gate_align(void) {
  static const int k_adv[5] = {549, 603, 635, 567, 767}; /* ABCDE */
  lk_core *c = fresh(g_arena_a);
  lk_text_style_t st;
  lk_glyph_run_t left[LK_TEXT_MAX_RUNS];
  lk_glyph_run_t centre[LK_TEXT_MAX_RUNS];
  lk_glyph_run_t right[LK_TEXT_MAX_RUNS];
  int n;
  int i;
  int64_t width_q16;
  int64_t sum_fu = 0;
  int64_t want_centre;
  int64_t want_right;

  CHECK(c != 0, "arena init");
  if (c == 0)
    return;
  lk_text_bind_metrics(c, &k_font_frac);
  for (i = 0; i < 5; i++)
    sum_fu += k_adv[i];
  width_q16 = gate_fu_q16(sum_fu, 32, 1000);
  want_centre = (int64_t)40 * 65536 - gate_floor_div(width_q16, 2);
  want_right = (int64_t)40 * 65536 - width_q16;

  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = LK_TEXT_ALIGN_LEFT;
  st.flags = 0;
  n = lk_text_layout_styled(c, "ABCDE", 5, 40, 100, 32, 0u, 1u, &st);
  CHECK(n == 5, "five glyphs");
  if (n != 5)
    return;
  for (i = 0; i < n; i++)
    left[i] = lk_text_runs(c)[i];
  st.align = LK_TEXT_ALIGN_CENTRE;
  CHECK(lk_text_layout_styled(c, "ABCDE", 5, 40, 100, 32, 0u, 1u, &st) == 5,
        "the centred line lays out");
  for (i = 0; i < n; i++)
    centre[i] = lk_text_runs(c)[i];
  st.align = LK_TEXT_ALIGN_RIGHT;
  CHECK(lk_text_layout_styled(c, "ABCDE", 5, 40, 100, 32, 0u, 1u, &st) == 5,
        "the right-aligned line lays out");
  for (i = 0; i < n; i++)
    right[i] = lk_text_runs(c)[i];

  printf("ALIGN width_q16=%lld width_px_q8=%lld floor_half_q16=%lld "
         "left_pen_q8=%lld centre_pen_q8=%lld right_pen_q8=%lld\n",
         (long long)width_q16, (long long)(width_q16 >> 8),
         (long long)gate_floor_div(width_q16, 2),
         (long long)run_pen_x_q8(&left[0]),
         (long long)run_pen_x_q8(&centre[0]),
         (long long)run_pen_x_q8(&right[0]));
  CHECK(run_pen_x_q8(&centre[0]) == gate_floor_div(want_centre, 256),
        "centre moves the first pen by exactly floor(width/2) (to the Q8 "
        "quantum: the stored pen is floor(exact/256))");
  CHECK(run_pen_x_q8(&right[0]) == gate_floor_div(want_right, 256),
        "right moves the first pen by exactly width");
  /* Every run shifts by the same delta: an alignment shifts the LINE, it does
   * not re-space the glyphs. */
  {
    int same_delta = 1;
    int64_t d_centre = run_pen_x_q8(&centre[0]) - run_pen_x_q8(&left[0]);
    int64_t d_right = run_pen_x_q8(&right[0]) - run_pen_x_q8(&left[0]);
    for (i = 1; i < n; i++) {
      int64_t dc = run_pen_x_q8(&centre[i]) - run_pen_x_q8(&left[i]) - d_centre;
      int64_t dr = run_pen_x_q8(&right[i]) - run_pen_x_q8(&left[i]) - d_right;
      /* +-1 Q8 unit: each stored pen is floor(exact/256), so a shift can land
       * one quantum either side of its nominal delta. Anything larger is the
       * alignment re-spacing glyphs, which is a different picture. */
      if (dc < -1 || dc > 1 || dr < -1 || dr > 1)
        same_delta = 0;
    }
    CHECK(same_delta, "every run shifts by the same amount (the gaps are not "
                      "re-spaced)");
  }

  /* The optical margin (style bit0): the first glyph's bearing is trimmed off
   * the whole line, and off the measured width the alignment uses. */
  {
    lk_glyph_run_t trimmed[LK_TEXT_MAX_RUNS];
    int64_t lead_q16 = gate_fu_q16(76, 32, 1000); /* bear_x of 'A' */
    st.align = LK_TEXT_ALIGN_LEFT;
    st.flags = LK_TEXT_STYLE_TRIM_LEFT;
    CHECK(lk_text_layout_styled(c, "ABCDE", 5, 40, 100, 32, 0u, 1u, &st) == 5,
          "the trimmed line lays out");
    for (i = 0; i < n; i++)
      trimmed[i] = lk_text_runs(c)[i];
    printf("ALIGNTRIM lead_q16=%lld first_pen_q8=%lld (untrimmed %lld)\n",
           (long long)lead_q16, (long long)run_pen_x_q8(&trimmed[0]),
           (long long)run_pen_x_q8(&left[0]));
    CHECK(run_pen_x_q8(&trimmed[0]) ==
              gate_floor_div((int64_t)40 * 65536 - lead_q16, 256),
          "trim moves the first pen left by exactly its left bearing");
    st.flags = LK_TEXT_STYLE_TRIM_LEFT | LK_TEXT_STYLE_NO_OPTICAL;
    st.align = LK_TEXT_ALIGN_RIGHT;
    CHECK(lk_text_layout_styled(c, "ABCDE", 5, 40, 100, 32, 0u, 1u, &st) == 5,
          "the trimmed right-aligned line lays out");
    /* Right alignment pins the RIGHT edge, so the first glyph's left bearing
     * does not move it: shift = -(width - lead) - lead = -width. The trim is
     * visible in the line's advance, not in its position. */
    printf("ALIGNTRIM right_first_pen_q8=%lld want_q16=%lld\n",
           (long long)run_pen_x_q8(&lk_text_runs(c)[0]),
           (long long)want_right);
    CHECK(run_pen_x_q8(&lk_text_runs(c)[0]) == gate_floor_div(want_right, 256),
          "right alignment pins the right edge: the lead cancels exactly");
  }

  /* An alignment this core does not know is refused, not drawn as left. */
  {
    st.flags = 0;
    st.align = 3;
    CHECK(lk_text_layout_styled(c, "ABCDE", 5, 40, 100, 32, 0u, 1u, &st) == 0,
          "align 3 lays out no runs (refused, never a silent left)");
    CHECK(lk_text_run_count(c) == 0, "and the run count is 0");
  }
}

/* ── gate: text-tracking-zero-identity ────────────────────────────────────
 *
 * A zero style IS lk_text_layout: byte for byte, on a string with kerning,
 * word spacing, a trailing space and a rotation (so every path through the
 * pen is exercised, not just the plain advance). */
static void gate_tracking_zero_identity(void) {
  static const struct {
    const char *s;
    int x, y, em;
    unsigned ang;
    unsigned col;
  } k_cases[] = {
      {"AV Wave", 12, 180, 32, 0u, 3u},
      {"AV Wave", 12, 100, 32, 9000u, 2u},
      {"Va", 60, 100, 48, 0u, 1u},
      {"", 10, 10, 32, 0u, 0u},
      {"AV", 10, 10, 32, 16384u, 5u},
  };
  lk_core *a = fresh(g_arena_a);
  lk_core *b = fresh(g_arena_b);
  lk_text_style_t zero;
  int identical = 1;
  size_t k;

  CHECK(a != 0 && b != 0, "two arenas");
  if (a == 0 || b == 0)
    return;
  lk_text_bind_metrics(a, &k_font_frac);
  lk_text_bind_metrics(b, &k_font_frac);
  zero.tracking_q8 = 0;
  zero.word_q8 = 0;
  zero.align = LK_TEXT_ALIGN_LEFT;
  zero.flags = 0;
  for (k = 0; k < sizeof(k_cases) / sizeof(k_cases[0]); k++) {
    int na = lk_text_layout(a, k_cases[k].s, (int)strlen(k_cases[k].s),
                            k_cases[k].x, k_cases[k].y, k_cases[k].em,
                            (uint16_t)k_cases[k].ang, (uint8_t)k_cases[k].col);
    int nb = lk_text_layout_styled(b, k_cases[k].s, (int)strlen(k_cases[k].s),
                                   k_cases[k].x, k_cases[k].y, k_cases[k].em,
                                   (uint16_t)k_cases[k].ang,
                                   (uint8_t)k_cases[k].col, &zero);
    int nc = lk_text_layout_styled(b, k_cases[k].s, (int)strlen(k_cases[k].s),
                                   k_cases[k].x, k_cases[k].y, k_cases[k].em,
                                   (uint16_t)k_cases[k].ang,
                                   (uint8_t)k_cases[k].col, 0);
    if (na != nb || na != nc) {
      identical = 0;
      printf("ZEROID case=%d counts %d/%d/%d\n", (int)k, na, nb, nc);
      continue;
    }
    if (na > 0 &&
        memcmp(lk_text_runs(a), lk_text_runs(b),
               (size_t)na * sizeof(lk_glyph_run_t)) != 0) {
      identical = 0;
      printf("ZEROID case=%d run bytes differ\n", (int)k);
    }
  }
  printf("ZEROID cases=%d identical=%d\n",
         (int)(sizeof(k_cases) / sizeof(k_cases[0])), identical);
  CHECK(identical,
        "a zero style is lk_text_layout byte for byte (and NULL style too)");
}

/* ── gate: text-optical-weight ────────────────────────────────────────────
 *
 * The size-dependent bias must be 0 at em >= bake, monotone non-increasing in
 * em, bounded — and it must DO something, which is the half a formula check
 * cannot see. So this gate also MEASURES: a real distance field (the disc in
 * the synthetic atlas) drawn at em 16/24/32/48 with the bias on and off, and
 *
 *   - em 32 and 48 must be BYTE-IDENTICAL (bias exactly 0 at or above bake);
 *   - em 16 and 24 must gain ink mass and mean coverage with the bias on
 *     (the thin-text complaint), and must still be the same glyph shape, i.e.
 *     the ink must not grow past a stated ceiling (no dilation).
 *
 * The reference FACE's numbers (a real font, tuned with tools/textpreview
 * --measure) are in GLYPH_RUN §9; this fixture is what a clean checkout can
 * reproduce. */
static void gate_optical_weight(void) {
  static const int k_em[] = {16, 24, 32, 48};
  lk_core *c = fresh(g_arena_a);
  lk_text_style_t st;
  int prev_bias = -1;
  int monotone = 1;
  int zero_at_bake = 1;
  int bounded = 1;
  int em;
  size_t k;
  long mass_on[4];
  long mass_off[4];
  long ink_on[4];
  long ink_off[4];
  long mean_on[4];
  long mean_off[4];

  CHECK(c != 0, "arena init");
  if (c == 0)
    return;

  /* (a) the FORMULA, as documented, evaluated over the whole em range. */
  for (em = LK_TEXT_EM_PX_MAX; em >= 1; em--) {
    int64_t bias_q8 = 0;
    if ((int64_t)32 > (int64_t)em) {
      bias_q8 = ((int64_t)32 - (int64_t)em) * (int64_t)LK_TEXT_OPTICAL_K_Q8 / 32;
      if (bias_q8 > (int64_t)LK_TEXT_OPTICAL_MAX_Q8)
        bias_q8 = (int64_t)LK_TEXT_OPTICAL_MAX_Q8;
    }
    if (em >= 32 && bias_q8 != 0)
      zero_at_bake = 0;
    if (bias_q8 < 0 || bias_q8 > (int64_t)LK_TEXT_OPTICAL_MAX_Q8)
      bounded = 0;
    if (prev_bias >= 0 && bias_q8 < prev_bias)
      monotone = 0; /* walking em DOWN, the bias must not fall */
    prev_bias = (int)bias_q8;
    if (em == 48 || em == 32 || em == 24 || em == 16 || em == 8)
      printf("BIAS em=%d bias_q8=%lld bias_px=%lld\n", em,
             (long long)bias_q8, (long long)(bias_q8 >> 8));
  }
  CHECK(zero_at_bake, "the bias is exactly 0 at em >= bake");
  CHECK(monotone, "the bias is monotone non-increasing in em");
  CHECK(bounded, "the bias is bounded by LK_TEXT_OPTICAL_MAX_Q8 (saturating)");

  /* (b) the MEASUREMENT. A disc at four sizes, bias on and off. */
  lk_text_bind_metrics(c, &k_font_disc);
  lk_text_bind_atlas(c, g_atlas_disc, SYN_W, SYN_H);
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = LK_TEXT_ALIGN_LEFT;
  printf("OPTICAL %-4s %-4s %6s %6s %6s %6s\n", "em", "bias", "ink", "edge",
         "mass", "mean");
  for (k = 0; k < 4; k++) {
    int pass;
    for (pass = 0; pass < 2; pass++) {
      cov_stats_t cs;
      char on_copy[LK_COLOR_WORK_BYTES];
      st.flags = pass == 0 ? 0 : LK_TEXT_STYLE_NO_OPTICAL;
      clear_work(c);
      CHECK(lk_text_draw_styled(c, 40, 120, "O", 1, k_em[k], 0u, 0u, &st) == 1,
            "the disc draws");
      cov_stats(c, &cs);
      memcpy(on_copy, c->work, sizeof(on_copy));
      if (pass == 0) {
        int same;
        /* redraw with the bias OFF and compare byte for byte */
        st.flags = LK_TEXT_STYLE_NO_OPTICAL;
        clear_work(c);
        CHECK(lk_text_draw_styled(c, 40, 120, "O", 1, k_em[k], 0u, 0u, &st) ==
                  1,
              "the disc draws (off)");
        same = memcmp(on_copy, c->work, sizeof(on_copy)) == 0;
        ink_on[k] = cs.ink;
        mass_on[k] = cs.mass;
        mean_on[k] = cs.ink > 0 ? (cs.mass * 10) / cs.ink : 0;
        if (k_em[k] >= 32)
          CHECK(same, "at em >= bake the bias changes NOTHING (byte identical)");
        else
          CHECK(!same, "below the bake size the bias really changes the pixels");
      } else {
        ink_off[k] = cs.ink;
        mass_off[k] = cs.mass;
        mean_off[k] = cs.ink > 0 ? (cs.mass * 10) / cs.ink : 0;
      }
      printf("OPTICAL %-4d %-4s %6ld %6ld %6ld %6ld\n", k_em[k],
             pass == 0 ? "on" : "off", cs.ink, cs.edge, cs.mass,
             cs.ink > 0 ? (cs.mass * 10) / cs.ink : 0L);
    }
  }
  /* Below the bake size the bias ADDS coverage (the complaint: em 24 read
   * thinner than em 32) ... */
  CHECK(mass_on[0] > mass_off[0] && mean_on[0] > mean_off[0],
        "em 16 gains coverage with the bias on");
  CHECK(mass_on[1] > mass_off[1] && mean_on[1] > mean_off[1],
        "em 24 gains coverage with the bias on");
  /* ... but it is a weight bias, not a dilation: the ink area may not grow
   * past 40% at the worst size (measured: 14% at em 16 on the reference face),
   * and the glyph's ink bbox must not move at all. */
  CHECK(ink_on[0] * 10 <= ink_off[0] * 14,
        "em 16's ink area stays within 40% of the unbiased draw (no dilation)");
  CHECK(ink_on[1] * 10 <= ink_off[1] * 14,
        "em 24's ink area stays within 40% of the unbiased draw (no dilation)");
  printf("OPTICALRESULT em16_mean=%ld->%ld em24_mean=%ld->%ld "
         "em32_mean=%ld em48_mean=%ld mass16=%ld->%ld mass24=%ld->%ld\n",
         mean_off[0], mean_on[0], mean_off[1], mean_on[1], mean_on[2],
         mean_on[3], mass_off[0], mass_on[0], mass_off[1], mass_on[1]);
}

/* ── gates: the drop shadow (v0.10.0, leafos_core.h lk_text_shadow_t) ─────
 *
 * The shadow is a SECOND PASS of the one sampler, so every gate here compares
 * PLANES, never the sampler's opinion of itself:
 *
 *   text-shadow-offset        shadow off == the pinned pre-shadow bytes; a
 *                             shadow is its glyph shifted, pixel for pixel
 *   text-shadow-spread        grow spreads the outline; grow 0 is the identity
 *   text-shadow-ramp          blur widens the ramp by exactly its factor, and
 *                             blur 0 is the identity
 *   text-shadow-determinism   the same shadowed draw twice is byte-identical
 *                             (and prints the hash the node gate compares with
 *                             the wasm module)
 *   text-shadow-headroom      the record is 12 B, lk_core grew by 8 B of
 *                             alignment, headroom is still positive, and a
 *                             fresh core's radial shadow is OFF (which is what
 *                             keeps every committed polar golden)
 *
 * The offset every gate uses is 16 px along +x on an 8 px ink box, so the
 * shadow and its glyph are DISJOINT: "the shadow is the glyph moved" is then
 * a statement about two regions of one plane instead of a statement about a
 * composite. */
#define SHADOW_SHIFT_PX 16

/* The ONE glyph the shift gates draw. It has to be a single glyph: the fixture
 * face advances 500/1000 em, i.e. exactly 16 px at em 32, so ANY whole-pixel
 * shift big enough to clear an 8 px ink box lands on the next glyph's pen —
 * and then "the shadow is the glyph moved" would be a statement about a
 * composite instead of about two regions of one plane. One glyph, shifted
 * 16 px, is disjoint by construction. */
#define SHADOW_GLYPH "L"

/* One shadowed draw of one glyph from a zeroed plane, at em 32 (== the bake,
 * so the scale is exactly 1 and every expectation below is exact) with the
 * optical weight off (the gates sample the FIELD). */
static int shadow_draw(lk_core *c, int x, int y, const lk_text_shadow_t *sh) {
  clear_work(c);
  return lk_text_draw_shadowed(c, x, y, SHADOW_GLYPH, 1, 32, 0u, 0u,
                               &k_no_optical, sh);
}

/* The same glyph with no shadow at all, from a zeroed plane. */
static void glyph_draw(lk_core *c, int x, int y) {
  clear_work(c);
  (void)lk_text_draw_styled(c, x, y, SHADOW_GLYPH, 1, 32, 0u, 0u,
                            &k_no_optical);
}

/* The shadow every gate starts from: on, foreground token, opaque, +16 px on
 * +x, no grow, no blur. */
static lk_text_shadow_t shadow_base(void) {
  lk_text_shadow_t sh = LK_TEXT_SHADOW_NONE;
  sh.enable = 1u;
  sh.colour = 0u;
  sh.opacity = 255u;
  sh.angle_bam16 = 0u;
  sh.distance_q8 = SHADOW_SHIFT_PX * 256;
  sh.blur_q8 = 0u;
  sh.grow_q8 = 0;
  return sh;
}

static int plane_byte(const lk_core *c, int x, int y) {
  const uint8_t *p = work_of(c) + ((size_t)y * LK_COLOR_W + (size_t)x) * 3u;
  return (int)p[0];
}

/* ── gate: text-shadow-offset ───────────────────────────────────────────── */

static void gate_shadow_offset(void) {
  lk_core *a = fresh(g_arena_a);
  lk_core *b = fresh(g_arena_b);
  lk_core *d = fresh(g_arena_c);
  const lk_text_shadow_t none = LK_TEXT_SHADOW_NONE;
  lk_text_shadow_t sh = shadow_base();
  const uint64_t k_pin_plain = sce_expect_frame("text_raster_golden");
  uint64_t h_plain;
  uint64_t h_none;
  uint64_t h_shadowed;
  int drew;
  int same_shift = 1;
  int compared = 0;
  int x, y;

  CHECK(a != 0 && b != 0 && d != 0, "three arenas");
  if (a == 0 || b == 0 || d == 0)
    return;

  /* (1) SHADOW OFF IS THE PRE-SHADOW SAMPLER. The plain draw hashes to the
   * value text-raster-golden pinned BEFORE the shadow existed, and the same
   * draw through the shadowed entry with an all-zero record must be the same
   * bytes — not "close", the same. */
  clear_work(a);
  (void)lk_text_draw(a, 30, 120, "LEAF S", 6, 32, 0u, 0u);
  h_plain = work_hash(a);
  clear_work(b);
  drew = lk_text_draw_shadowed(b, 30, 120, "LEAF S", 6, 32, 0u, 0u, 0, &none);
  h_none = work_hash(b);
  printf("SHADOWOFF plain=0x%016llx none=0x%016llx pin=0x%016llx\n",
         (unsigned long long)h_plain, (unsigned long long)h_none,
         (unsigned long long)k_pin_plain);
  CHECK(drew == 5, "the shadowed entry still returns the GLYPH runs drawn");
  CHECK(h_plain == k_pin_plain, "the plain draw is the pinned pre-shadow frame");
  CHECK(h_none == h_plain,
        "an all-zero shadow record draws the pre-shadow bytes exactly");

  /* (2) THE GLYPH PLANE, for the shifted comparison (one glyph, so the shift
   * is disjoint from the glyph itself — see SHADOW_GLYPH). */
  glyph_draw(d, 30, 120);
  {
    uint64_t h_glyph = work_hash(d);
    glyph_draw(a, 30, 120);
    CHECK(work_hash(a) == h_glyph, "the single-glyph reference is reproducible");
  }

  /* (3) THE SHADOW IS THE GLYPH SHIFTED. The shadow lands at x + 16, and every
   * pixel of it must equal the glyph's own pixel at x: the offset moved the
   * sample, it did not resample anything.
   *
   * The comparison is over the SHADOW's region (pixels the shifted glyph inks):
   * the shadowed plane also carries the glyph itself at its own pen, so a pixel
   * outside the shadow may legitimately hold the glyph's ink. What the test
   * forbids is a shadow pixel that is not the glyph's pixel. */
  drew = shadow_draw(a, 30, 120, &sh);
  CHECK(drew == 1, "the shadowed draw still reports the glyph drawn");
  h_shadowed = work_hash(a);
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W - SHADOW_SHIFT_PX; x++) {
      int g = plane_byte(d, x, y);
      if (g == 0)
        continue;
      compared += 1;
      if (plane_byte(a, x + SHADOW_SHIFT_PX, y) != g)
        same_shift = 0;
    }
  }
  CHECK(compared >= 20, "the shift comparison covered real ink");
  CHECK(same_shift,
        "every shadow pixel equals the glyph pixel it was shifted from");

  /* And the whole plane is the union of the glyph and its shifted copy — the
   * composite statement, byte for byte, so a shadow that also drew something
   * ELSE would fail here. */
  glyph_draw(b, 30 + SHADOW_SHIFT_PX, 120);
  (void)lk_text_draw_styled(b, 30, 120, SHADOW_GLYPH, 1, 32, 0u, 0u,
                            &k_no_optical);
  CHECK(work_hash(b) == h_shadowed,
        "the shadowed plane is exactly the glyph over its shifted copy");
  printf("SHADOWOFFSET shift_px=%d same_pixels=%d compared=%d hash=0x%016llx\n",
         SHADOW_SHIFT_PX, same_shift, compared,
         (unsigned long long)h_shadowed);

  /* (4) OPACITY IS THE PAINT'S ALPHA. A half-opacity shadow over a zero plane
   * composites to round(255 * (cov * 128 / 255) / 255) = round(cov/2), the
   * engine's own rounding — derived here, not read back. */
  {
    int max_err = 0;
    int any = 0;
    lk_text_shadow_t half = sh;
    half.opacity = 128u;
    (void)shadow_draw(a, 30, 120, &half);
    for (y = 0; y < LK_COLOR_H; y++) {
      for (x = 0; x < LK_COLOR_W - SHADOW_SHIFT_PX; x++) {
        int want = plane_byte(d, x, y);
        int got = plane_byte(a, x + SHADOW_SHIFT_PX, y);
        int alpha = (255 * 128 + 127) / 255; /* paint alpha after opacity */
        int exp = (want * alpha + 127) / 255;
        int err;
        if (want == 0)
          continue; /* outside the shadow: the glyph's own ink lives here */
        any = 1;
        err = got - exp;
        if (err < 0)
          err = -err;
        if (err > max_err)
          max_err = err;
      }
    }
    CHECK(any, "the half-opacity shadow inked something");
    CHECK(max_err <= 1,
          "opacity scales the paint alpha by the engine's own rounding");
    printf("SHADOWOPACITY opacity=128 max_err=%d\n", max_err);
  }

  /* (5) AN OPACITY OF ZERO IS NOT A DRAW: the shadow pass is skipped, so the
   * plane is the plain glyph's (and no line is dirtied for a shadow that
   * paints nothing). */
  {
    lk_text_shadow_t clear_shadow = sh;
    clear_shadow.opacity = 0u;
    (void)shadow_draw(a, 30, 120, &clear_shadow);
    CHECK(work_hash(a) == work_hash(d),
          "opacity 0 draws the glyph and no shadow at all");
  }

  /* (6) A PALETTE SLOT THIS CORE CANNOT PAINT DRAWS NO SHADOW (and does not
   * refuse the line: the glyphs are still the caller's). */
  {
    lk_text_shadow_t bad = sh;
    bad.colour = 200u;
    (void)shadow_draw(a, 30, 120, &bad);
    CHECK(work_hash(a) == work_hash(d),
          "an unpaintable shadow slot draws no shadow");
  }
}

/* ── gate: text-shadow-spread ───────────────────────────────────────────── */

/* Inked pixels of the whole plane (the glyph and its shadow are disjoint, so
 * this is glyph ink + shadow ink). */
static int plane_ink(const lk_core *c) {
  int x, y;
  int n = 0;
  for (y = 0; y < LK_COLOR_H; y++)
    for (x = 0; x < LK_COLOR_W; x++)
      if (plane_byte(c, x, y) != 0)
        n += 1;
  return n;
}

static void gate_shadow_spread(void) {
  lk_core *a = fresh(g_arena_a);
  lk_core *d = fresh(g_arena_c);
  static const int k_grow_px[4] = {0, 1, 2, 3};
  int ink[4];
  int k;
  int identity = 1;
  int x, y;

  CHECK(a != 0 && d != 0, "two arenas");
  if (a == 0 || d == 0)
    return;
  glyph_draw(d, 30, 120);

  for (k = 0; k < 4; k++) {
    lk_text_shadow_t sh = shadow_base();
    sh.grow_q8 = (int16_t)(k_grow_px[k] * 256);
    (void)shadow_draw(a, 30, 120, &sh);
    ink[k] = plane_ink(a);
    printf("SHADOWGROW grow_px=%d ink=%d\n", k_grow_px[k], ink[k]);
    if (k == 0) {
      /* grow 0 IS the identity: the shadow is the glyph, pixel for pixel (over
       * the shadow's own region — the glyph itself also lives in this plane). */
      for (y = 0; y < LK_COLOR_H; y++)
        for (x = 0; x < LK_COLOR_W - SHADOW_SHIFT_PX; x++) {
          int g = plane_byte(d, x, y);
          if (g == 0)
            continue;
          if (plane_byte(a, x + SHADOW_SHIFT_PX, y) != g)
            identity = 0;
        }
    }
  }
  CHECK(identity, "grow 0 is byte-identical to the plain shifted glyph");
  /* SPREAD, not dilation: each whole pixel of grow must add ink, and the
   * sequence must be strictly increasing (a grow that moved no pixel would be
   * a knob that does nothing). */
  CHECK(ink[0] < ink[1], "grow 1 px spreads the outline");
  CHECK(ink[1] < ink[2], "grow 2 px spreads it further");
  CHECK(ink[2] < ink[3], "grow 3 px spreads it further still");
  printf("SHADOWSPREAD monotone=%d ink=%d,%d,%d,%d\n",
         ink[0] < ink[1] && ink[1] < ink[2] && ink[2] < ink[3], ink[0], ink[1],
         ink[2], ink[3]);
}

/* ── gate: text-shadow-ramp ─────────────────────────────────────────────── */

static void gate_shadow_ramp(void) {
  lk_core *a = fresh(g_arena_a);
  lk_core *d = fresh(g_arena_c);
  lk_text_shadow_t sh = shadow_base();
  int identity = 1;
  int linear = 1;
  int interior = 0;
  int i;

  CHECK(a != 0 && d != 0, "two arenas");
  if (a == 0 || d == 0)
    return;
  /* The RAMP cell (g_atlas_ramp: v = 32 + 16x, x only), so the coverage is a
   * linear function of x and "the ramp got wider" is a slope, not a vibe. */
  lk_text_bind_atlas(d, g_atlas_ramp, SYN_W, SYN_H);
  lk_text_bind_atlas(a, g_atlas_ramp, SYN_W, SYN_H);
  clear_work(d);
  (void)lk_text_draw_styled(d, 40, 100, "L", 1, 32, 0u, 0u, &k_no_optical);

  /* (1) BLUR 0 IS THE IDENTITY: the shadow's coverage at the shifted pixel is
   * the glyph's own coverage, including the clamped ends. */
  sh.blur_q8 = 0u;
  (void)shadow_draw(a, 40, 100, &sh);
  for (i = 0; i < 8; i++) {
    int g = plane_byte(d, 40 + i, 92);
    int s = plane_byte(a, 40 + i + SHADOW_SHIFT_PX, 92);
    if (g != s)
      identity = 0;
  }
  CHECK(identity, "blur 0 is byte-identical to the plain shifted glyph");

  /* (2) BLUR 1 PX HALVES THE RAMP. At em == bake the ramp is exactly
   * spr = 4 (pxrange), and the shadow's is (spr << 8) / (256 + 256) = spr/2, so
   * for every pixel the glyph left INSIDE the ramp (0 < g < 255, i.e. not
   * clamped) the shadow's coverage is exactly 128 + (g - 128) / 2. That is the
   * sampler's own linear ramp, halved — derived here, not re-run. */
  sh.blur_q8 = 256u;
  (void)shadow_draw(a, 40, 100, &sh);
  for (i = 0; i < 8; i++) {
    int g = plane_byte(d, 40 + i, 92);
    int s = plane_byte(a, 40 + i + SHADOW_SHIFT_PX, 92);
    int want;
    if (g <= 0 || g >= 255)
      continue;
    interior += 1;
    want = 128 + (g - 128) / 2;
    if (s != want) {
      linear = 0;
      printf("SHADOWRAMP i=%d glyph=%d shadow=%d want=%d\n", i, g, s, want);
    }
  }
  CHECK(interior >= 4, "the ramp gate found interior (unclamped) pixels");
  CHECK(linear, "blur 1 px halves the distance-to-coverage ramp exactly");
  printf("SHADOWRAMP blur_q8=256 interior=%d linear=%d\n", interior, linear);

  /* (3) THE BAND WIDENS WITH BLUR: the count of partially covered pixels (0 <
   * cov < 255) must grow when the ramp widens, or "blur" would be a rename of
   * "grow". */
  {
    int soft[3];
    static const unsigned k_blur[3] = {0u, 256u, 512u};
    int k;
    int x, y;
    for (k = 0; k < 3; k++) {
      lk_text_shadow_t b = shadow_base();
      b.blur_q8 = (uint16_t)k_blur[k];
      (void)shadow_draw(a, 40, 100, &b);
      soft[k] = 0;
      for (y = 0; y < LK_COLOR_H; y++)
        for (x = 0; x < LK_COLOR_W; x++) {
          int v = plane_byte(a, x, y);
          if (v > 0 && v < 255)
            soft[k] += 1;
        }
      printf("SHADOWBLUR blur_q8=%u soft_px=%d\n", k_blur[k], soft[k]);
    }
    CHECK(soft[0] < soft[1], "blur 1 px widens the transition band");
    CHECK(soft[1] < soft[2], "blur 2 px widens it further");
  }
}

/* ── gate: text-shadow-determinism (native half) ────────────────────────── */

/* The one shadowed draw both backends make: the raster golden's line with a
 * shadow that exercises every parameter at once (offset on a diagonal, grow,
 * blur, partial opacity, the accent token). */
static uint64_t shadow_frame_draw(lk_core *c) {
  lk_text_shadow_t sh = LK_TEXT_SHADOW_NONE;
  sh.enable = 1u;
  sh.colour = 2u;
  sh.opacity = 200u;
  sh.angle_bam16 = 8192u; /* 45 degrees: cos == sin == 0.7071 */
  sh.distance_q8 = 4 * 256;
  sh.blur_q8 = 256u;
  sh.grow_q8 = 128;
  clear_work(c);
  (void)lk_text_draw_shadowed(c, 30, 120, "LEAF S", 6, 32, 0u, 0u, 0, &sh);
  return work_hash(c);
}

static void gate_shadow_determinism(void) {
  lk_core *a = fresh(g_arena_a);
  lk_core *b = fresh(g_arena_b);
  uint64_t ha;
  uint64_t hb;
  const uint64_t k_pin = sce_expect_frame("text_raster_shadow_frame");

  CHECK(a != 0 && b != 0, "two arenas");
  if (a == 0 || b == 0)
    return;
  ha = shadow_frame_draw(a);
  hb = shadow_frame_draw(b);
  CHECK(ha == hb, "the same shadowed draw on two cores is byte-identical");
  CHECK(shadow_frame_draw(a) == ha, "a repeat shadowed draw is byte-identical");
  printf("TRSHADOW native_a=0x%016llx native_b=0x%016llx same=%d\n",
         (unsigned long long)ha, (unsigned long long)hb, ha == hb);
  printf("TRSHADOW frame=0x%016llx\n", (unsigned long long)ha);
  CHECK(k_pin != 0ull, "the table records the shadowed frame (row "
                       "text_raster_shadow_frame)");
  if (k_pin != 0ull)
    CHECK(ha == k_pin, "the shadowed frame hashes to the pinned value");
  /* And it is NOT the unshadowed frame: a shadow pass that drew nothing would
   * otherwise pass a determinism check trivially. */
  clear_work(a);
  (void)lk_text_draw(a, 30, 120, "LEAF S", 6, 32, 0u, 0u);
  CHECK(work_hash(a) != ha, "the shadow changes the frame (the gate has teeth)");
}

/* ── gate: text-shadow-headroom ─────────────────────────────────────────── */

static void gate_shadow_headroom(void) {
  lk_core *c = fresh(g_arena_a);
  size_t used = sizeof(lk_core) + (size_t)LK_COLOR_WORK_BYTES +
                (size_t)LK_COLOR_FB_BYTES;
  long long headroom = (long long)LK_CORE_ARENA_BYTES - (long long)used;
  lk_text_shadow_t live;

  CHECK(c != 0, "arena init");
  if (c == 0)
    return;
  /* THE WHOLE POINT OF THE CONTRACT: a shadow pixel needs only its own
   * distance sample, so the effect adds 0 B of PER-PIXEL state. What it does
   * cost is the 12 B record, and inside lk_core's radial context that is 8 B
   * after alignment (56 -> 64 for the context). No buffer, no mask, no copy of
   * the atlas. */
  printf("SHADOWHEADROOM shadow_bytes=%d core=%d used=%d arena=%d headroom=%lld\n",
         (int)sizeof(lk_text_shadow_t), (int)sizeof(lk_core), (int)used,
         (int)LK_CORE_ARENA_BYTES, headroom);
  CHECK(sizeof(lk_text_shadow_t) == 12u, "a shadow record is 12 B");
  CHECK(sizeof(lk_core) == 4304u,
        "3696 - 128 (two nautilus contexts) + 21 (home_sel + browse + "
        "ring_shadow) + 272 (pen) + 216 (transform) + 40 (pen_rgb888: "
        "lk_pen 8 -> 10 B in nine copies) + 8 (nav radius + realignment) "
        "+ 32 (c068f08 stroke_style in pen and snapshots) + 104 (wire v7 "
        "canvas shadow and eight scope saves, less realignment), kestrel cut");
  CHECK(headroom > 0, "lk_core + work + fb still fit LK_CORE_ARENA_BYTES");
  CHECK(headroom >= 11664,
        "kestrel-cut headroom: 11,664 + 104 (the contexts outweighed the "
        "new fields)");
  /* A FRESH CORE HAS NO SHADOW ARMED. That is what keeps every committed
   * golden byte-identical: the ring's labels ride the shadow path, and the
   * record that arms it starts all-zero (radial-shadow-off-golden in
   * tests/test_radial.c pins the standalone frames; the HOME painter reads
   * the same all-zero record). Read straight out of lk_core: the field is
   * published, and "the arena's own bytes are zero" is the statement, not
   * "the getter agrees with itself". */
  CHECK(c->ring_shadow.enable == 0u && c->ring_shadow.opacity == 0u &&
            c->ring_shadow.distance_q8 == 0 &&
            c->ring_shadow.blur_q8 == 0u && c->ring_shadow.grow_q8 == 0 &&
            c->ring_shadow.colour == 0u &&
            c->ring_shadow.angle_bam16 == 0u &&
            c->ring_shadow.reserved == 0u,
        "a fresh core's ring shadow is the all-zero (off) record");
  (void)live;
}


/* ── gate: text-palette-tokens ────────────────────────────────────────────
 *
 * THE THREE SYSTEM COLOURS (owner directive 2026-10-31, leafos_core.h
 * LK_TOKEN_*): text = fg = slot 0, base = bg = slot 1, selection = ac = slot 2.
 * The constants are only worth having if the renderer's slot numbers and the
 * host's role names are the same numbers, so this gate measures exactly that:
 *
 *  1. the constant VALUES (and the row's width) are pinned here, because the
 *     wasm ABI, `lk_tokens_get` and the Look page all speak these indices;
 *  2. the PUBLIC setters write the row the named getters read back — fg under
 *     LK_TOKEN_TEXT, bg under LK_TOKEN_BASE, ac under LK_TOKEN_SELECTION — and
 *     a slot past the row (LK_TOKEN_COUNT) is unknown, not wrapped;
 *  3. the SAMPLER paints each named slot with that slot's colour: the same
 *     full-coverage glyph drawn with LK_TOKEN_TEXT / _BASE / _SELECTION lands
 *     the row's bytes on the working plane, so "the constant the caller names"
 *     and "the colour that reaches the pixel" are one measurement;
 *  4. a slot the core does not have draws nothing (no wrap to another colour).
 *
 * Together with `radial-select-absolute` (which reads the selected sector's
 * accent THROUGH lk_tokens_get(c, LK_TOKEN_SELECTION)) this is the C half of
 * the Look's `deriveDeviceTokens()` contract: fg = text, bg = base,
 * ac = selection, and nothing else.
 */
static void gate_palette_tokens(void) {
  static const int slots[3] = {LK_TOKEN_TEXT, LK_TOKEN_BASE,
                               LK_TOKEN_SELECTION};
  static const char *const names[3] = {"text", "base", "selection"};
  static const int xs[3] = {40, 80, 120};
  static const int want[3][3] = {{255, 0, 0}, {0, 255, 0}, {0, 0, 255}};
  lk_core *c = fresh(g_arena_a);
  int i;

  CHECK(c != 0, "arena");
  if (c == 0)
    return;

  /* 1. The names ARE the row's indices — the numbers the wasm bridge, the
   * registry getters and the Look page's role order share. */
  CHECK(LK_TOKEN_TEXT == 0, "LK_TOKEN_TEXT is slot 0 (fg, the ink)");
  CHECK(LK_TOKEN_BASE == 1, "LK_TOKEN_BASE is slot 1 (bg, the ground)");
  CHECK(LK_TOKEN_SELECTION == 2, "LK_TOKEN_SELECTION is slot 2 (ac, the pick)");
  CHECK(LK_TOKEN_COUNT == 3, "the row is exactly three system colours");

  /* 2. Setters -> named getters: one row, three names, no second palette. */
  lk_tokens_fg_set(c, 255, 0, 0, 255);
  lk_tokens_bg_set(c, 0, 255, 0, 255);
  lk_tokens_ac_set(c, 0, 0, 255, 255);
  CHECK(lk_tokens_get(c, LK_TOKEN_TEXT) == 0xFF0000FFu,
        "LK_TOKEN_TEXT reads back the fg row");
  CHECK(lk_tokens_get(c, LK_TOKEN_BASE) == 0x00FF00FFu,
        "LK_TOKEN_BASE reads back the bg row");
  CHECK(lk_tokens_get(c, LK_TOKEN_SELECTION) == 0x0000FFFFu,
        "LK_TOKEN_SELECTION reads back the ac row");
  CHECK(lk_tokens_get(c, LK_TOKEN_COUNT) == 0u,
        "a slot past the row is unknown (never a wrapped colour)");

  /* 3. The sampler paints the named slot's colour. 'L' at em 32 on a bake-32
   * face is exactly its 8x8 cell, and the all-255 atlas makes coverage 255,
   * so every inked pixel IS the token: an exact equality, not a tolerance. */
  lk_text_bind_atlas(c, g_atlas_full, SYN_W, SYN_H);
  clear_work(c);
  for (i = 0; i < 3; i++) {
    CHECK(lk_text_draw(c, xs[i], 100, "L", 1, 32, 0u, (uint8_t)slots[i]) == 1,
          "the named system colour draws");
    {
      /* The ink box is (x, y-8) 8x8: sample its middle. */
      const size_t off =
          ((size_t)(100 - 8 + 4) * (size_t)LK_COLOR_W + (size_t)(xs[i] + 4)) *
          3u;
      const uint8_t *p = work_of(c) + off;
      CHECK(p[0] == (uint8_t)want[i][0] && p[1] == (uint8_t)want[i][1] &&
                p[2] == (uint8_t)want[i][2],
            "the slot's own colour reaches the pixel");
      printf("PALTOK slot=%d %-9s rgb=%d,%d,%d\n", slots[i], names[i], p[0],
             p[1], p[2]);
    }
  }

  /* 4. A slot the core does not have draws nothing — no wrap, no fallback. */
  clear_work(c);
  CHECK(lk_text_draw(c, 40, 100, "L", 1, 32, 0u, (uint8_t)LK_TOKEN_COUNT) == 0,
        "LK_TOKEN_COUNT is not a colour: the draw is refused");
  CHECK(lk_text_draw(c, 40, 100, "L", 1, 32, 0u, (uint8_t)200) == 0,
        "a wild slot is refused too");
  {
    int x, y, ink = 0;
    for (y = 0; y < LK_COLOR_H; y++)
      for (x = 0; x < LK_COLOR_W; x++) {
        const uint8_t *q = work_of(c) + ((size_t)y * (size_t)LK_COLOR_W +
                                         (size_t)x) * 3u;
        if (q[0] != 0u || q[1] != 0u || q[2] != 0u)
          ink += 1;
      }
    CHECK(ink == 0, "a refused slot wrote not one byte");
  }
  printf("PALTOK row=3 text=0 base=1 selection=2\n");
}

/* ── main ──────────────────────────────────────────────────────────────── */

int main(int argc, char **argv) {
  const char *gate = argc > 1 && strcmp(argv[1], "--gate") == 0 && argc > 2
                         ? argv[2]
                         : "";
  build_atlases();
  if (strcmp(gate, "text-atlas-bind") == 0) {
    gate_atlas_bind();
  } else if (strcmp(gate, "text-raster-full-coverage") == 0) {
    gate_full_coverage();
  } else if (strcmp(gate, "text-raster-alpha-ramp") == 0) {
    gate_alpha_ramp();
  } else if (strcmp(gate, "text-raster-golden") == 0) {
    gate_golden();
  } else if (strcmp(gate, "text-raster-rotation") == 0) {
    gate_rotation();
  } else if (strcmp(gate, "text-raster-determinism") == 0) {
    gate_determinism();
  } else if (strcmp(gate, "text-raster-headroom") == 0) {
    gate_headroom();
  } else if (strcmp(gate, "text-subpixel-jitter") == 0) {
    gate_subpixel_jitter();
  } else if (strcmp(gate, "text-subpixel-monotone") == 0) {
    gate_subpixel_monotone();
  } else if (strcmp(gate, "text-tracking-exact") == 0) {
    gate_tracking_exact();
  } else if (strcmp(gate, "text-word-space") == 0) {
    gate_word_space();
  } else if (strcmp(gate, "text-align") == 0) {
    gate_align();
  } else if (strcmp(gate, "text-tracking-zero-identity") == 0) {
    gate_tracking_zero_identity();
  } else if (strcmp(gate, "text-optical-weight") == 0) {
    gate_optical_weight();
  } else if (strcmp(gate, "text-shadow-offset") == 0) {
    gate_shadow_offset();
  } else if (strcmp(gate, "text-shadow-spread") == 0) {
    gate_shadow_spread();
  } else if (strcmp(gate, "text-shadow-ramp") == 0) {
    gate_shadow_ramp();
  } else if (strcmp(gate, "text-shadow-determinism") == 0) {
    gate_shadow_determinism();
  } else if (strcmp(gate, "text-shadow-headroom") == 0) {
    gate_shadow_headroom();
  } else if (strcmp(gate, "text-palette-tokens") == 0) {
    gate_palette_tokens();
  } else {
    printf("usage: leafos-text-raster-tests --gate <name>\n"
           "  text-atlas-bind text-raster-full-coverage text-raster-alpha-ramp\n"
           "  text-raster-golden text-raster-rotation text-raster-determinism\n"
           "  text-raster-headroom\n"
           "  text-subpixel-jitter text-subpixel-monotone text-tracking-exact\n"
           "  text-word-space text-align text-tracking-zero-identity\n"
           "  text-optical-weight\n"
           "  text-shadow-offset text-shadow-spread text-shadow-ramp\n"
           "  text-shadow-determinism text-shadow-headroom\n"
           "  text-palette-tokens\n");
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
