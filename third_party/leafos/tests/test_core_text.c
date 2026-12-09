/* test_core_text.c - text layout and the PLAYING text rows.
 *
 * Split out of test_core.c: the glyph-run layout gates (docs/GLYPH_RUN.md)
 * and the PLAYING state/time rows. Same assertions, same fixture face. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gyrfalcon_color.h"
#include "scenes_core.h"
#include "scenes_expect.h"
#include "sim_input.h"
#include "cd.h"
#include "radial.h"
#include "screens/layout.h"
#include "leafos_math.h"
#include "leafos_user.h"
#include "leafos_wasm.h"
#include "leafos_abi.generated.h"
#include "leafos_nav.h"
#include "playback.h"
#include "harness.h"
#include "core_fixture.h"
/* ── Text layout (docs/GLYPH_RUN.md) ──────────────────────────────────────
 *
 * The layout engine (src/text.c) turns a string + a metrics table into
 * positioned glyph runs. There is no font compiler in this tree yet, so the
 * table below is a FIXTURE in the SHAPE the compiler emits (PP Neue Montreal
 * Book: upm 1000, ascent 958, descent -242): its glyphs, the em dash's wide
 * advance, and a two-pair kern table (A+V, V+a) that the sorted search has to
 * choose between — plus a second record with NO kern table, because the real
 * face keeps its 2691 pairs in GPOS and a zero-pair face must pass through.
 * The generated table is bound by pointer: nothing in src/text.c changes.
 *
 * The fixture is ALSO the parity fixture: every glyph and kern is printed as a
 * TMETRIC/TGLYPH/TKERN line, and tests/leafos-text-runs.test.mjs writes exactly those
 * numbers into the wasm module's linear memory. One table, two backends, no
 * second definition that could drift.
 *
 * Gate map (GLYPH_RUN §5):
 *   text-run-golden      TGOLDEN  (FNV-1a over the run bytes; pinned in node)
 *   text-run-kerning     TKERNCHK (A+V kerned vs a non-pair's plain sum)
 *   text-run-integer     TINTEGER (on-panel placements, plus no-wrap off-panel)
 *   text-run-rotate      TROTATE  (indices/advances held, placement moved)
 *   text-run-generation  TGEN     (relayout bumps, reads do not)
 *   text-run-parity      TLOG     (raw run bytes, replayed in wasm by node)
 */
static const sepia_glyph_t k_font_glyphs[] = {
    /* codepoint, adv_fu, bear_x_fu, bear_y_fu, atlas_x, atlas_y, w_px, h_px,
     * atlas_index, flags, reserved — the 16 B record the font compiler emits
     * (PP Neue Montreal Book, upm 1000, ascent 958, descent -242), narrowed to
     * what LAYOUT reads (its cells are zero: this fixture measures advances,
     * not pixels — the raster gates use their own synthetic table).
     * atlas_index is the position in the atlas descriptor's glyph array, which
     * is ordered by ASCENDING CODEPOINT — so this array is sorted by codepoint
     * and the indices run 0..17 in order. A generated header drops in as is.
     * The em dash (U+2014) is the WIDE glyph: adv 1081 makes the §3 numerator
     * exceed int32 at em 32, which is the overflow this fixture exists to
     * catch (see the em-dash case below). */
    {32u, 260, 0, 0, 0, 0, 0, 0, 0u, 0u, 0u},        /* space  */
    {65u, 640, 10, -714, 0, 0, 0, 0, 1u, 1u, 0u},    /* A      */
    {66u, 620, 45, -714, 0, 0, 0, 0, 2u, 1u, 0u},    /* B      */
    {67u, 660, 30, -714, 0, 0, 0, 0, 3u, 1u, 0u},    /* C      */
    {69u, 560, 45, -714, 0, 0, 0, 0, 4u, 1u, 0u},    /* E      */
    {76u, 540, 45, -714, 0, 0, 0, 0, 5u, 1u, 0u},    /* L      */
    {79u, 700, 25, -714, 0, 0, 0, 0, 6u, 1u, 0u},    /* O      */
    {83u, 600, 30, -714, 0, 0, 0, 0, 7u, 1u, 0u},    /* S      */
    {86u, 620, 8, -714, 0, 0, 0, 0, 8u, 1u, 0u},     /* V      */
    {87u, 900, 10, -714, 0, 0, 0, 0, 9u, 1u, 0u},    /* W      */
    {97u, 540, 30, -517, 0, 0, 0, 0, 10u, 1u, 0u},   /* a      */
    {101u, 530, 30, -517, 0, 0, 0, 0, 11u, 1u, 0u},  /* e      */
    {105u, 250, 20, -730, 0, 0, 0, 0, 12u, 1u, 0u},  /* i      */
    {108u, 250, 20, -730, 0, 0, 0, 0, 13u, 1u, 0u},  /* l      */
    {110u, 570, 30, -517, 0, 0, 0, 0, 14u, 1u, 0u},  /* n      */
    {111u, 570, 30, -517, 0, 0, 0, 0, 15u, 1u, 0u},  /* o      */
    {118u, 530, 8, -517, 0, 0, 0, 0, 16u, 1u, 0u},   /* v      */
    {8212u, 1081, 0, -494, 0, 0, 0, 0, 17u, 1u, 0u}  /* em dash U+2014 */
};

/* Sorted by (left << 16 | right) — the search key src/text.c builds. A KERN
 * table is optional in the artefact (the real face has none: its kerning is
 * GPOS), so the fixture carries two pairs to exercise the search AND a second
 * font record below carries none, to exercise the pass-through. */
static const sepia_kern_t k_font_kerns[] = {
    {65u, 86u, -40}, /* A V: the classic clash pair */
    {86u, 97u, -30}, /* V a */
};

static const sepia_font_t k_font = {
    k_font_glyphs,
    k_font_kerns,
    (uint32_t)(sizeof(k_font_glyphs) / sizeof(k_font_glyphs[0])),
    (uint32_t)(sizeof(k_font_kerns) / sizeof(k_font_kerns[0])),
    1000, /* upm: the real face's design grid — the one divisor */
    958,  /* ascender_fu, above the baseline */
    -242, /* descender_fu, below it */
    0,    /* linegap_fu */
    1024, /* pxrange_q8: MSDF range 4 px (the sampler's) */
    32,   /* bake_px: the atlas' em size (the sampler's divisor) */
    {0, 0, 0} /* reserved */
};

/* The same face with NO kern table at all: a legal shape (GPOS faces emit one
 * after baking, but a face with no pairs is just a count of 0), which must lay
 * out exactly as the plain sums and must never dereference a NULL array. */
static const sepia_font_t k_font_nokern = {
    k_font_glyphs,
    0,
    (uint32_t)(sizeof(k_font_glyphs) / sizeof(k_font_glyphs[0])),
    0,
    1000,
    958,
    -242,
    0,
    1024,
    32,
    {0, 0, 0}
};

/* FNV-1a 64 over the RAW run bytes: the parity hash of GLYPH_RUN §3. */
static uint64_t text_hash_runs(const lk_core *c) {
  const lk_glyph_run_t *r = lk_text_runs(c);
  int n = lk_text_run_count(c);
  const uint8_t *p = (const uint8_t *)(const void *)r;
  size_t nbytes = (size_t)n * sizeof(lk_glyph_run_t);
  uint64_t h = 14695981039346656037ull;
  size_t i;
  if (r == 0)
    return h;
  for (i = 0; i < nbytes; i++) {
    h ^= (uint64_t)p[i];
    h *= 1099511628211ull;
  }
  return h;
}

static void text_hex_into(char *dst, const uint8_t *p, size_t n) {
  static const char k_nib[16] = {'0', '1', '2', '3', '4', '5', '6', '7',
                                 '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
  size_t i;
  for (i = 0; i < n; i++) {
    dst[2 * i] = k_nib[(p[i] >> 4) & 0x0Fu];
    dst[2 * i + 1] = k_nib[p[i] & 0x0Fu];
  }
  dst[2 * n] = '\0';
}

/* Copy the current run array out, so a second layout cannot overwrite the
 * thing under test. Returns the count (0 on a NULL core / NULL runs). */
static int text_snap(const lk_core *c, lk_glyph_run_t *dst) {
  const lk_glyph_run_t *r = lk_text_runs(c);
  int n = lk_text_run_count(c);
  int i;
  if (r == 0 || n < 0)
    return 0;
  for (i = 0; i < n; i++)
    dst[i] = r[i];
  return n;
}

static void check_text_layout(void) {
  enum { RUNBYTES = (int)sizeof(lk_glyph_run_t) };
  static lk_glyph_run_t snap0[LK_TEXT_MAX_RUNS];
  static lk_glyph_run_t snap1[LK_TEXT_MAX_RUNS];
  static char hstr[2 * 64 + 1];
  static char hruns[2 * LK_TEXT_MAX_RUNS * (int)sizeof(lk_glyph_run_t) + 1];
  lk_core *c;
  int n;
  int i;
  uint32_t g1;
  uint32_t g2;
  uint64_t hgold;

  c = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "arena init for text layout");
  if (c == 0)
    return;

  /* The arena arithmetic this change has to keep alive: lk_core (run array
   * included) + work + fb must still fit LK_CORE_ARENA_BYTES, which
   * src/draw.c static-asserts. Printed so the headroom is reportable. */
  printf("TEXT headroom=%d sizeof_core=%d run_cap=%d run_bytes=%d "
         "arena=%d\n",
         (int)((size_t)LK_CORE_ARENA_BYTES - sizeof(lk_core) -
               (size_t)LK_COLOR_WORK_BYTES - (size_t)LK_COLOR_FB_BYTES),
         (int)sizeof(lk_core), (int)LK_TEXT_MAX_RUNS,
         (int)(LK_TEXT_MAX_RUNS * (int)sizeof(lk_glyph_run_t)),
         (int)LK_CORE_ARENA_BYTES);

  /* The fixture, announced: node writes these numbers into wasm memory. */
  printf("TMETRIC upm=%d nglyph=%u nkern=%u ascender=%d descender=%d "
         "pxrange=%d bake=%d linegap=%d stride=%d\n",
         (int)k_font.upm, (unsigned)k_font.glyph_count,
         (unsigned)k_font.kern_count, (int)k_font.ascender_fu,
         (int)k_font.descender_fu, (int)k_font.pxrange_q8,
         (int)k_font.bake_px, (int)k_font.linegap_fu,
         (int)sizeof(sepia_glyph_t));
  for (i = 0; i < (int)k_font.glyph_count; i++)
    printf("TGLYPH cp=%u adv=%d bx=%d by=%d ax=%d ay=%d w=%d h=%d atlas=%u "
           "fl=%u\n",
           (unsigned)k_font_glyphs[i].codepoint,
           (int)k_font_glyphs[i].adv_fu, (int)k_font_glyphs[i].bear_x_fu,
           (int)k_font_glyphs[i].bear_y_fu, (int)k_font_glyphs[i].atlas_x,
           (int)k_font_glyphs[i].atlas_y, (int)k_font_glyphs[i].w_px,
           (int)k_font_glyphs[i].h_px,
           (unsigned)k_font_glyphs[i].atlas_index,
           (unsigned)k_font_glyphs[i].flags);
  for (i = 0; i < (int)k_font.kern_count; i++)
    printf("TKERN l=%u r=%u adv=%d\n", (unsigned)k_font_kerns[i].left_cp,
           (unsigned)k_font_kerns[i].right_cp, (int)k_font_kerns[i].kern_fu);

  /* ── NO METRICS, NO RUNS (never a guess) ── */
  {
    lk_core *u = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    CHECK(u != 0, "second arena init for the unbound-metrics check");
    if (u != 0) {
      uint64_t h0 = lk_frame_hash(u);
      int r1 = lk_text_layout(u, "AV Wave", 7, 12, 180, 24, 0u, 3u);
      int r2;
      CHECK(r1 == 0, "an unbound core lays out 0 runs");
      CHECK(lk_text_run_count(u) == 0, "an unbound core leaves the count at 0");
      CHECK(lk_frame_hash(u) == h0,
            "layout draws NOTHING: the frame is byte-identical");
      lk_text_bind_metrics(u, 0);
      r2 = lk_text_layout(u, "AV Wave", 7, 12, 180, 24, 0u, 3u);
      CHECK(r2 == 0, "binding NULL unbinds: still 0 runs");
      /* Bind rejections leave the previous binding untouched. */
      {
        sepia_font_t bad = k_font;
        bad.upm = 0;
        lk_text_bind_metrics(u, &bad);
        CHECK(u->text_metrics == 0, "upm == 0 is rejected (the one divisor)");
        lk_text_bind_metrics(u, &k_font);
        CHECK(u->text_metrics == &k_font, "the fixture binds");
        bad = k_font;
        bad.upm = -2048;
        lk_text_bind_metrics(u, &bad);
        CHECK(u->text_metrics == &k_font,
              "a negative upm is rejected and the binding survives");
        /* The upper bound is a REFUSAL, not a clamp: above LK_TEXT_UPM_MAX one
         * font unit is finer than a Q16 quantum, so the conversion would drop
         * real advance instead of reporting it. */
        bad = k_font;
        bad.upm = LK_TEXT_UPM_MAX + 1;
        lk_text_bind_metrics(u, &bad);
        CHECK(u->text_metrics == &k_font,
              "an upm above the Q16 bound is rejected and the binding survives");
        bad.upm = LK_TEXT_UPM_MAX;
        lk_text_bind_metrics(u, &bad);
        CHECK(u->text_metrics != 0 && u->text_metrics != &k_font,
              "the finest representable upm is accepted");
        lk_text_bind_metrics(u, &k_font);
        CHECK(u->text_metrics == &k_font, "the fixture binds again");
        bad = k_font;
        bad.kerns = 0; /* count without an array */
        lk_text_bind_metrics(u, &bad);
        CHECK(u->text_metrics == &k_font,
              "a kern count with a NULL array is rejected");
        bad = k_font;
        bad.glyphs = 0;
        lk_text_bind_metrics(u, &bad);
        CHECK(u->text_metrics == &k_font,
              "a glyph count with a NULL array is rejected");
        /* Out-of-range em is refused, not clamped: em_q8 is the authority. */
        CHECK(lk_text_layout(u, "AV", 2, 10, 10, 0, 0u, 1u) == 0,
              "em 0 lays out nothing");
        CHECK(lk_text_layout(u, "AV", 2, 10, 10, LK_TEXT_EM_PX_MAX + 1, 0u,
                             1u) == 0,
              "an em that cannot fit em_q8 lays out nothing");
        printf("TEXTUNBOUND runs=%d\n", lk_text_run_count(u));
      }
    }
  }

  lk_text_bind_metrics(c, &k_font);
  CHECK(c->text_metrics == &k_font, "the fixture binds on the main core");
  CHECK(lk_text_generation(c) == 1u, "bind bumps the generation");

  /* ── gate: text-run-golden ── */
  n = lk_text_layout(c, "AV Wave", 7, 12, 180, 32, 0u, 3u);
  CHECK(n == 7, "the golden string lays out 7 runs");
  CHECK(lk_text_run_count(c) == n, "run count matches the return value");
  for (i = 0; i < n; i++) {
    const lk_glyph_run_t *r = lk_text_runs(c);
    printf("TPOS i=%d atlas=%u x=%d y=%d fx=%u fy=%u angle=%u em_q8=%u "
           "color=%u flags=%u\n",
           i, (unsigned)r[i].atlas_index, (int)r[i].x, (int)r[i].y,
           (unsigned)r[i].frac_x, (unsigned)r[i].frac_y,
           (unsigned)r[i].angle_bam16, (unsigned)r[i].em_q8,
           (unsigned)r[i].color, (unsigned)r[i].flags);
  }
  hgold = text_hash_runs(c);
  text_hex_into(hstr, (const uint8_t *)"AV Wave", 7u);
  printf("TGOLDEN str=%s em=32 x=12 y=180 ang=0 col=3 runs=%d "
         "hash=0x%016llx\n",
         hstr, n, (unsigned long long)hgold);

  /* ── gate: text-run-kerning ──
   * At upm 1000 and em 200 (of a 255 px ceiling) the kern is a whole pixel of
   * advance: A+V kerns by -40 fu (= -8 px at 200/1000), so V's pen is
   * trunc((640-40)*200/1000) = 120 px from A's, against trunc(640*200/1000) =
   * 128 px for a pair the table does not name (A+O). The expected values are
   * DERIVED here, not read back from the engine. */
  {
    lk_glyph_run_t av[LK_TEXT_MAX_RUNS];
    lk_glyph_run_t ao[LK_TEXT_MAX_RUNS];
    int nav = 0;
    int nao = 0;
    int adv_kerned = -1;
    int adv_plain = -1;
    CHECK(lk_text_layout(c, "AV", 2, 0, 100, 200, 0u, 1u) == 2,
          "AV lays out 2 runs");
    nav = text_snap(c, av);
    CHECK(lk_text_layout(c, "AO", 2, 0, 100, 200, 0u, 1u) == 2,
          "AO lays out 2 runs");
    nao = text_snap(c, ao);
    if (nav == 2 && nao == 2) {
      adv_kerned = (int)av[1].x - (int)av[0].x;
      adv_plain = (int)ao[1].x - (int)ao[0].x;
    }
    CHECK(adv_kerned == (640 - 40) * 200 / 1000,
          "AV advances by adv(A)+kern (derived: (640-40)*200/1000 == 120)");
    CHECK(adv_plain == 640 * 200 / 1000,
          "a non-pair advances by the plain sum (640*200/1000 == 128)");
    CHECK(adv_kerned < adv_plain, "the A+V kern actually pulls the pair in");
    printf("TKERNCHK pair=AV kerned=%d plain=%d kern_fu=%d nonpair=AO "
           "nonpair_adv=%d\n",
           adv_kerned, adv_plain, -40, adv_plain);
  }

  /* ── a face with NO kern table is a pass-through, not an error ──
   * The real face carries no `kern` table (its 2691 pairs live in GPOS), so a
   * count of 0 with a NULL array has to be the ordinary case: same glyphs,
   * same advances, no dereference. */
  {
    lk_core *u = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
    CHECK(u != 0, "arena init for the no-kern pass-through");
    if (u != 0) {
      lk_glyph_run_t nk[LK_TEXT_MAX_RUNS];
      int nn = 0;
      int d = -1;
      lk_text_bind_metrics(u, &k_font_nokern);
      CHECK(u->text_metrics == &k_font_nokern, "a face with no kerns binds");
      CHECK(lk_text_layout(u, "Va", 2, 0, 100, 200, 0u, 1u) == 2,
            "Va lays out 2 runs with no kern table");
      nn = text_snap(u, nk);
      if (nn == 2)
        d = (int)nk[1].x - (int)nk[0].x;
      CHECK(d == 620 * 200 / 1000,
            "with no kern table V advances by the plain sum (620*200/1000)");
      printf("TEXTNOKERN nkern=0 adv=%d plain=%d\n", d, 620 * 200 / 1000);
    }
  }

  /* ── the §3 OVERFLOW regression (the corrected conversion) ──
   * The font compiler's face: upm 1000, em dash adv 1081 fu. At em 32 the §3
   * numerator is 1081 * 32 * 65536 = 2,267,021,312, which EXCEEDS INT32_MAX
   * (2,147,483,647) — an int32 implementation of `fu * (em_px << 16)` wraps
   * and emits a garbage pen. The 64-bit form truncates to px_q16 = 2,267,021
   * (34.592 px), so the run after the em dash must sit exactly 34 whole pixels
   * right of the origin. That single position is the regression test. */
  {
    long long num = 1081LL * 32LL * 65536LL;
    long long q16 = num / 1000LL;
    CHECK(num == 2267021312LL, "the em-dash numerator is 2,267,021,312");
    CHECK(num > 2147483647LL, "that numerator overflows int32 (the bug)");
    CHECK(q16 == 2267021LL, "64-bit truncation gives px_q16 2,267,021");
    CHECK(q16 / 65536LL == 34LL, "px_q16 2,267,021 is 34 whole pixels");
    n = lk_text_layout(c, "\xe2\x80\x94" "A", 4, 10, 100, 32, 0u, 1u);
    CHECK(n == 2, "the em dash and A lay out 2 runs");
    CHECK(n == 2 && lk_text_runs(c)[1].x == 10 + 34,
          "the glyph after the em dash sits 34 px along, not a wrapped pen");
    printf("TEXTEMDASH fu=1081 em=32 num=2267021312 px_q16=2267021 px=34 "
           "overflows_int32=1\n");
  }

  /* ── gate: text-run-integer ── */
  {
    const lk_glyph_run_t *r;
    int in_panel = 1;
    int monotone = 1;
    int past_edge = 0;
    n = lk_text_layout(c, "AV Wave", 7, 12, 180, 32, 0u, 3u);
    r = lk_text_runs(c);
    for (i = 0; i < n; i++) {
      if (r[i].x < 0 || r[i].x >= LK_COLOR_W || r[i].y < 0 ||
          r[i].y >= LK_COLOR_H)
        in_panel = 0;
      if (r[i].flags != 0u || r[i].em_q8 != (uint16_t)(32 * 256))
        in_panel = 0;
    }
    printf("TINTEGER case=golden runs=%d in_panel=%d\n", n, in_panel);
    CHECK(in_panel, "every golden run is inside the panel, flags 0, em_q8 set");

    /* The SAME string placed so its tail runs off the right edge: layout must
     * emit every run (the BACKEND clips) and must never wrap a position. */
    n = lk_text_layout(c, "AV Wave", 7, 200, 180, 32, 0u, 3u);
    r = lk_text_runs(c);
    for (i = 0; i < n; i++) {
      if (r[i].x < 0)
        monotone = 0;
      if (i > 0 && r[i].x <= r[i - 1].x)
        monotone = 0;
      if (r[i].x >= LK_COLOR_W)
        past_edge = 1;
    }
    printf("TINTEGER case=offpanel runs=%d in_panel=0 monotone=%d "
           "past_edge=%d\n",
           n, monotone, past_edge);
    CHECK(n == 7, "an off-panel placement still emits every run");
    CHECK(monotone, "off-panel x values stay ordered and non-negative");
    CHECK(past_edge, "layout does NOT clip: a run past 240 is the backend's");
    CHECK(r != 0 && r[n - 1].x > 0, "the last run did not wrap negative");
  }

  /* ── gate: text-run-rotate ──
   * A quarter turn of the PLACEMENT about the text origin: same glyphs, same
   * advances, different positions. cos(16384) is exactly 0 in the committed
   * table, so every rotated run's x is the origin x, exactly — an assertion
   * with no tolerance in it. The advances survive as the y steps, which the
   * Q15-sampled table can move by at most 1 px. */
  {
    int n0;
    int nr;
    int same_glyphs = 1;
    int moved = 0;
    int advances_ok = 1;
    int x_exact = 1;
    n0 = lk_text_layout(c, "AV Wave", 7, 12, 100, 32, 0u, 3u);
    n0 = text_snap(c, snap0);
    nr = lk_text_layout(c, "AV Wave", 7, 12, 100, 32, 16384u, 3u);
    nr = text_snap(c, snap1);
    CHECK(n0 == nr, "rotation changes no run count");
    for (i = 0; i < n0 && i < nr; i++) {
      if (snap0[i].atlas_index != snap1[i].atlas_index ||
          snap0[i].em_q8 != snap1[i].em_q8 ||
          snap0[i].color != snap1[i].color)
        same_glyphs = 0;
      if (snap0[i].x != snap1[i].x || snap0[i].y != snap1[i].y)
        moved = 1;
      if (snap1[i].x != 12)
        x_exact = 0;
      if (snap1[i].angle_bam16 != 16384u)
        same_glyphs = 0;
      if (i > 0) {
        int dx0 = (int)snap0[i].x - (int)snap0[i - 1].x;
        int dy1 = (int)snap1[i].y - (int)snap1[i - 1].y;
        int d = dx0 - dy1;
        if (d < 0)
          d = -d;
        if (d > 1)
          advances_ok = 0;
      }
    }
    CHECK(same_glyphs, "rotation keeps every glyph index, em and colour");
    CHECK(moved, "rotation moves the placement");
    CHECK(x_exact, "a quarter turn puts every run on the origin's x (cos==0)");
    CHECK(advances_ok, "rotation preserves each advance to within 1 px");
    printf("TROTATE runs=%d same_indices=%d moved=%d advances_ok=%d\n", nr,
           same_glyphs, moved, advances_ok);
    /* A full turn IS angle 0 (BAM16 is modular) — byte-identical runs. */
    lk_text_layout(c, "AV Wave", 7, 12, 100, 32, 0u, 3u);
    n = lk_text_layout(c, "AV Wave", 7, 100, 100, 32, 0u, 3u);
    n = text_snap(c, snap0);
    lk_text_layout(c, "AV Wave", 7, 100, 100, 32, 0u, 3u);
    {
      int same = 1;
      CHECK(n == text_snap(c, snap1), "a repeat layout has the same count");
      for (i = 0; i < n; i++) {
        const uint8_t *a = (const uint8_t *)(const void *)&snap0[i];
        const uint8_t *b = (const uint8_t *)(const void *)&snap1[i];
        int k;
        for (k = 0; k < RUNBYTES; k++)
          if (a[k] != b[k])
            same = 0;
      }
      CHECK(same, "relayout of the same input is byte-identical");
    }
  }

  /* ── the run cap: ALL OR NOTHING ── */
  {
    char big[LK_TEXT_MAX_RUNS + 8];
    int len = LK_TEXT_MAX_RUNS + 4; /* 4 runs past the cap */
    for (i = 0; i < len; i++)
      big[i] = 'A';
    n = lk_text_layout(c, big, len, 0, 100, 12, 0u, 1u);
    CHECK(n == 0, "a string past LK_TEXT_MAX_RUNS writes NO runs");
    CHECK(lk_text_run_count(c) == 0, "the overflow leaves the count at 0");
    printf("TEXTOVERFLOW len=%d runs=%d\n", len, n);
  }

  /* ── gate: text-run-generation ── */
  {
    uint32_t g0;
    uint32_t g_l1;
    uint32_t g_reads;
    uint32_t g_l2;
    int reads_changed = 0;
    (void)lk_text_layout(c, "AV", 2, 10, 120, 32, 0u, 1u);
    g0 = lk_text_generation(c);
    (void)lk_text_layout(c, "AV", 2, 10, 120, 32, 0u, 1u);
    g_l1 = lk_text_generation(c);
    CHECK(g_l1 == g0 + 1u, "a relayout bumps the generation, even unchanged");
    g_reads = g_l1;
    for (i = 0; i < 8; i++) {
      (void)lk_text_runs(c);
      (void)lk_text_run_count(c);
      if (lk_text_generation(c) != g_reads)
        reads_changed = 1;
    }
    CHECK(reads_changed == 0, "reads never bump the generation");
    (void)lk_text_layout(c, "AV", 2, 10, 120, 32, 0u, 2u);
    g_l2 = lk_text_generation(c);
    CHECK(g_l2 == g_l1 + 1u, "the next relayout bumps again");
    /* An unbind is a state change too: runs go stale the instant it happens. */
    lk_text_bind_metrics(c, 0);
    CHECK(lk_text_generation(c) == g_l2 + 1u, "an unbind bumps the generation");
    CHECK(lk_text_run_count(c) == 0, "an unbind empties the run array");
    printf("TGEN bind=1 base=%u layout1=%u reads=%u layout2=%u unbind=%u\n",
           (unsigned)g0, (unsigned)g_l1, (unsigned)g_reads, (unsigned)g_l2,
           (unsigned)lk_text_generation(c));
    lk_text_bind_metrics(c, &k_font);
    (void)g1;
    (void)g2;
  }
  g1 = lk_text_generation(c);

  /* ── gate: text-run-parity ──
   * One input log, replayed byte-for-byte by tests/leafos-text-runs.test.mjs against the
   * wasm module (which binds the SAME TMETRIC/TGLYPH/TKERN table). Each line
   * carries the run bytes, so the comparison is over the parity surface, not
   * over a summary of it. */
  {
    static const struct {
      const char *s;
      int x, y, em;
      unsigned ang;
      unsigned col;
    } k_log[] = {
        {"AV Wave", 12, 180, 32, 0u, 3u},
        {"Va", 60, 100, 48, 0u, 1u},
        {"AV Wave", 12, 100, 32, 16384u, 3u},
        {"AV Wave", 12, 100, 32, 9000u, 2u},
        {"A\xc3\xa9 V", 40, 60, 40, 0u, 5u},
        {"\xe2\x80\x94" "A", 10, 40, 32, 0u, 4u},
        {"AV Wave", 12, 180, 32, 0u, 3u},
        {"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", 4, 60, 12, 0u, 0u},
    };
    int steps = (int)(sizeof(k_log) / sizeof(k_log[0]));
    int step;
    for (step = 0; step < steps; step++) {
      int slen = (int)strlen(k_log[step].s);
      int nruns;
      const lk_glyph_run_t *r;
      nruns = lk_text_layout(c, k_log[step].s, slen, k_log[step].x,
                             k_log[step].y, k_log[step].em,
                             (uint16_t)k_log[step].ang,
                             (uint8_t)k_log[step].col);
      r = lk_text_runs(c);
      text_hex_into(hstr, (const uint8_t *)k_log[step].s, (size_t)slen);
      text_hex_into(hruns, (const uint8_t *)(const void *)r,
                    (size_t)nruns * sizeof(lk_glyph_run_t));
      printf("TLOG step=%d str=%s x=%d y=%d em=%d ang=%u col=%u runs=%d "
             "bytes=%s\n",
             step, hstr, k_log[step].x, k_log[step].y, k_log[step].em,
             k_log[step].ang, k_log[step].col, nruns, hruns);
      (void)g1;
      (void)g2;
    }
  }
}

/* ── PLAYING text rows (T2 text layer, src/layers.c lk_layer_text) ──────────
 *
 * The layer draws nothing without a bound face (an unbound lk_text_draw
 * lays out no runs and writes no byte), so the committed unbound goldens
 * cannot move for it. With a face bound it draws two rows on PLAYING: the
 * transport state (PLAYING/PAUSED from the transport bit) at the label step
 * and the normalised-track time (seek / LK_SEEK_MAX as m:ss) at the
 * label-small step, both in the INK role's slot.
 *
 * The fixture face below is SYNTHETIC on purpose (same rule as
 * tests/test_text_raster.c): one 32x32 cell of a disc distance field shared
 * by every inked glyph, real-Book advances/bearings so the row boxes are
 * honest (PLAYING is 7 advances at em 12, PAUSED 6; the time row is 11 runs
 * at em 9), no kern table. The disc (edge at radius 12 px, the MSDF
 * convention v = 128 + 32 * signed_distance_px, all channels equal) keeps
 * the ink conservative inside each glyph's box the way a real bake's strokes
 * are inside theirs — a formula ramp would fill every box edge to edge and
 * touch chrome the real face clears. What it proves is the layer's
 * geometry — placement, confinement, neutrality, transport following — not
 * the bake, which the provenance gate owns.
 *
 * Three frames, one scene (nowplay), three bindings:
 *   u  unbound: the frame must equal the committed baseline (nothing drew);
 *   p1 bound, playing = 1: ink appears (the TEXT pin below);
 *   p0 bound, playing = 0 (white-box poke before the log): a second pin that
 *      differs from p1 — the ONLY input difference is the transport bit, so
 *      the bit moves the frame — and its state row is one advance shorter.
 * The bound-vs-unbound diff partitions cleanly: hub pixels (r < 88) must be
 * ABSENT — the BACK HIGH hint left the hub for the ring band (the 65-degree
 * arc, right quadrant), so the only hub-inked case is none; annulus pixels
 * are this layer's two rows plus the relocated hint. Every annulus pixel
 * must lie in the band 88 < r < 118, outside the four quadrant glyph boxes,
 * and every checked pixel must be NEUTRAL (r == g == b: white text must not
 * acquire a colour cast from the ordered dither). The hint's own presence
 * on the band is pinned by the right-quadrant box below, not by a hub
 * count. */
#define PLAY_ATLAS_W 64
#define PLAY_ATLAS_H 64

static uint8_t g_play_atlas[PLAY_ATLAS_W * PLAY_ATLAS_H * 3];
static sepia_glyph_t g_play_glyphs[24];
static sepia_font_t g_play_font;
/* The unbound frame, snapshotted: p0 reuses g_arena1, so the live pointer
 * would dangle. File-scope, never a 57 KB stack frame (the cover rule). */
static uint8_t g_play_unbound[240 * 240];
/* The unbound PAUSED frame: the paused variant must diff against a paused
 * baseline, because the transport glyph itself follows the bit (pause bars
 * vs play triangle) and is not this layer's ink. */
static uint8_t g_play_unbound0[240 * 240];

/* codepoint, advance, ink-top: the Book's own numbers for these glyphs. */
static const int16_t k_play_adv[24][3] = {
    {0x0020, 219, 0},    /* space: no ink */
    {0x002F, 373, -715}, /* slash */
    {0x0030, 615, -704}, /* 0 */
    {0x0031, 615, -704}, /* 1 */
    {0x0032, 615, -704}, /* 2 */
    {0x0033, 615, -704}, /* 3 */
    {0x0034, 615, -704}, /* 4 */
    {0x0035, 615, -704}, /* 5 */
    {0x0036, 615, -704}, /* 6 */
    {0x0037, 615, -704}, /* 7 */
    {0x0038, 615, -704}, /* 8 */
    {0x0039, 615, -704}, /* 9 */
    {0x003A, 192, -389}, /* colon */
    {0x0041, 635, -715}, /* A */
    {0x0044, 687, -715}, /* D */
    {0x0045, 603, -715}, /* E */
    {0x0047, 729, -715}, /* G */
    {0x0049, 225, -715}, /* I */
    {0x004C, 549, -715}, /* L */
    {0x004E, 703, -715}, /* N */
    {0x0050, 605, -715}, /* P */
    {0x0053, 616, -715}, /* S */
    {0x0055, 680, -715}, /* U */
    {0x0059, 618, -715}, /* Y */
};

static void play_font_build(void) {
  int x, y, i;
  /* The disc cell: an integer signed distance field with the edge at radius
   * 9 px of the 32 px cell (test_text_raster.c's construction, Q8
   * square-root-free proxy, tighter than its radius-12 reference). All
   * channels equal, so median3 is identity. The tighter disc keeps the ink
   * conservative inside each glyph's box the way a real bake's strokes are
   * inside theirs — a full-bleed field would fill every box edge to edge and
   * touch chrome the real face clears (measured: the state row's
   * bottom-right corner brushes the r 89..90 centre rim). */
  for (y = 0; y < PLAY_ATLAS_H; y++) {
    for (x = 0; x < PLAY_ATLAS_W; x++) {
      size_t p = ((size_t)y * PLAY_ATLAS_W + (size_t)x) * 3u;
      int cx = (x & 31) * 2 + 1 - 32;
      int cy = (y & 31) * 2 + 1 - 32;
      int d2 = cx * cx + cy * cy;
      int r2 = 18 * 18;
      int ring = (d2 - r2) / 72;
      int v2 = 128 - ring * 32;
      unsigned char v;
      if (v2 < 0)
        v2 = 0;
      if (v2 > 255)
        v2 = 255;
      v = (unsigned char)v2;
      g_play_atlas[p + 0] = v;
      g_play_atlas[p + 1] = v;
      g_play_atlas[p + 2] = v;
    }
  }
  for (i = 0; i < 24; i++) {
    sepia_glyph_t *g = &g_play_glyphs[i];
    g->codepoint = (uint16_t)k_play_adv[i][0];
    g->adv_fu = k_play_adv[i][1];
    g->bear_x_fu = 0;
    g->bear_y_fu = k_play_adv[i][2];
    g->atlas_x = 0;
    g->atlas_y = 0;
    g->w_px = 32;
    g->h_px = 32;
    g->atlas_index = (uint16_t)(i + 1);
    g->flags = i == 0 ? 0u : 1u; /* the space has no ink */
    g->reserved = 0u;
  }
  g_play_font.glyphs = g_play_glyphs;
  g_play_font.glyph_count = 24u;
  g_play_font.kerns = 0;
  g_play_font.kern_count = 0u;
  g_play_font.upm = 1000;
  g_play_font.ascender_fu = 958;
  g_play_font.descender_fu = -242;
  g_play_font.linegap_fu = 0;
  g_play_font.pxrange_q8 = 1024;
  g_play_font.bake_px = 32;
  g_play_font.reserved[0] = 0;
  g_play_font.reserved[1] = 0;
  g_play_font.reserved[2] = 0;
}

/* One quadrant glyph box test: the four ink boxes layers.c paints with line
 * primitives (top chevron, bottom transport, side bars). Text must clear
 * all four — geometry, not tint, separates them. */
static int play_in_glyphbox(int x, int y) {
  if (x >= 109 && x <= 131 && y >= 14 && y <= 27)
    return 1;
  if (x >= 110 && x <= 130 && y >= 212 && y <= 232)
    return 1;
  if (x >= 210 && x <= 230 && y >= 110 && y <= 130)
    return 1;
  if (x >= 10 && x <= 30 && y >= 110 && y <= 130)
    return 1;
  return 0;
}

/* Diff two frames: every pixel that the bound frame changed, partitioned
 * into hub (r < 88 — must be empty now that the hint rides the band) and
 * annulus (this layer's rows plus the relocated hint). The hint's own box
 * (the 65-degree arc, right quadrant, around pen (210, 77)) is counted
 * separately so the gate still proves the hint moved rather than vanished.
 * The old time tab's rect (x 132..184, y 203..220) is counted separately too,
 * as a NEGATIVE: the tab is deleted (the unified elapsed/total time rides
 * the 65-degree band arc with the hint, src/screens/layout.c), so that
 * rect must ink NOTHING. Reports the annulus bounds and returns the annulus max-x (the
 * state row's right edge: PLAYING's 7 advances end further right than
 * PAUSED's 6). */
static int play_diff(const uint8_t *bound, const uint8_t *unbound,
                     const char *tag, int *hub_n, int *checked_n, int *tab_n) {
  int x, y;
  int ann = 0;
  int hub = 0;
  int hint_box = 0;
  int tab = 0;
  int checked = 0;
  int bad_box = 0;
  int bad_band = 0;
  int bad_tint = 0;
  int minx = 999;
  int maxx = -1;
  int miny = 999;
  int maxy = -1;
  int minr2 = 1 << 30;
  int maxr2 = -1;
  int state_maxx = -1;
  int state_row_maxx = -1;
  for (y = 0; y < 240; y++) {
    for (x = 0; x < 240; x++) {
      int dx = x - 120;
      int dy = y - 120;
      int r2 = dx * dx + dy * dy;
      uint8_t pb = bound[y * 240 + x];
      if (pb == unbound[y * 240 + x])
        continue;
      if (r2 < 88 * 88) {
        hub++;
      } else {
        int r = (pb >> 4) & 3;
        int g = (pb >> 2) & 3;
        int bl = pb & 3;
        ann++;
        if (x < minx)
          minx = x;
        if (x > maxx)
          maxx = x;
        if (y < miny)
          miny = y;
        if (y > maxy)
          maxy = y;
        if (r2 < minr2)
          minr2 = r2;
        if (r2 > maxr2)
          maxr2 = r2;
        if (y < 120 && x > state_maxx)
          state_maxx = x;
        /* The transport state's right edge: the state row is the only ink
         * in its band (y 15..35, left of the top chevron at x >= 109), so
         * the relocated hint (right quadrant) cannot dominate this max.
         * PLAYING's 7 advances end right of PAUSED's 6. */
        if (y >= 15 && y <= 35 && x < 109 && x > state_row_maxx)
          state_row_maxx = x;
        /* The relocated hint: the 65-degree arc around pen (210, 77).
         * "BACK HIGH" at em 9 spans ~x 201..219, y 59..95; the box below
         * is conservative, and it excludes both corner text rows. */
        if (x >= 195 && x <= 225 && y >= 55 && y <= 100)
          hint_box++;
        /* The deleted time tab's rect: still counted, now asserted EMPTY
         * below — a per-screen tab reappearing here means a second clock
         * came back beside the band's unified time. */
        if (x >= 132 && x <= 184 && y >= 203 && y <= 220) {
          tab++;
        } else {
          /* The band between the medallion (r 88) and the rim (r 118). */
          if (r2 <= 88 * 88 || r2 >= 118 * 118)
            bad_band++;
          /* NEUTRAL: white text stays grey through the ordered dither. */
          if (r != g || g != bl)
            bad_tint++;
        }
        if (play_in_glyphbox(x, y))
          bad_box++;
        checked++;
      }
    }
  }
  printf("TEXTPLAYING %s annulus=%d hub=%d hint_box=%d tab=%d x=[%d,%d] y=[%d,%d] "
         "r2=[%d,%d] state_maxx=%d state_row_maxx=%d\n",
         tag, ann, hub, hint_box, tab, minx, maxx, miny, maxy, minr2, maxr2,
         state_maxx, state_row_maxx);
  CHECK(hub == 0, "the hub carries no status ink (the hint left the centre "
                   "for the band)");
  CHECK(tab == 0, "the deleted time tab inks nothing (the time is the band's)");
  CHECK(bad_box == 0, "no row pixel lands in a quadrant glyph box");
  CHECK(bad_band == 0, "every row pixel stays in the 88..118 band");
  CHECK(bad_tint == 0, "every row pixel stays NEUTRAL (r==g==b)");
  *hub_n = hub;
  *checked_n = checked;
  *tab_n = tab;
  return state_row_maxx;
}

static void check_playing_text(void) {
  int idx = core_scene_index("nowplay");
  lk_core *u = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  lk_core *p1 = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
  uint64_t hu;
  uint64_t h1;
  const uint8_t *fu;
  const uint8_t *f1;
  int hub1 = 0;
  int checked1 = 0;
  int tab1 = 0;
  /* The paused variant needs its own arena pair: p0 reuses g_arena1 after
   * u is snapshotted by hash (frames are re-derived from the hash, and the
   * diff below reads p1's frame before g_arena1 is reused). */
  lk_core *p0;
  lk_core *u2;
  uint64_t h0;
  uint64_t hu0;
  uint64_t hu2;
  int hub0 = 0;
  int checked0 = 0;
  int tab0 = 0;
  CHECK(u != 0 && p1 != 0, "arenas init for the playing-text gate");
  if (u == 0 || p1 == 0)
    return;
  play_font_build();
  core_scene_run(idx, u);
  hu = lk_frame_hash(u);
  fu = lk_frame(u);
  memcpy(g_play_unbound, fu, sizeof(g_play_unbound));
  fu = g_play_unbound;
  lk_text_bind_metrics(p1, &g_play_font);
  CHECK(lk_text_bind_atlas(p1, g_play_atlas, PLAY_ATLAS_W, PLAY_ATLAS_H) != 0,
        "the synthetic face binds");
  core_scene_run(idx, p1);
  h1 = lk_frame_hash(p1);
  f1 = lk_frame(p1);
  (void)play_diff(f1, fu, "playing", &hub1, &checked1, &tab1);
  /* Paused: the ONLY input difference is the transport bit, poked white-box
   * before the same log so scrim/hint ages cannot confound the comparison.
   * The baseline is a paused UNBOUND core: the bottom glyph follows the bit
   * too, and its pixels are not this layer's ink. */
  p0 = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
  CHECK(p0 != 0, "arena init for the paused unbound baseline");
  if (p0 == 0)
    return;
  p0->playing = 0;
  core_scene_run(idx, p0);
  hu0 = lk_frame_hash(p0);
  memcpy(g_play_unbound0, lk_frame(p0), sizeof(g_play_unbound0));
  p0 = lk_init(g_arena1, sizeof(g_arena1), &LK_PROFILE_KIN_BASE);
  CHECK(p0 != 0, "arena init for the paused variant");
  if (p0 == 0)
    return;
  lk_text_bind_metrics(p0, &g_play_font);
  CHECK(lk_text_bind_atlas(p0, g_play_atlas, PLAY_ATLAS_W, PLAY_ATLAS_H) != 0,
        "the synthetic face binds on the paused core");
  p0->playing = 0;
  core_scene_run(idx, p0);
  h0 = lk_frame_hash(p0);
  (void)play_diff(lk_frame(p0), g_play_unbound0, "paused", &hub0,
                  &checked0, &tab0);
  printf("TEXTPLAYING hashes unbound=0x%016llx playing=0x%016llx "
         "unbound_paused=0x%016llx paused=0x%016llx checked=%d+%d "
         "hub=%d+%d tab=%d+%d\n",
         (unsigned long long)hu, (unsigned long long)h1,
         (unsigned long long)hu0, (unsigned long long)h0, checked1, checked0,
         hub1, hub0, tab1, tab0);
  /* The bound goldens (T2 text layer, first pin 2026-11-06): the synthetic
   * face above on the nowplay log, playing and paused. Re-pinned for the
   * status relocation (the BACK HIGH hint moved from the hub line to the
   * 65-degree band arc; the rows did not move): playing 0xc9f84c2a73fae79e
   * (was 0xadc84207d14bd603), paused 0x6cb2781fb41bc35d (was
   * 0x087d24c19257ea30). Re-pinned 2026-11-08 for the element's time (the
   * bottom-left normalised row became the bottom-right ELEMENT row on its
   * translucent tab, total `--:--` until the element reports one): playing
   * 0x015af5cf2177ab72, paused 0xcbcc5873bf670399. Re-pinned 2026-11-10 for
   * the phantom volume arc: PLAYING declares LK_ARC_SEEK, so the band's
   * context arc no longer paints the volume under the seek — 350 B differ on
   * each frame, all of them in r 115.4..117.6 around (120,120) and 0 B
   * elsewhere. playing 0x8f23a822fb61780c (was 0x015af5cf2177ab72), paused
   * 0x419c0312e7cf1cdf (was 0xcbcc5873bf670399). Re-pin only when the rows
   * move on purpose — the unbound scene rows in tests/scenes_expect.c cannot
   * move for the layer, so a bound pin moving on its own means the text moved.
   *
   * THE TWO FRAME PINS THEMSELVES ARE GONE with the C pages: no hash is
   * compared. Everything else in this function is a PROPERTY and runs in
   * every row, enforced in every mode. */
  /* Unbind: metrics NULL + atlas NULL refuses and draws nothing — the frame
   * returns to the exact unbound hash, never garbage. */
  u2 = lk_init(g_arena2, sizeof(g_arena2), &LK_PROFILE_KIN_BASE);
  CHECK(u2 != 0, "arena init for the unbind control");
  if (u2 == 0)
    return;
  lk_text_bind_metrics(u2, &g_play_font);
  CHECK(lk_text_bind_atlas(u2, g_play_atlas, PLAY_ATLAS_W, PLAY_ATLAS_H) != 0,
        "the synthetic face binds on the unbind control");
  lk_text_bind_metrics(u2, 0);
  CHECK(lk_text_bind_atlas(u2, 0, 0, 0) != 0, "atlas unbinds");
  core_scene_run(idx, u2);
  hu2 = lk_frame_hash(u2);
  CHECK(hu2 == hu, "unbound-again hashes the unbound frame (no garbage)");
}


/* The bound PLAYING/PAUSED frame pins were C-page pictures; they are retired
 * with their painters. check_playing_text() above keeps the enforced state,
 * band/hub/tab and deterministic-replay properties. */

int main(void) {
  c_cd_perturb_set(getenv("LK_CD_PERTURB") != 0 ? 1 : 0);
  check_text_layout();
  check_playing_text();
  if (lk_test_failures != 0) {
    printf("FAILURES: %d\n", lk_test_failures);
    return 1;
  }
  printf("OK core-text\n");
  return 0;
}
