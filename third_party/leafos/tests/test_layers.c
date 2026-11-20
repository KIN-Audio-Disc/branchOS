/* test_layers.c — the status line left the centre (ring-band placement).
 *
 * GOAL (contract): the three overlays lk_layer_ind owns (refusal, back hint,
 * tick clock) printed axis-aligned across the medallion (pen CX, CY + 22) —
 * over the art on HOME and PLAYING, through row 3 on HISTORY and PLAYLIST —
 * because the suppression test was cover_src != 0 and only a host-bound cover
 * sets it. They now ride the item band TANGENTIALLY (mid radius
 * LK_RADIAL_MID_R, LK_RADIAL_LABEL_CAP_Q8 cap, lk_text_draw_styled with an
 * angle — the sector labels' own machinery, radial.c lk_status_band_pen),
 * on the per-screen free arc (radial.h LK_STATUS_*_BAM, chosen in layers.c
 * lk_status_arc_bam).
 *
 * WHAT THIS PROVES, and how (no hand geometry for the boxes that matter):
 *   1. the placement mapping: every screen reports its free arc and whether
 *      a refusal keeps the centre (lk_status_arc_bam /
 *      lk_status_refusal_centre — the same functions the layer calls, never
 *      a re-derivation);
 *   2. the placed strings clear everything: each status string is laid out
 *      AND drawn alone through the real pipeline, and every inked pixel is
 *      scanned — all inside the band (88^2 < r^2 <= 116^2), none inside the
 *      medallion disc (r <= 88), none in a committed HISTORY/PLAYLIST row
 *      band, and per screen none in a sector word, quadrant glyph, divider
 *      ray, chevron/back-bar box or corner text row;
 *   3. the wiring: full-frame armed-vs-cleared diffs (identical ticks, only
 *      the transient fields white-boxed) are non-empty (visible) and every
 *      diff pixel is a member of the alone-drawn status set — the layer drew
 *      exactly the placed string and nothing else moved.
 *
 * A suppressed clock is a decision, an overlapped one is the bug: where no
 * arc is free (a refusal on HOME or PLAYING) the refusal keeps the centre,
 * and the diff there is asserted INSIDE the disc (visible over art) rather
 * than on the band.
 *
 * Integer only, no heap, no RNG: static arenas, static fonts, static covers.
 * Exit non-zero on any failure. CTest row: status-band-placement.
 *
 * AND THE SIX HOME SECTOR WORDS ARE PINNED (case 0 below): their (px, py, run)
 * against a committed table, a committed frame hash of a labelled HOME frame,
 * and the anti-vacuity check that each word INKS — the shipped vocabulary is
 * lowercase and this binary's uppercase-only face drew none of them, so the
 * overlap assertion in check_clear_home was true for the wrong reason. Case 0
 * runs through a lowercase-capable TEST face for exactly that reason. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gyrfalcon_color.h"
#include "leafos_core.h"
#include "radial.h"
/* THE ONE TABLE: the single composition pin below is a row there. */
#include "scenes_expect.h"
#include "kestrel/kestrel.h"
#include "views.h"

static uint8_t g_arena1[LK_CORE_ARENA_BYTES];
static uint8_t g_arena2[LK_CORE_ARENA_BYTES];
static uint8_t g_arena3[LK_CORE_ARENA_BYTES];
static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("CHECK FAILED: %s\n", (msg));                                     \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

/* ══ THE DESIGN-GOLDENS SWITCH (LEAFOS_DESIGN_GOLDENS) ═════════════════════
 *
 * The same switch, the same tokens, as tests/test_frame_golden.c,
 * tests/test_core.c, tests/test_radial.c, tests/test_pack_bind.c and
 * tests/leafos.test.mjs; docs/SCREEN.md states the convention once, for all of
 * them and for scripts/gate.sh.
 *
 * WHAT IT EXCUSES HERE: exactly ONE pin — the composed HOME frame with the six
 * sector words in it (check_home_label_pins below), which is the SCE_DESIGN row
 * "home_label_frame" in tests/scenes_expect.c. That is a composition pin, so a
 * redesign moves it.
 *
 * WHAT IT NEVER EXCUSES: every model proof in this binary — the arc mapping
 * per screen, the refusal-centre rule, the pens, band confinement, the
 * runs/disjointness of each placed string. They live in `--gate status`, which
 * has no SKIP_RETURN_CODE and never reads this switch.
 *
 * HOW IT IS VISIBLE: ctest's own skip primitive — `--gate design` returns
 * LK_DESIGN_SKIP_EXIT, the row carries SKIP_RETURN_CODE 77 in CMakeLists.txt,
 * and ctest's DEFAULT summary names and counts it without -V. */
#define LK_DESIGN_SKIP_EXIT 77

/* The token parser AND the per-row/per-gate answers live in
 * tests/scenes_expect.c (sce_design_goldens_on, sce_gate_skippable): a
 * SCE_DESIGN row may be excused, a SCE_CORRECT one never. */

static int design_goldens_skip(const char *gate) {
  printf("DESIGN SKIP %s (LEAFOS_DESIGN_GOLDENS is on)\n", gate);
  printf("DESIGN MODE: 1 design golden(s) SKIPPED — green does not mean "
         "verified\n");
  return LK_DESIGN_SKIP_EXIT;
}

/* ── The test face: A-Z, 0-9, ':', space ──────────────────────────────────
 * Every status string the layer draws is uppercase + space + digits + colon
 * (refusals, "BACK HIGH", "0:00".."99:59"), so one synthetic face covers all
 * of them. Uniform 500 fu advances (6 px at em 12, 5.5 at em 11, 4.5 at
 * em 9): narrower than Book, so disjointness proven here has margin on the
 * real face — and the claim is disjointness, never an exact margin. */
#define LATLAS_W 128
#define LATLAS_H 128
#define LCELL 16
#define LADV_FU 500
#define LBEAR_Y_FU -700

static uint8_t g_latlas[LATLAS_W * LATLAS_H * 3];
static sepia_glyph_t g_lglyphs[40];
static sepia_font_t g_lfont;

static void build_face(void) {
  static const uint32_t k_cp[39] = {
      0x0020u, 0x0030u, 0x0031u, 0x0032u, 0x0033u, 0x0034u, 0x0035u, 0x0036u,
      0x0037u, 0x0038u, 0x0039u, 0x003Au, 0x0041u, 0x0042u, 0x0043u, 0x0044u,
      0x0045u, 0x0046u, 0x0047u, 0x0048u, 0x0049u, 0x004Au, 0x004Bu, 0x004Cu,
      0x004Du, 0x004Eu, 0x004Fu, 0x0050u, 0x0051u, 0x0052u, 0x0053u, 0x0054u,
      0x0055u, 0x0056u, 0x0057u, 0x0058u, 0x0059u, 0x005Au, 0x002Du};
  int x, y, i;
  for (y = 0; y < LATLAS_H; y++) {
    for (x = 0; x < LATLAS_W; x++) {
      size_t p = ((size_t)y * LATLAS_W + (size_t)x) * 3u;
      int cx = (x & 15) * 2 + 1 - 16;
      int cy = (y & 15) * 2 + 1 - 16;
      int d2 = cx * cx + cy * cy;
      int v = 128 + (8 * 8 - d2) / 4;
      unsigned char c;
      if (v < 0)
        v = 0;
      if (v > 255)
        v = 255;
      c = (unsigned char)v;
      g_latlas[p + 0] = c;
      g_latlas[p + 1] = c;
      g_latlas[p + 2] = c;
    }
  }
  for (i = 0; i < 39; i++) {
    sepia_glyph_t *g = &g_lglyphs[i];
    g->codepoint = (uint16_t)k_cp[i];
    g->adv_fu = LADV_FU;
    g->bear_x_fu = 0;
    g->bear_y_fu = LBEAR_Y_FU;
    g->atlas_x = (i & 7) * LCELL;
    g->atlas_y = (i >> 3) * LCELL;
    g->w_px = LCELL;
    g->h_px = LCELL;
    g->atlas_index = (uint16_t)(i + 1);
    g->flags = i == 0 ? 0u : 1u; /* the space has no ink */
    g->reserved = 0u;
  }
  g_lfont.glyphs = g_lglyphs;
  g_lfont.glyph_count = 39u;
  g_lfont.kerns = 0;
  g_lfont.kern_count = 0u;
  g_lfont.upm = 1000;
  g_lfont.ascender_fu = 700;
  g_lfont.descender_fu = -200;
  g_lfont.linegap_fu = 0;
  g_lfont.pxrange_q8 = 1024;
  g_lfont.bake_px = 32;
  g_lfont.reserved[0] = 0;
  g_lfont.reserved[1] = 0;
  g_lfont.reserved[2] = 0;
}

static lk_core *fresh(uint8_t *arena) {
  lk_core *c = lk_init(arena, LK_CORE_ARENA_BYTES, 0);
  if (c == 0)
    return 0;
  lk_text_bind_metrics(c, &g_lfont);
  if (lk_text_bind_atlas(c, g_latlas, LATLAS_W, LATLAS_H) == 0)
    return 0;
  return c;
}

static const uint8_t *pxw(const lk_core *c, int x, int y) {
  return c->cc.work + ((size_t)y * LK_COLOR_STRIDE + (size_t)x) * 3u;
}

static int is_ink(const lk_core *c, int x, int y) {
  const uint8_t *p = pxw(c, x, y);
  return p[0] != 0u || p[1] != 0u || p[2] != 0u;
}

static int r2of(int x, int y) {
  int dx = x - LK_RADIAL_CX;
  int dy = y - LK_RADIAL_CY;
  return dx * dx + dy * dy;
}

/* The band: 88^2 < r^2 <= 116^2 (radial.h LK_RADIAL_RING_IN/RING_OUT). */
static int in_band(int x, int y) {
  int r2 = r2of(x, y);
  return r2 > 88 * 88 && r2 <= 116 * 116;
}

/* One alone-drawn ink set: layout + draw `s` at the layer's own pen and
 * record every inked pixel. `ink` is a 240x240 byte map (1 = ink). */
static int alone_set(const char *s, int em, int32_t arc_bam,
                     uint8_t ink[240 * 240], int *pen_x, int *pen_y,
                     uint16_t *pen_ang) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  lk_core *c;
  lk_text_style_t st;
  int px, py, x, y, n = 0, len = 0;
  uint16_t ang = 0;
  while (s[len] != '\0')
    len += 1;
  c = fresh(arena);
  if (c == 0)
    return -1;
  lk_status_band_pen(arc_bam, em, &px, &py, &ang);
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = LK_TEXT_ALIGN_CENTRE;
  st.flags = 0;
  /* lk_init leaves the boot frame in the work buffer, so clear it: the
   * alone set is this string's ink and nothing else. */
  c_dirty_reset(&c->cc);
  c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
  /* The runs ARE the placement: every run carries the pen's angle, so the
   * test reads the runs of the real placement instead of re-deriving one. */
  if (lk_text_layout_styled(c, s, len, px, py, em, ang, (uint8_t)LK_TOKEN_TEXT, &st) <= 0)
    return -1;
  {
    const lk_glyph_run_t *runs = lk_text_runs(c);
    int nr = lk_text_run_count(c);
    int i;
    if (nr <= 0)
      return -1;
    for (i = 0; i < nr; i++) {
      if (runs[i].angle_bam16 != ang)
        return -2;
    }
  }
  if (lk_text_draw_styled(c, px, py, s, len, em, ang, (uint8_t)LK_TOKEN_TEXT,
                          &st) <= 0)
    return -1;
  memset(ink, 0, 240 * 240);
  for (y = 0; y < 240; y++) {
    for (x = 0; x < 240; x++) {
      if (is_ink(c, x, y)) {
        ink[y * 240 + x] = 1;
        n += 1;
      }
    }
  }
  if (pen_x != 0)
    *pen_x = px;
  if (pen_y != 0)
    *pen_y = py;
  if (pen_ang != 0)
    *pen_ang = ang;
  return n;
}

/* Confinement shared by every band string on every screen: all ink inside
 * the band, none inside the medallion disc. Returns the ink count (0 when
 * the set is empty — a caller that expects ink checks that itself). */
static int check_band_confined(const uint8_t *ink, const char *tag) {
  int x, y, n = 0, bad_band = 0, bad_disc = 0;
  for (y = 0; y < 240; y++) {
    for (x = 0; x < 240; x++) {
      if (ink[y * 240 + x] == 0)
        continue;
      n += 1;
      if (!in_band(x, y))
        bad_band += 1;
      if (r2of(x, y) <= 88 * 88)
        bad_disc += 1;
    }
  }
  if (bad_band != 0)
    printf("  %s: %d ink pixels outside the 88..116 band\n", tag, bad_band);
  CHECK(bad_band == 0, "every status pixel stays in the 88..116 band");
  if (bad_disc != 0)
    printf("  %s: %d ink pixels inside the medallion disc\n", tag, bad_disc);
  CHECK(bad_disc == 0, "no status pixel intersects the medallion disc (r 88)");
  return n;
}

/* The committed HISTORY row band (screens/history/page.c: HI_ROW_TOP 48,
 * HI_ROW_STEP 30, 4 rows; stamp caps end ~top+13) plus the title row
 * (baseline 30, em 12). Status ink must stay below all of it. */
static void check_clear_history(const uint8_t *ink, const char *tag) {
  int x, y, bad = 0, miny = 999;
  for (y = 0; y < 240; y++) {
    for (x = 0; x < 240; x++) {
      if (ink[y * 240 + x] == 0)
        continue;
      if (y < miny)
        miny = y;
      if (y <= 170)
        bad += 1;
    }
  }
  if (bad != 0)
    printf("  %s: %d ink pixels at y<=170 (min y %d)\n", tag, bad, miny);
  CHECK(bad == 0, "no status pixel intersects the HISTORY row band");
}

/* The committed PLAYLIST row band (screens/playlist/page.c: PL_ROW_TOP 52,
 * PL_ROW_STEP 16, 6 rows -> ink y 42..~136) plus the title. */
static void check_clear_playlist(const uint8_t *ink, const char *tag) {
  int x, y, bad = 0, miny = 999;
  for (y = 0; y < 240; y++) {
    for (x = 0; x < 240; x++) {
      if (ink[y * 240 + x] == 0)
        continue;
      if (y < miny)
        miny = y;
      if (y <= 150)
        bad += 1;
    }
  }
  if (bad != 0)
    printf("  %s: %d ink pixels at y<=150 (min y %d)\n", tag, bad, miny);
  CHECK(bad == 0, "no status pixel intersects the PLAYLIST row band");
}

/* The BROWSE grid box (leafos_browse.h: X0 42, Y0 42, 52 px tiles,
 * 3 shown rows -> x/y 42..198). Status ink must stay below it. */
static void check_clear_browse(const uint8_t *ink, const char *tag) {
  int x, y, bad = 0;
  for (y = 0; y < 240; y++) {
    for (x = 0; x < 240; x++) {
      if (ink[y * 240 + x] == 0)
        continue;
      if (x >= 36 && x <= 204 && y >= 36 && y <= 204)
        bad += 1;
    }
  }
  if (bad != 0)
    printf("  %s: %d ink pixels inside the BROWSE grid box\n", tag, bad);
  CHECK(bad == 0, "no status pixel intersects the BROWSE grid box");
}

/* PLAYING's quadrant glyph boxes (layers.c lk_playing_glyphs: top chevron
 * 109..131 x 14..27, bottom transport 110..130 x 212..232, right bars
 * 210..230 x 110..130, left bars 10..30 x 110..130), the diagonal divider
 * rays (|dx|-|dy| within 2 px, r 89..117), the 12 o'clock back bar
 * (x 113..127, y 1..7), the corner text rows (state 55..120 x 15..35,
 * time 55..130 x 200..220) and the liked pip (88..96 x 210..218). */
static int playing_forbidden(int x, int y) {
  int dx = x - LK_RADIAL_CX;
  int dy = y - LK_RADIAL_CY;
  int adx = dx < 0 ? -dx : dx;
  int ady = dy < 0 ? -dy : dy;
  int r2 = dx * dx + dy * dy;
  if (x >= 109 && x <= 131 && y >= 14 && y <= 27)
    return 1;
  if (x >= 110 && x <= 130 && y >= 212 && y <= 232)
    return 1;
  if (x >= 210 && x <= 230 && y >= 110 && y <= 130)
    return 1;
  if (x >= 10 && x <= 30 && y >= 110 && y <= 130)
    return 1;
  if (adx - ady <= 2 && ady - adx <= 2 && r2 >= 89 * 89 && r2 <= 117 * 117)
    return 1;
  if (x >= 113 && x <= 127 && y >= 1 && y <= 7)
    return 1;
  if (x >= 55 && x <= 120 && y >= 15 && y <= 35)
    return 1;
  if (x >= 55 && x <= 130 && y >= 200 && y <= 220)
    return 1;
  if (x >= 88 && x <= 96 && y >= 210 && y <= 218)
    return 1;
  return 0;
}

static void check_clear_playing(const uint8_t *ink, const char *tag) {
  int x, y, bad = 0;
  for (y = 0; y < 240; y++) {
    for (x = 0; x < 240; x++) {
      if (ink[y * 240 + x] == 0)
        continue;
      if (playing_forbidden(x, y)) {
        if (bad < 8)
          printf("  %s: status pixel (%d,%d) hits PLAYING content\n", tag, x,
                 y);
        bad += 1;
      }
    }
  }
  CHECK(bad == 0, "no status pixel overlaps a quadrant glyph, divider, "
                  "chevron, back bar, text row or pip");
}

/* HOME's six sector words, alone-drawn through the PUBLIC recipe
 * (lk_kestrel_point + lk_radial_sincos_q16 + the documented flip, the same
 * recipe layers.c home_label walks), plus the 30-degree boundary spike zone
 * (±5 px around the ray, r 88..116 — the spike triangle is ±2.6 deg at the
 * outer edge, so 5 px is conservative). */

/* ── THE PEN, IN ONE PLACE, SO THE PIN BELOW CAN HOLD IT ─────────────────
 *
 * Until this change the pen was re-derived inline inside home_label_set, i.e.
 * the test restated the value it tested and nothing pinned it: the six words
 * could move a row and every row of this binary stayed green. The derivation
 * lives here once, home_label_set draws through it, and check_home_label_pins
 * below compares its OUTPUT against a committed table. */
static void sector_label_pen(int sector, int *px_out, int *py_out,
                            int32_t *run_out) {
  int ax, ay, cap;
  int32_t run, rs, rc;
  run = (int32_t)kestrel_sector_angles[sector];
  if (run > 16384 && run < 3 * 16384)
    run = (run + 32768) % 65536;
  lk_kestrel_point(kestrel_sector_angles[sector], (int)LK_RADIAL_MID_R, &ax,
                   &ay);
  cap = (12 * LK_RADIAL_LABEL_CAP_Q8) >> 8;
  lk_radial_sincos_q16(run, &rs, &rc);
  *px_out = ax - (int)(((int64_t)cap * (int64_t)rs + 32768) >> 16);
  *py_out = ay + (int)(((int64_t)cap * (int64_t)rc + 32768) >> 16);
  *run_out = run;
}

/* ── THE SIX WORDS NEED A FACE THAT CAN DRAW THEM ───────────────────────
 *
 * FINDING, MEASURED (and the reason the pin below exists at all): the sector
 * vocabulary is LOWERCASE — "back", "browse", "play", "playlist",
 * "history", "settings" (kin-engines kestrel/views/generated/views.c:16-23) —
 * and this binary's synthetic face carries only 0x20, 0x30..0x39, 0x41..0x5A
 * and 0x2D. src/text.c:256/360 SKIPS a codepoint with no glyph, so
 * lk_text_draw_styled returns 0 for every one of the six and home_label_set
 * returned early with an EMPTY ink map. "no status pixel overlaps a HOME
 * sector word" was therefore vacuously true, and patching layers.c
 * home_label's pen by +1 row left the committed home_clock frame
 * (0x5f52510b6a4e8adb) byte-identical — measured, then reverted.
 *
 * This face is a TEST fixture, not a product face: 0x20 and a-z, one cell per
 * glyph from the same formula the uppercase face uses. It makes the words
 * drawable so the pen can be seen moving; the shipped face is Book and is not
 * involved here. */
#define LCATLAS_W 96
#define LCATLAS_H 96
#define LCW 6 /* cells across: 6 x 6 = 36 cells for 27 glyphs */

static uint8_t g_lcatlas[LCATLAS_W * LCATLAS_H * 3];
static sepia_glyph_t g_lcface[27];
static sepia_font_t g_lcfont;

static void build_lc_face(void) {
  int x, y, i;
  for (y = 0; y < LCATLAS_H; y++) {
    for (x = 0; x < LCATLAS_W; x++) {
      size_t p = ((size_t)y * LCATLAS_W + (size_t)x) * 3u;
      int cx = (x & 15) * 2 + 1 - 16;
      int cy = (y & 15) * 2 + 1 - 16;
      int d2 = cx * cx + cy * cy;
      int v = 128 + (8 * 8 - d2) / 4;
      unsigned char c;
      if (v < 0)
        v = 0;
      if (v > 255)
        v = 255;
      c = (unsigned char)v;
      g_lcatlas[p + 0] = c;
      g_lcatlas[p + 1] = c;
      g_lcatlas[p + 2] = c;
    }
  }
  for (i = 0; i < 27; i++) {
    sepia_glyph_t *g = &g_lcface[i];
    g->codepoint = (uint16_t)(i == 0 ? 0x0020u : 0x0061u + (unsigned)(i - 1));
    g->adv_fu = LADV_FU;
    g->bear_x_fu = 0;
    g->bear_y_fu = LBEAR_Y_FU;
    g->atlas_x = (i % LCW) * LCELL;
    g->atlas_y = (i / LCW) * LCELL;
    g->w_px = LCELL;
    g->h_px = LCELL;
    g->atlas_index = (uint16_t)(i + 1);
    g->flags = i == 0 ? 0u : 1u; /* the space has no ink */
    g->reserved = 0u;
  }
  g_lcfont.glyphs = g_lcface;
  g_lcfont.glyph_count = 27u;
  g_lcfont.kerns = 0;
  g_lcfont.kern_count = 0u;
  g_lcfont.upm = 1000;
  g_lcfont.ascender_fu = 700;
  g_lcfont.descender_fu = -200;
  g_lcfont.linegap_fu = 0;
  g_lcfont.pxrange_q8 = 1024;
  g_lcfont.bake_px = 32;
  g_lcfont.reserved[0] = 0;
  g_lcfont.reserved[1] = 0;
  g_lcfont.reserved[2] = 0;
}

static void home_label_set_ex(int sector, int lower, uint8_t ink[240 * 240]) {
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  lk_core *c;
  const char *s;
  int len = 0, px, py, x, y;
  int32_t run;
  lk_text_style_t st;
  memset(ink, 0, 240 * 240);
  c = lk_init(arena, LK_CORE_ARENA_BYTES, 0);
  if (c == 0)
    return;
  if (lower != 0) {
    lk_text_bind_metrics(c, &g_lcfont);
    if (lk_text_bind_atlas(c, g_lcatlas, LCATLAS_W, LCATLAS_H) == 0)
      return;
  } else {
    lk_text_bind_metrics(c, &g_lfont);
    if (lk_text_bind_atlas(c, g_latlas, LATLAS_W, LATLAS_H) == 0)
      return;
  }
  s = kestrel_sector_names[sector];
  if (s == 0)
    return;
  while (s[len] != '\0')
    len += 1;
  sector_label_pen(sector, &px, &py, &run);
  st.tracking_q8 = 0;
  st.word_q8 = 0;
  st.align = LK_TEXT_ALIGN_CENTRE;
  st.flags = 0;
  /* lk_init leaves the boot frame behind: clear it so the set is this
   * label's ink and nothing else. */
  c_dirty_reset(&c->cc);
  c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
  if (lk_text_draw_styled(c, px, py, s, len, 12, (uint16_t)run,
                          (uint8_t)LK_TOKEN_TEXT, &st) <= 0)
    return;
  for (y = 0; y < 240; y++) {
    for (x = 0; x < 240; x++) {
      if (is_ink(c, x, y))
        ink[y * 240 + x] = 1;
    }
  }
}

static void home_label_set(int sector, uint8_t ink[240 * 240]) {
  /* LOWER=1 ON PURPOSE. The shipped vocabulary is lowercase, so the
   * uppercase-only face produced an EMPTY set for all six sectors and every
   * overlap assertion reading it was vacuously true. Measured after the
   * switch: the HOME clock still touches none of the six words, so the claim
   * was true and merely unproven — and it is now proven with the same margin
   * the status strings already rely on (a uniform 500 fu advance is narrower
   * than Book's, so disjointness here has margin on the real face). */
  home_label_set_ex(sector, 1, ink);
}

/* ── THE PIN: the six pens, and a committed frame hash of a LABELLED HOME ──
 *
 * Two assertions, because they catch different drift and both are cheap:
 *
 *   THE PENS       the six (px, py, run) triples against a literal table below.
 *                  This is the number nobody had: it moves the moment an
 *                  angle, LK_RADIAL_MID_R, LK_RADIAL_LABEL_CAP_Q8, the em or
 *                  the flip rule changes.
 *   THE FRAME      a full-frame RGB222 FNV-1a of the HOME screen composed
 *                  through lk_draw with a face that can actually draw the
 *                  words. This is the half the table cannot do: it catches a
 *                  change INSIDE layers.c home_label's own arithmetic, which a
 *                  re-derivation would happily restate.
 *
 * Plus the anti-vacuity check the old code lacked: every one of the six words
 * must INK. An empty ink map is what made the pre-existing overlap assertion
 * true for the wrong reason.
 *
 * SEEN FAILING, both halves, both reverted (src/ and include/ carry neither):
 *   THE FRAME  layers.c home_label's py + 1 (one row for all six words) left
 *              every other row of this binary green, left the committed
 *              home_clock golden (0x5f52510b6a4e8adb) BYTE-IDENTICAL — the
 *              frame-golden suite stayed green — and failed this pin alone.
 *   THE PENS   include/leafos/leafos_styles.h LEAFOS_STYLE_LABEL_R 103 -> 104
 *              (the label radius, one pixel) printed sector 0 at (120,20)
 *              against the pinned (120,21) and failed all six rows.
 *
 * RE-PINNED 2026-11-10, and THE SIX PENS DID NOT MOVE — that is the point of
 * this pin having two halves. layout.c no longer paints the hollow unknown-
 * battery quarter arc, and HOME declares an arc, so the frame moved:
 * 0x7c7b7f9fcbed0b01 -> 0x7865ef617fcc3844. The HOMELABEL table printed
 * above is byte-identical (pens, run angles, ink counts), so the labels are
 * exactly where they were and the only thing that changed is the arc that is
 * gone — which is what a frame hash cannot tell you on its own.
 *
 * RE-PINNED 2026-11-10, FOR THE RING AS SKETCH OPS — and the six pens did NOT
 * move, again, which is the point of this pin having two halves. HOME's ring is
 * six filled wedges plus six stroked spokes drawn by one page draw()
 * (src/screens/home/page.c), so the picture under the words changed:
 * 0x7865ef617fcc3844 -> 0x0458ad6cf32b5e84. The HOMELABEL table printed above
 * is byte-identical — (120,21,0) (206,71,10923) (212,173,54613) (120,227,0)
 * (28,173,10923) (34,71,54613) — so the labels are exactly where they were and
 * the only thing that moved is the band they sit on. That is the confinement
 * this change is gated on: the ring is new, the text is not.
 *
 * RE-PINNED 2026-11-10, FOR THE BOUNDARY GAP — the six pens did NOT move, a
 * third time, and the HOMELABEL table printed above is byte-identical again:
 * 0x0458ad6cf32b5e84 -> 0xe72c329787bdee62. Only the band under the words
 * moved: src/screens/home/page.c lk_home_ring insets each wedge by
 * LK_RADIAL_GAP_HALF_BAM at both ends, so a sector boundary is the separator's
 * dim spike in a wash gap instead of a hairline of the sector's own ink
 * (docs/RADIAL_OS.md §10, measured by tests/test_home_band_parity.c).
 */
/* THE NUMBER IS THE ROW "home_label_frame" IN tests/scenes_expect.c. This
 * file used to carry it as HOME_LABEL_FRAME_PIN; the name stays, the copy does
 * not. */
#define HOME_LABEL_FRAME_PIN sce_expect_frame("home_label_frame")

/* `pins` 1 = compare the row's frame (the DESIGN pin, its own ctest row);
 * 0 = every placement/ink assertion in here and NOT the pin (--gate status, so
 * the pin is never compared twice). */
static void check_home_label_pins(int pins) {
  /* The committed table: {px, py, run_bam} for back, browse, play, playlist,
   * history, settings — the pen layers.c home_label hands to
   * lk_text_draw_shadowed for each of the six sectors. */
  static const int k_pen[6][3] = {
      /* back       */ {120, 21, 0},
      /* browse     */ {206, 71, 10923},
      /* play       */ {212, 173, 54613},
      /* playlist   */ {120, 227, 0},
      /* history    */ {28, 173, 10923},
      /* settings   */ {34, 71, 54613},
  };
  static uint8_t arena[LK_CORE_ARENA_BYTES];
  static uint8_t ink[240 * 240];
  lk_core *c;
  int s, px, py, y, x, n;
  int32_t run;
  uint64_t h;

  for (s = 0; s < 6; s++) {
    sector_label_pen(s, &px, &py, &run);
    printf("HOMELABEL sector=%d name=%s pen=(%d,%d) run=%d pin=(%d,%d,%d)\n",
           s, kestrel_sector_names[s], px, py, (int)run, k_pen[s][0],
           k_pen[s][1], k_pen[s][2]);
    CHECK(px == k_pen[s][0] && py == k_pen[s][1] && (int)run == k_pen[s][2],
          "the sector word's baseline pen is the committed number");
    /* and the word really draws at it (the empty-set trap) */
    home_label_set_ex(s, 1, ink);
    n = 0;
    for (y = 0; y < 240; y++)
      for (x = 0; x < 240; x++)
        if (ink[y * 240 + x] != 0)
          n += 1;
    printf("HOMELABEL sector=%d ink=%d\n", s, n);
    CHECK(n > 0, "the sector word INKS: a face that cannot draw the lowercase "
                 "vocabulary makes every overlap assertion below vacuous");
  }

  /* The frame: HOME composed through the shipped layer stack, with the
   * lowercase-capable face bound so the six words are IN the picture. */
  memset(arena, 0, sizeof(arena));
  c = lk_init(arena, sizeof(arena), 0);
  CHECK(c != 0, "arena init for the HOME label frame");
  if (c == 0)
    return;
  lk_text_bind_metrics(c, &g_lcfont);
  CHECK(lk_text_bind_atlas(c, g_lcatlas, LCATLAS_W, LCATLAS_H) != 0,
        "the lowercase atlas binds");
  lk_draw(c);
  h = lk_frame_hash(c);
  printf("HOMELABEL frame=0x%016llx pin=0x%016llx\n",
         (unsigned long long)h, (unsigned long long)HOME_LABEL_FRAME_PIN);
  if (pins != 0)
    CHECK(h == (uint64_t)HOME_LABEL_FRAME_PIN,
          "the labelled HOME frame is the committed pin: moving ONE sector word "
          "ONE pixel cannot pass");
}

static int near_spike30(int x, int y) {
  int t;
  if (!in_band(x, y))
    return 0;
  /* The 30-degree boundary ray: (120 + t/2, 120 - 0.866 t), t = 88..116. */
  for (t = 88; t <= 116; t++) {
    int sx = 120 + t / 2;
    int sy = 120 - (t * 866 + 500) / 1000;
    int dx = x - sx;
    int dy = y - sy;
    if (dx < 0)
      dx = -dx;
    if (dy < 0)
      dy = -dy;
    if (dx <= 5 && dy <= 5)
      return 1;
  }
  return 0;
}

static void check_clear_home(const uint8_t *ink, const char *tag) {
  uint8_t lab[240 * 240];
  int s, x, y, bad_lab = 0, bad_spike = 0;
  for (s = 0; s < 6; s++) {
    home_label_set(s, lab);
    for (y = 0; y < 240; y++) {
      for (x = 0; x < 240; x++) {
        if (ink[y * 240 + x] != 0 && lab[y * 240 + x] != 0) {
          if (bad_lab < 8)
            printf("  %s: status pixel (%d,%d) hits sector word %d\n", tag, x,
                   y, s);
          bad_lab += 1;
        }
      }
    }
  }
  CHECK(bad_lab == 0, "no status pixel overlaps a HOME sector word");
  for (y = 0; y < 240; y++) {
    for (x = 0; x < 240; x++) {
      if (ink[y * 240 + x] != 0 && near_spike30(x, y)) {
        if (bad_spike < 8)
          printf("  %s: status pixel (%d,%d) hits the 30-degree spike\n", tag,
                 x, y);
        bad_spike += 1;
      }
    }
  }
  CHECK(bad_spike == 0, "no status pixel overlaps the boundary spike");
}

/* Full-frame armed-vs-cleared diff: identical ticks, only the transient
 * fields white-boxed on the cleared core. Every diff pixel must be a member
 * of the alone-drawn status set (the layer drew exactly the placed string)
 * and the diff must be non-empty (the line is visible). `want_centre != 0`
 * is the centre-kept refusal: the diff is asserted INSIDE the disc instead
 * of on the band. `ignore_disc != 0` is the clock pair, whose twin binds a
 * cover: the art swap is disc-only and expected, so r <= 90 is skipped.
 *
 * Membership is against the set DILATED by 1 px: the layer composites the
 * same glyphs over content while the alone draw composites over black, so
 * an edge pixel whose coverage sits on the quantiser threshold can ink in
 * one and not the other. Coverage falls off continuously, so a 1 px
 * dilation absorbs exactly that threshold fringe and nothing else — a
 * status-length-scale coincidence elsewhere stays a failure. */
static int frame_diff_vs_set(lk_core *a, lk_core *b, const uint8_t *set,
                             const char *tag, int want_centre,
                             int ignore_disc) {
  static uint8_t dil[240 * 240];
  const uint8_t *fa = lk_frame(a);
  const uint8_t *fb = lk_frame(b);
  int x, y, i, n = 0, bad = 0, bad_place = 0;
  for (y = 0; y < 240; y++) {
    for (x = 0; x < 240; x++) {
      int dx, dy, any = 0;
      if (set[y * 240 + x] != 0) {
        dil[y * 240 + x] = 1;
        continue;
      }
      for (dy = -1; dy <= 1 && any == 0; dy++) {
        for (dx = -1; dx <= 1; dx++) {
          int xx = x + dx;
          int yy = y + dy;
          if (xx < 0 || xx >= 240 || yy < 0 || yy >= 240)
            continue;
          if (set[yy * 240 + xx] != 0) {
            any = 1;
            break;
          }
        }
      }
      dil[y * 240 + x] = (uint8_t)(any != 0 ? 1 : 0);
    }
  }
  for (i = 0; i < 240 * 240; i++) {
    int xx = i % 240;
    int yy = i / 240;
    int r2 = r2of(xx, yy);
    if (fa[i] == fb[i])
      continue;
    if (ignore_disc != 0 && r2 <= 90 * 90)
      continue;
    n += 1;
    if (dil[i] == 0) {
      if (bad < 8)
        printf("  %s: frame pixel (%d,%d) moved outside the placed set\n",
               tag, xx, yy);
      bad += 1;
    }
    if (want_centre == 0) {
      if (r2 <= 88 * 88 || r2 > 116 * 116)
        bad_place += 1;
    } else {
      if (r2 >= 88 * 88)
        bad_place += 1;
    }
  }
  if (n == 0)
    printf("  %s: armed-vs-cleared frames are identical (invisible line)\n",
           tag);
  CHECK(n > 0, "the status line reaches the frame (visible)");
  CHECK(bad == 0, "the layer drew exactly the placed string");
  CHECK(bad_place == 0, want_centre != 0
                            ? "a centre-kept refusal stays in the disc"
                            : "every moved pixel is on the band");
  return n;
}

/* Drive one screen with armed transient `kind` ('r' refusal, 'h' hint,
 * 'c' clock-by-uncover), draw, then draw its cleared twin. */
static void screen_pair(uint8_t screen, char kind, int refuse_code,
                        lk_core **pa, lk_core **pb) {
  static uint8_t cover[240 * 240];
  lk_core *a = fresh(g_arena1);
  lk_core *b = fresh(g_arena2);
  *pa = a;
  *pb = b;
  if (a == 0 || b == 0)
    return;
  if (screen != (uint8_t)LK_SCREEN_HOME) {
    lk_screen_request(a, screen);
    lk_screen_request(b, screen);
  }
  if (kind == 'r') {
    /* Both twins bind a cover so the cleared twin draws no clock: the
     * diff is the refusal alone (refusals and hints draw with a cover
     * bound — only the clock is suppressed). */
    memset(cover, 0x15, sizeof(cover));
    lk_cover_bind(a, cover, 240, 240);
    lk_cover_bind(b, cover, 240, 240);
    lk_refuse(a, refuse_code);
    b->reason_ticks = 0;
    b->reason = (uint8_t)LK_REASON_NONE;
    b->hint_ticks = 0;
  } else if (kind == 'h') {
    /* Arrival armed the hint on both; clear it on the twin. Both bind a
     * cover so the cleared twin draws no clock either. */
    memset(cover, 0x15, sizeof(cover));
    lk_cover_bind(a, cover, 240, 240);
    lk_cover_bind(b, cover, 240, 240);
    b->hint_ticks = 0;
  } else {
    /* Clock: the twin binds a cover (suppression), the art swap is
     * disc-only so the r>90 diff is pure clock. */
    memset(cover, 0x15, sizeof(cover));
    lk_cover_bind(b, cover, 240, 240);
    b->hint_ticks = 0;
    a->hint_ticks = 0;
  }
  lk_draw(a);
  lk_draw(b);
}

static void check_pen_sane(int32_t arc, int em, const char *tag) {
  int px, py;
  uint16_t ang = 0;
  int dx, dy, r2;
  lk_status_band_pen(arc, em, &px, &py, &ang);
  dx = px - LK_RADIAL_CX;
  dy = py - LK_RADIAL_CY;
  r2 = dx * dx + dy * dy;
  printf("  %s: arc=%d pen=(%d,%d) angle=%u\n", tag, (int)arc, px, py,
         (unsigned)ang);
  CHECK(px >= 0 && px < 240 && py >= 0 && py < 240, "the pen is on the panel");
  CHECK(r2 > 88 * 88 && r2 <= 116 * 116, "the pen sits in the band");
}

int main(int argc, char **argv) {
  /* Per-screen strings: what the owner sees (deliverable: report per
   * screen). The clock is "0:00" at tick 0 ("10:00" is the 5-glyph worst
   * case, also proven); the hint is BACK HIGH; the refusal worst case is
   * SAVE UNREADABLE (14 glyphs, the longest with NO CATALOG MAP). */
  static uint8_t set[240 * 240];
  static uint8_t centre[240 * 240];
  lk_core *a, *b;
  int n, px, py;
  int pins_only = 0;
  int i;
  uint16_t ang;

  /* TWO ROWS OUT OF ONE BINARY. `--gate design` is the HOME_LABEL_FRAME_PIN
   * row and carries SKIP_RETURN_CODE 77, so LEAFOS_DESIGN_GOLDENS can have
   * ctest record it Skipped and count it. `--gate status` is every model proof
   * in this file and has no skip code and no branch on the switch. */
  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--gate") == 0 && i + 1 < argc) {
      if (strcmp(argv[i + 1], "design") == 0)
        pins_only = 1;
      else if (strcmp(argv[i + 1], "status") != 0) {
        printf("unknown gate '%s' (this binary has: status, design)\n",
               argv[i + 1]);
        return 2;
      }
      i++;
    } else {
      printf("usage: %s [--gate status|design]\n", argv[0]);
      return 2;
    }
  }

  build_face();
  build_lc_face();

  if (pins_only) {
    /* The table decides: every row this gate owns is SCE_DESIGN (that is what
     * sce_gate_skippable asks), so a correctness pin filed here would keep the
     * row enforced instead of quietly skipping with it. */
    if (sce_gate_skippable("status-band-label-pin"))
      return design_goldens_skip("HOME_LABEL_FRAME_PIN");
    check_home_label_pins(1);
    if (g_failures != 0) {
      printf("FAILURES %d\n", g_failures);
      return 1;
    }
    printf("OK status-band-label-pin\n");
    return 0;
  }

  /* ── 0. the six HOME sector words: their pens, and a pinned frame ──── */
  printf("HOME LABELS:\n");
  check_home_label_pins(0);

  /* ── 1. the placement mapping (the layer's own functions) ─────────── */
  {
    lk_core *c = fresh(g_arena3);
    CHECK(c != 0, "arena init for the mapping");
    if (c != 0) {
      c->screen = (uint8_t)LK_SCREEN_HOME;
      CHECK(lk_status_arc_bam(c) == (int32_t)LK_STATUS_HOME_BAM,
            "HOME reports the 17-degree arc (3096 BAM)");
      CHECK(lk_status_refusal_centre(c) != 0, "HOME refusals keep the centre");
      c->screen = (uint8_t)LK_SCREEN_PLAYING;
      CHECK(lk_status_arc_bam(c) == (int32_t)LK_STATUS_PLAYING_BAM,
            "PLAYING reports the 65-degree arc (11833 BAM)");
      CHECK(lk_status_refusal_centre(c) != 0,
            "PLAYING refusals keep the centre");
      c->screen = (uint8_t)LK_SCREEN_BROWSE;
      CHECK(lk_status_arc_bam(c) == (int32_t)LK_STATUS_BOTTOM_BAM,
            "BROWSE reports the bottom arc (32768 BAM)");
      CHECK(lk_status_refusal_centre(c) == 0, "BROWSE refusals ride the band");
      c->screen = (uint8_t)LK_SCREEN_HISTORY;
      CHECK(lk_status_arc_bam(c) == (int32_t)LK_STATUS_BOTTOM_BAM,
            "HISTORY reports the bottom arc");
      CHECK(lk_status_refusal_centre(c) == 0,
            "HISTORY refusals ride the band");
      c->screen = (uint8_t)LK_SCREEN_PLAYLIST;
      CHECK(lk_status_arc_bam(c) == (int32_t)LK_STATUS_BOTTOM_BAM,
            "PLAYLIST reports the bottom arc");
      CHECK(lk_status_refusal_centre(c) == 0,
            "PLAYLIST refusals ride the band");
      c->screen = (uint8_t)LK_SCREEN_SETTINGS;
      CHECK(lk_status_arc_bam(c) == (int32_t)LK_STATUS_BOTTOM_BAM,
            "SETTINGS reports the bottom arc");
      CHECK(lk_status_refusal_centre(c) == 0,
            "SETTINGS refusals ride the band");
    }
    printf("MAPPING arcs home=%d playing=%d bottom=%d\n",
           (int)LK_STATUS_HOME_BAM, (int)LK_STATUS_PLAYING_BAM,
           (int)LK_STATUS_BOTTOM_BAM);
  }

  /* ── HOME: the clock on the 17-degree arc ─────────────────────────── */
  printf("HOME:\n");
  check_pen_sane((int32_t)LK_STATUS_HOME_BAM, 11, "home clock em11");
  n = alone_set("10:00", 11, (int32_t)LK_STATUS_HOME_BAM, set, &px, &py,
                &ang);
  CHECK(n > 0, "the HOME clock lays out and inks");
  printf("  home clock: pen=(%d,%d) angle=%u runs ink=%d\n", px, py,
         (unsigned)ang, n);
  if (n > 0) {
    check_band_confined(set, "home clock");
    check_clear_home(set, "home clock");
  }
  /* Wiring: cover-bound (no clock) vs unbound, r>90 diff is pure clock. */
  screen_pair((uint8_t)LK_SCREEN_HOME, 'c', 0, &a, &b);
  if (a != 0 && b != 0)
    frame_diff_vs_set(a, b, set, "home clock", 0, 1);
  /* A refusal on HOME keeps the centre and stays readable. */
  n = alone_set("SAVE UNREADABLE", 9, (int32_t)LK_STATUS_HOME_BAM, set, 0, 0,
                0);
  CHECK(n > 0, "the longest refusal lays out (band pen)");
  screen_pair((uint8_t)LK_SCREEN_HOME, 'r', (int)LK_REASON_BAD_BLOB, &a, &b);
  if (a != 0 && b != 0) {
    /* The centre-kept refusal: draw it alone at the old anchor for the
     * membership half of the wiring proof. */
    static uint8_t arena[LK_CORE_ARENA_BYTES];
    lk_core *d = fresh(arena);
    lk_text_style_t st;
    int x, y;
    memset(centre, 0, sizeof(centre));
    st.tracking_q8 = 0;
    st.word_q8 = 0;
    st.align = LK_TEXT_ALIGN_CENTRE;
    st.flags = 0;
    if (d != 0) {
      lk_text_draw_styled(d, LK_RADIAL_CX, LK_RADIAL_CY + 22,
                          "SAVE UNREADABLE", 15,
                          (int)LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, 0,
                          (uint8_t)LK_TOKEN_TEXT, &st);
      for (y = 0; y < 240; y++) {
        for (x = 0; x < 240; x++) {
          if (is_ink(d, x, y))
            centre[y * 240 + x] = 1;
        }
      }
    }
    frame_diff_vs_set(a, b, centre, "home refusal", 1, 0);
  }

  /* ── PLAYING: hint + clock on the 65-degree arc, refusal in centre ── */
  printf("PLAYING:\n");
  check_pen_sane((int32_t)LK_STATUS_PLAYING_BAM, 9, "playing hint em9");
  n = alone_set("BACK HIGH", 9, (int32_t)LK_STATUS_PLAYING_BAM, set, &px, &py,
                &ang);
  CHECK(n > 0, "the PLAYING hint lays out and inks");
  printf("  playing hint: pen=(%d,%d) angle=%u runs ink=%d\n", px, py,
         (unsigned)ang, n);
  if (n > 0) {
    check_band_confined(set, "playing hint");
    check_clear_playing(set, "playing hint");
  }
  n = alone_set("10:00", 11, (int32_t)LK_STATUS_PLAYING_BAM, set, 0, 0, 0);
  CHECK(n > 0, "the PLAYING clock lays out and inks");
  if (n > 0) {
    check_band_confined(set, "playing clock");
    check_clear_playing(set, "playing clock");
  }
  screen_pair((uint8_t)LK_SCREEN_PLAYING, 'h', 0, &a, &b);
  if (a != 0 && b != 0) {
    n = alone_set("BACK HIGH", 9, (int32_t)LK_STATUS_PLAYING_BAM, set, 0, 0,
                  0);
    if (n > 0)
      frame_diff_vs_set(a, b, set, "playing hint", 0, 0);
  }
  screen_pair((uint8_t)LK_SCREEN_PLAYING, 'r', (int)LK_REASON_NO_CATALOG, &a,
              &b);
  if (a != 0 && b != 0) {
    static uint8_t arena[LK_CORE_ARENA_BYTES];
    lk_core *d = fresh(arena);
    lk_text_style_t st;
    int x, y;
    memset(centre, 0, sizeof(centre));
    st.tracking_q8 = 0;
    st.word_q8 = 0;
    st.align = LK_TEXT_ALIGN_CENTRE;
    st.flags = 0;
    if (d != 0) {
      lk_text_draw_styled(d, LK_RADIAL_CX, LK_RADIAL_CY + 22, "NO CATALOG MAP",
                          14, (int)LEAFOS_STYLE_TYPE_LABEL_SMALL_EM_PX, 0,
                          (uint8_t)LK_TOKEN_TEXT, &st);
      for (y = 0; y < 240; y++) {
        for (x = 0; x < 240; x++) {
          if (is_ink(d, x, y))
            centre[y * 240 + x] = 1;
        }
      }
    }
    frame_diff_vs_set(a, b, centre, "playing refusal", 1, 0);
  }

  /* ── BROWSE: everything on the bottom arc ─────────────────────────── */
  printf("BROWSE:\n");
  check_pen_sane((int32_t)LK_STATUS_BOTTOM_BAM, 9, "browse band em9");
  n = alone_set("SAVE UNREADABLE", 9, (int32_t)LK_STATUS_BOTTOM_BAM, set, &px,
                &py, &ang);
  CHECK(n > 0, "the BROWSE refusal lays out and inks");
  printf("  browse refusal: pen=(%d,%d) angle=%u runs ink=%d\n", px, py,
         (unsigned)ang, n);
  if (n > 0) {
    check_band_confined(set, "browse refusal");
    check_clear_browse(set, "browse refusal");
  }
  n = alone_set("BACK HIGH", 9, (int32_t)LK_STATUS_BOTTOM_BAM, set, 0, 0, 0);
  CHECK(n > 0, "the BROWSE hint lays out and inks");
  if (n > 0) {
    check_band_confined(set, "browse hint");
    check_clear_browse(set, "browse hint");
  }
  screen_pair((uint8_t)LK_SCREEN_BROWSE, 'r', (int)LK_REASON_PACK, &a, &b);
  if (a != 0 && b != 0) {
    n = alone_set("PACK REFUSED", 9, (int32_t)LK_STATUS_BOTTOM_BAM, set, 0, 0,
                  0);
    if (n > 0)
      frame_diff_vs_set(a, b, set, "browse refusal", 0, 0);
  }
  screen_pair((uint8_t)LK_SCREEN_BROWSE, 'h', 0, &a, &b);
  if (a != 0 && b != 0) {
    n = alone_set("BACK HIGH", 9, (int32_t)LK_STATUS_BOTTOM_BAM, set, 0, 0,
                  0);
    if (n > 0)
      frame_diff_vs_set(a, b, set, "browse hint", 0, 0);
  }
  screen_pair((uint8_t)LK_SCREEN_BROWSE, 'c', 0, &a, &b);
  if (a != 0 && b != 0) {
    n = alone_set("0:00", 11, (int32_t)LK_STATUS_BOTTOM_BAM, set, 0, 0, 0);
    if (n > 0) {
      check_band_confined(set, "browse clock");
      check_clear_browse(set, "browse clock");
      frame_diff_vs_set(a, b, set, "browse clock", 0, 1);
    }
  }

  /* ── HISTORY: rows above, status on the bottom arc ────────────────── */
  printf("HISTORY:\n");
  n = alone_set("SAVE UNREADABLE", 9, (int32_t)LK_STATUS_BOTTOM_BAM, set, &px,
                &py, &ang);
  CHECK(n > 0, "the HISTORY refusal lays out and inks");
  printf("  history refusal: pen=(%d,%d) angle=%u runs ink=%d\n", px, py,
         (unsigned)ang, n);
  if (n > 0) {
    check_band_confined(set, "history refusal");
    check_clear_history(set, "history refusal");
  }
  screen_pair((uint8_t)LK_SCREEN_HISTORY, 'r', (int)LK_REASON_NO_QUEUE, &a,
              &b);
  if (a != 0 && b != 0) {
    n = alone_set("NO QUEUE", 9, (int32_t)LK_STATUS_BOTTOM_BAM, set, 0, 0, 0);
    if (n > 0)
      frame_diff_vs_set(a, b, set, "history refusal", 0, 0);
  }
  screen_pair((uint8_t)LK_SCREEN_HISTORY, 'c', 0, &a, &b);
  if (a != 0 && b != 0) {
    n = alone_set("0:00", 11, (int32_t)LK_STATUS_BOTTOM_BAM, set, 0, 0, 0);
    if (n > 0) {
      check_band_confined(set, "history clock");
      check_clear_history(set, "history clock");
      frame_diff_vs_set(a, b, set, "history clock", 0, 1);
    }
  }

  /* ── PLAYLIST: rows above, status on the bottom arc ───────────────── */
  printf("PLAYLIST:\n");
  n = alone_set("PLAYLIST FULL", 9, (int32_t)LK_STATUS_BOTTOM_BAM, set, &px,
                &py, &ang);
  CHECK(n > 0, "the PLAYLIST refusal lays out and inks");
  printf("  playlist refusal: pen=(%d,%d) angle=%u runs ink=%d\n", px, py,
         (unsigned)ang, n);
  if (n > 0) {
    check_band_confined(set, "playlist refusal");
    check_clear_playlist(set, "playlist refusal");
  }
  screen_pair((uint8_t)LK_SCREEN_PLAYLIST, 'h', 0, &a, &b);
  if (a != 0 && b != 0) {
    n = alone_set("BACK HIGH", 9, (int32_t)LK_STATUS_BOTTOM_BAM, set, 0, 0,
                  0);
    if (n > 0)
      frame_diff_vs_set(a, b, set, "playlist hint", 0, 0);
  }
  screen_pair((uint8_t)LK_SCREEN_PLAYLIST, 'c', 0, &a, &b);
  if (a != 0 && b != 0) {
    n = alone_set("0:00", 11, (int32_t)LK_STATUS_BOTTOM_BAM, set, 0, 0, 0);
    if (n > 0) {
      check_band_confined(set, "playlist clock");
      check_clear_playlist(set, "playlist clock");
      frame_diff_vs_set(a, b, set, "playlist clock", 0, 1);
    }
  }

  /* ── SETTINGS: the stub, status on the bottom arc ─────────────────── */
  printf("SETTINGS:\n");
  n = alone_set("BACK HIGH", 9, (int32_t)LK_STATUS_BOTTOM_BAM, set, &px, &py,
                &ang);
  CHECK(n > 0, "the SETTINGS hint lays out and inks");
  printf("  settings hint: pen=(%d,%d) angle=%u runs ink=%d\n", px, py,
         (unsigned)ang, n);
  if (n > 0)
    check_band_confined(set, "settings hint");
  screen_pair((uint8_t)LK_SCREEN_SETTINGS, 'h', 0, &a, &b);
  if (a != 0 && b != 0) {
    n = alone_set("BACK HIGH", 9, (int32_t)LK_STATUS_BOTTOM_BAM, set, 0, 0,
                  0);
    if (n > 0)
      frame_diff_vs_set(a, b, set, "settings hint", 0, 0);
  }

  if (g_failures == 0)
    printf("OK status-band-placement\n");
  else
    printf("FAILURES %d\n", g_failures);
  return g_failures != 0;
}
