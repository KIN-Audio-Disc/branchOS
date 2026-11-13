/* main.c — radialpreview: look at the pie menu with your own eyes.
 *
 * Host-only (tools/README.md rule 1: never linked into firmware; libc is fine
 * here). It renders the radial skeleton (src/radial.c, docs/RADIAL_OS.md §3)
 * through the REAL text path — a generated `sepia_metrics.h` and its
 * `atlas.rgb` — and writes 240x240 P6 PPM frames plus one contact sheet, so a
 * human can see whether the sectors are even, the labels collide, the selection
 * is obvious and the text sits inside its band. No PNG library: PPM is a header
 * and raw bytes.
 *
 * It is NOT a test. The gates are tests/test_radial.c; this tool exists because
 * "the hash matches" is not the same claim as "the pie looks like a pie". Every
 * frame prints its hash and its wall-clock cost beside the picture, so a
 * reviewer has both.
 *
 *   radialpreview --metrics out/book/sepia_metrics.h --atlas out/book/atlas.rgb \
 *                 --out /tmp/radial
 *
 * writes /tmp/radial-sheet.ppm (5 x 3 frames) and /tmp/radial-<name>.ppm per
 * frame. Convert with anything; nothing here depends on the converter.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "gyrfalcon_color.h"
#include "leafos_core.h"
#include "radial.h"

#define MAX_GLYPHS 4096
#define MAX_KERNS 65536

static uint8_t g_arena[LK_CORE_ARENA_BYTES];
static sepia_glyph_t g_glyphs[MAX_GLYPHS];
static sepia_kern_t g_kerns[MAX_KERNS];
static sepia_font_t g_font;
static uint8_t *g_rgb;

/* The sheet: 5 x 3 frames of 240x240, RGB888. Static: 2.6 MB is nothing on a
 * host and this tool never runs on the device. */
#define SHEET_COLS 5
#define SHEET_ROWS 3
static uint8_t g_sheet[SHEET_COLS * LK_COLOR_W * SHEET_ROWS * LK_COLOR_H * 3];

/* The menu a ring of n items shows: short words, so the geometry is the thing
 * under test and not the vocabulary. */
static const char *const g_labels[LK_RADIAL_ITEM_MAX] = {
    "play", "mix",  "crate", "art",  "radio", "core", "eq",  "sleep",
    "love", "tags", "next",  "rate", "scan",  "info", "time", "menu"};

static int fail(const char *what) {
  fprintf(stderr, "radialpreview: %s\n", what);
  return 1;
}

/* ── the metrics parser (the artefact's row format, read by a second reader) ─ */
static int next_token(const char **p, char *out, size_t cap) {
  const char *s = *p;
  size_t n = 0;
  while (*s == ' ' || *s == ',' || *s == '\t')
    s++;
  if (*s == '\0' || *s == '}' || *s == '{')
    return 0;
  while (*s != '\0' && *s != ',' && *s != '}' && n + 1 < cap)
    out[n++] = *s++;
  while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '\t'))
    n--;
  out[n] = '\0';
  *p = s;
  return n > 0;
}

static long tok_num(const char *t) {
  if (t[0] == '0' && (t[1] == 'x' || t[1] == 'X'))
    return (long)strtol(t + 2, 0, 16);
  return strtol(t, 0, 10);
}

static int parse_metrics(const char *path) {
  static char text[1 << 20];
  FILE *f = fopen(path, "rb");
  size_t n;
  char *line;
  char *save_line = 0;
  int nglyph = 0, nkern = 0, in_face = 0, nface = 0;
  int face[11];
  char tok[16][32];
  if (f == 0)
    return -1;
  n = fread(text, 1, sizeof(text) - 1, f);
  fclose(f);
  text[n] = '\0';
  for (line = strtok_r(text, "\n", &save_line); line != 0;
       line = strtok_r(0, "\n", &save_line)) {
    int nt = 0;
    const char *p;
    if (in_face) {
      /* Between `const sepia_font_t sepia_font_x = {` and its `};`: the numbers
       * in order, with pointer members (they name an array) and comments
       * stripped. The reserved tail is a braced triple of zeros. */
      char buf[96];
      const char *q = strstr(line, "/*");
      size_t len = q != 0 ? (size_t)(q - line) : strlen(line);
      size_t k = 0, i;
      if (len >= sizeof(buf))
        len = sizeof(buf) - 1;
      for (i = 0; i < len; i++)
        if (line[i] != ' ' && line[i] != '\t')
          buf[k++] = line[i];
      buf[k] = '\0';
      if (strstr(buf, "};") != 0)
        in_face = 0;
      if (strchr(buf, '_') == 0) {
        char *t;
        char *st = 0;
        for (t = strtok_r(buf, "{},;", &st); t != 0;
             t = strtok_r(0, "{},;", &st)) {
          if (nface < 11 && (t[0] == '-' || (t[0] >= '0' && t[0] <= '9')))
            face[nface++] = (int)strtol(t, 0, 10);
        }
      } else if (strstr(buf, "};") != 0) {
        in_face = 0;
      }
      continue;
    }
    if (strstr(line, "const sepia_font_t sepia_font_") != 0 &&
        strstr(line, "= {") != 0) {
      in_face = 1;
      continue;
    }
    if (strncmp(line, "  { 0x", 6) != 0)
      continue;
    p = line + 3;
    while (nt < 16 && next_token(&p, tok[nt], sizeof(tok[nt])))
      nt += 1;
    if (nt == 11 && nglyph < MAX_GLYPHS) {
      sepia_glyph_t *g = &g_glyphs[nglyph++];
      g->codepoint = (uint16_t)tok_num(tok[0]);
      g->adv_fu = (int16_t)tok_num(tok[1]);
      g->bear_x_fu = (int16_t)tok_num(tok[2]);
      g->bear_y_fu = (int16_t)tok_num(tok[3]);
      g->atlas_x = (uint8_t)tok_num(tok[4]);
      g->atlas_y = (uint8_t)tok_num(tok[5]);
      g->w_px = (uint8_t)tok_num(tok[6]);
      g->h_px = (uint8_t)tok_num(tok[7]);
      g->atlas_index = (uint16_t)tok_num(tok[8]);
      g->flags = (uint8_t)tok_num(tok[9]);
      g->reserved = (uint8_t)tok_num(tok[10]);
    } else if (nt == 3 && nkern < MAX_KERNS) {
      g_kerns[nkern].left_cp = (uint16_t)tok_num(tok[0]);
      g_kerns[nkern].right_cp = (uint16_t)tok_num(tok[1]);
      g_kerns[nkern].kern_fu = (int16_t)tok_num(tok[2]);
      nkern += 1;
    }
  }
  if (nglyph <= 0 || nface != 11)
    return -1;
  g_font.glyphs = g_glyphs;
  g_font.kerns = nkern > 0 ? g_kerns : 0;
  g_font.glyph_count = (uint32_t)nglyph;
  g_font.kern_count = (uint32_t)nkern;
  g_font.upm = face[2];
  g_font.ascender_fu = face[3];
  g_font.descender_fu = face[4];
  g_font.linegap_fu = face[5];
  g_font.pxrange_q8 = face[6];
  g_font.bake_px = (uint8_t)face[7];
  g_font.reserved[0] = g_font.reserved[1] = g_font.reserved[2] = 0;
  return nglyph;
}

static uint8_t *read_file(const char *path, long *len) {
  FILE *f = fopen(path, "rb");
  long n;
  uint8_t *p;
  if (f == 0)
    return 0;
  fseek(f, 0, SEEK_END);
  n = ftell(f);
  fseek(f, 0, SEEK_SET);
  p = (uint8_t *)malloc((size_t)n);
  if (p == 0 || fread(p, 1, (size_t)n, f) != (size_t)n) {
    fclose(f);
    free(p);
    return 0;
  }
  fclose(f);
  *len = n;
  return p;
}

static uint64_t fnv1a(const uint8_t *p, size_t n) {
  uint64_t h = 14695981039346656037ull;
  size_t i;
  for (i = 0; i < n; i++) {
    h ^= (uint64_t)p[i];
    h *= 1099511628211ull;
  }
  return h;
}

static int write_ppm(const char *path, const uint8_t *rgb, int w, int h) {
  FILE *f = fopen(path, "wb");
  if (f == 0)
    return -1;
  fprintf(f, "P6\n%d %d\n255\n", w, h);
  if (fwrite(rgb, 1, (size_t)w * (size_t)h * 3u, f) !=
      (size_t)w * (size_t)h * 3u) {
    fclose(f);
    return -1;
  }
  fclose(f);
  return 0;
}

static double now_ms(void) {
  struct timespec ts;
  timespec_get(&ts, TIME_UTC);
  return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

/* ── one frame ─────────────────────────────────────────────────────────── */
typedef struct {
  const char *name;
  int n;
  int em;
  int label_mode;
  int index;    /* >= 0: index mode showing this item's initial */
  int detents;  /* detents applied before drawing */
  int ticks;    /* damp ticks after them (0 = settle fully) */
  int bands;
} frame_t;

/* The chord of one sector at radius `rm`, rounded: 2*rm*sin(pi/n), with the
 * sine from the renderer's single trigonometric authority. */
static int chord_at(int rm, int n) {
  int32_t s, c;
  lk_bam_sincos((int)((LK_TURN / 2) / (int32_t)n), &s, &c);
  return (int)(((int64_t)2 * rm * s + 32768) >> 16);
}

/* What the label alone painted on a clean plane: where it landed, how wide it
 * got, and how much of it stands in a NEIGHBOUR's sector (a collision measured
 * by the renderer's own partition, not by a second opinion about the geometry).
 * Shared by the legacy frames and the comparison sheet so both report the same
 * quantity. */
typedef struct {
  int spill;
  int widest;
  int r2_min;
  int r2_max;
} label_probe_t;

static void probe_labels(lk_core *c, lk_radial_t *r, label_probe_t *out) {
  const int n = lk_radial_count(r);
  int i, x, y;
  /* THE PLANE IS BLACK, AND THE SELECTED LABEL'S SLOT IS BASE.
   *
   * `label_colour` (src/radial.c:795) paints the SELECTED item's label in
   * LK_TOKEN_BASE, and BASE is 0,0,0 for every candidate Look (main.c:478-487,
   * src/registry.c:111-113). On a black probe plane that word is black on
   * black: the ink test below skips it, the widest run is measured over n-1
   * labels, and the number this tool prints as "the fit" silently omits the
   * one word the shell always draws. `compose` compensates for the same fact
   * on the frame (main.c:663-668); the probe has to compensate too.
   *
   * What is measured here is GEOMETRY — the widest run, its r^2 range, and the
   * pixels standing in a neighbour's sector — and the extent of a glyph run
   * does not depend on the ink it is drawn with. So BASE is pointed at TEXT
   * for the probe and restored afterwards; the composed frame is not touched
   * (it is cleared and drawn by the caller, after this returns). */
  const uint32_t fg = lk_tokens_get(c, LK_TOKEN_TEXT);
  const uint32_t bg = lk_tokens_get(c, LK_TOKEN_BASE);
  const int swap = fg != 0u && fg != bg;
  out->spill = 0;
  out->widest = 0;
  out->r2_min = 1 << 30;
  out->r2_max = 0;
  if (swap != 0)
    lk_tokens_bg_set(c, (int32_t)((fg >> 24) & 0xFFu),
                     (int32_t)((fg >> 16) & 0xFFu),
                     (int32_t)((fg >> 8) & 0xFFu), (int32_t)(fg & 0xFFu));
  /* Each label is drawn ALONE on a clean plane, then every inked pixel is
   * asked which sector it stands in. This runs BEFORE the frame is drawn, so
   * it clears the plane n times; the caller resets and clears again before the
   * real composition. */
  for (i = 0; i < n; i++) {
    int x0 = 99999, x1 = -99999;
    c_dirty_reset(&c->cc);
    c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
    if (lk_radial_index_mode(r) >= 0 || lk_radial_draw_label(c, r, i) <= 0)
      continue;
    for (y = 0; y < LK_COLOR_H; y++) {
      for (x = 0; x < LK_COLOR_W; x++) {
        const uint8_t *p =
            c->cc.work + ((size_t)y * LK_COLOR_STRIDE + (size_t)x) * 3u;
        if (p[0] == 0u && p[1] == 0u && p[2] == 0u)
          continue;
        if (lk_radial_sector_at(r, x, y) != i)
          out->spill += 1;
        {
          const int dx = x - LK_RADIAL_CX;
          const int dy = y - LK_RADIAL_CY;
          const int r2 = dx * dx + dy * dy;
          if (r2 < out->r2_min)
            out->r2_min = r2;
          if (r2 > out->r2_max)
            out->r2_max = r2;
        }
        if (x < x0)
          x0 = x;
        if (x > x1)
          x1 = x;
      }
    }
    if (x1 >= x0 && x1 - x0 + 1 > out->widest)
      out->widest = x1 - x0 + 1;
  }
  /* Restore BASE exactly as it was (both branches gated on the same test, so
   * the token row cannot diverge from the one the caller set). */
  if (swap != 0)
    lk_tokens_bg_set(c, (int32_t)((bg >> 24) & 0xFFu),
                     (int32_t)((bg >> 16) & 0xFFu),
                     (int32_t)((bg >> 8) & 0xFFu), (int32_t)(bg & 0xFFu));
}

static int g_sheet_slot = 0;

static void draw_frame(lk_core *c, const frame_t *f) {
  lk_radial_t r;
  double t0, t1;
  uint64_t h;
  int i, ink = 0, out_band = 0, out_ap = 0, x, y;
  int minr2 = 1 << 30, maxr2 = 0;
  int spill, maxw, lr_min, lr_max;
  label_probe_t probe;

  lk_radial_init(&r, f->n);
  lk_radial_labels(&r, g_labels, LK_RADIAL_ITEM_MAX);
  lk_radial_em(&r, f->em);
  lk_radial_label_mode(&r, f->label_mode);
  for (i = 0; i < 4096 && lk_radial_tick(&r) == 0; i++)
    ;
  if (f->detents != 0)
    (void)lk_radial_turn(&r, f->detents);
  if (f->ticks > 0) {
    for (i = 0; i < f->ticks; i++)
      (void)lk_radial_tick(&r);
  } else {
    for (i = 0; i < 4096 && lk_radial_tick(&r) == 0; i++)
      ;
  }
  lk_radial_set_index_mode(&r, f->index);

  /* Do the labels collide? probe_labels draws each label ALONE on a clean
   * plane and counts the pixels that land in a NEIGHBOUR's wedge, and records
   * the widest label in pixels so the fit is a number against the chord it has
   * to live in. */
  probe_labels(c, &r, &probe);
  spill = probe.spill;
  maxw = probe.widest;
  lr_min = probe.r2_min;
  lr_max = probe.r2_max;

  c_dirty_reset(&c->cc);
  c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
  t0 = now_ms();
  lk_radial_draw(c, &r, (unsigned)f->bands);
  t1 = now_ms();
  c_quantize_frame(&c->cc, 1);
  h = lk_frame_hash(c);

  /* Measure: every inked pixel's radius (so "does the label sit in its band" is
   * a number and not a squint), and how many leave the band or the aperture. */
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      const uint8_t *p = c->cc.work + ((size_t)y * LK_COLOR_STRIDE + (size_t)x) * 3u;
      const int dx = x - LK_RADIAL_CX;
      const int dy = y - LK_RADIAL_CY;
      const int r2 = dx * dx + dy * dy;
      if (p[0] == 0u && p[1] == 0u && p[2] == 0u)
        continue;
      ink += 1;
      if (r2 < minr2)
        minr2 = r2;
      if (r2 > maxr2)
        maxr2 = r2;
      if (r2 > LK_RADIAL_APERTURE_R * LK_RADIAL_APERTURE_R)
        out_ap += 1;
      /* Past the bezel's own radius. c_ring documents that its outermost
       * sample lies on, or at most one pixel outside, the radius it is given,
       * so the bezel's outline at 118 legitimately reaches 119 — measured and
       * reported rather than assumed away. Nothing here is clipped by the
       * 120-px aperture (aperture_out is the field that says that). */
      if (r2 > LK_RADIAL_BEZEL_OUT * LK_RADIAL_BEZEL_OUT)
        out_band += 1;
    }
  }
  printf("FRAME %-14s n=%2d em=%2d sel=%2d hash=0x%016llx draw=%.3f ms "
         "ink=%5d r2=%d..%d beyond_118=%d aperture_out=%d label_spill=%d "
         "widest_label=%dpx chord@75=%dpx label_r2=%d..%d\n",
         f->name, f->n, f->em, lk_radial_selection(&r), (unsigned long long)h,
         t1 - t0, ink, minr2, maxr2, out_band, out_ap, spill, maxw,
         chord_at((LK_RADIAL_RING_IN + LK_RADIAL_RING_OUT) / 2, f->n),
         lr_max > 0 ? lr_min : -1, lr_max);

  if (g_sheet_slot < SHEET_COLS * SHEET_ROWS) {
    const int col = g_sheet_slot % SHEET_COLS;
    const int row = g_sheet_slot / SHEET_COLS;
    for (y = 0; y < LK_COLOR_H; y++) {
      const size_t dst =
          (((size_t)(row * LK_COLOR_H + y) * (SHEET_COLS * LK_COLOR_W)) +
           (size_t)(col * LK_COLOR_W)) *
          3u;
      memcpy(g_sheet + dst,
             c->cc.work + (size_t)y * LK_COLOR_STRIDE * 3u,
             (size_t)LK_COLOR_W * 3u);
    }
    g_sheet_slot += 1;
  }
}

/* ══ THE COMPARISON SHEET (--sheet) ═══════════════════════════════════════
 *
 * WHY. Three design memos argued about WHERE the label lives and WHAT carries
 * the selection, and every number in them was computed from band geometry —
 * none was measured. This mode renders the three positions side by side, at
 * 1:1, and prints c_dirty_lines() beside each frame, so the argument becomes a
 * table instead of a paragraph.
 *
 * THE MATRIX. n {3,8,12,16} x bisector {12,3,6,9 o'clock} x label
 * {none,tangent,radial} x carrier {wedge,needle,tick}, for every accent triple
 * that survives the contrast test (see ACCENT below). One run, one directory.
 *
 * THE THREE POSITIONS, reproduced and not compromised:
 *   A  label=none  + carrier=tick    — hub only, a mark in the bezel band
 *   B  label=radial+ carrier=needle  — the pen at the outer end grows inward
 *   C  label=tangent+carrier=tick    — the contract's choice (RADIAL_OS.md §10)
 *                    (or carrier=wedge, which is what ships today)
 *
 * WHERE THE CARRIERS COME FROM. The wedge is the SHIPPED one: `sector_ink`
 * (src/radial.c:654) paints the selected sector with LK_TOKEN_SELECTION. The
 * tick is the SHIPPED one too: `band_bezel` (src/radial.c:1110-1124) already
 * paints an extended accent tick at the selection. The needle does not exist in
 * the library, so it is drawn HERE, on top of the base ring — and src/ is out
 * of scope for this change, so "no wedge" is expressed with a public setter:
 * the SELECTION token is pointed at BASE for the fill pass only, which makes
 * the ring the base ring. The tool does not edit radial.c to get a carrier it
 * cannot express, and says so here rather than quietly shipping two renderers.
 *
 * ONE CONSEQUENCE, AND THE COMPENSATION. With no wedge behind it, the selected
 * sector's label is drawn in the BASE slot (label_colour, src/radial.c:795) —
 * BASE on BASE is invisible. For the two wedgeless carriers the tool points the
 * BASE slot at TEXT for the label pass. That is a render parameter, restored
 * immediately, and it is the only way to draw position B/C without touching
 * src/.
 *
 * WHAT dirty_lines MEANS HERE. Two different questions, both answered, because
 * a full ring repaint makes the first nearly useless on a round band:
 *
 *   dirty       c_dirty_lines() after ONE DETENT's redraw: the ring and the
 *               bezel repainted at selection+1 over the frame that is already
 *               on the plane. This is the partial-flush bus cost (panel_bytes
 *               == dirty * LK_COLOR_STRIDE, gyrfalcon's contract).
 *   changed     pixels that actually differ across that detent. This is the
 *               payload, and it is what separates the carriers.
 *   carrier_rows the rows the CARRIER ALONE occupies at one selection — the
 *               quantity the memos computed (72-148 wedge, 2-22 needle,
 *               2-11 tick) and the one this sheet replaces with a measurement.
 *
 * Determinism: every frame and every sheet prints its FNV-1a, the same hash
 * form the gates print (tools/README rule 2). Nothing here reads the clock
 * except the legacy draw-time column, which the sheet does not print.
 */
#define SHEET_DIR_DEFAULT "/tmp/radialsheet"
#define MAT_COLS 4 /* the four bisector positions, 12/3/6/9 o'clock */
#define MAT_ROWS 3 /* the three carriers */

/* The matrix sheet: MAT_COLS x MAT_ROWS frames of 240x240, RGB888. Static for
 * the same reason g_sheet is: this is a host tool. */
static uint8_t g_matrix[MAT_COLS * LK_COLOR_W * MAT_ROWS * LK_COLOR_H * 3];
/* The previous composed frame, for the changed-pixel count across a detent. */
static uint8_t g_prev[LK_COLOR_STRIDE * LK_COLOR_H * 3];

typedef struct {
  uint8_t r, g, b;
} rgb_t;

typedef struct {
  const char *name;
  const char *why;
  rgb_t bg, fg, ac;
} accent_t;

/* The colour half of the matrix.
 *
 * Every channel is a level of the RGB222 lattice — {0, 85, 170, 255}, the only
 * levels the panel can show — because a colour the quantiser has to move is a
 * colour this sheet would be lying about. `kin` is the shipped leafos default
 * (0x50,0x8C,0xFF) snapped onto that lattice: 80->85, 140->170, 255->255.
 * `graphite` is deliberately marginal, so the contrast test is shown rejecting
 * something rather than merely passing everything. */
static const accent_t g_accents[] = {
    {"kin", "leafos default 0x50,0x8C,0xFF snapped to the lattice",
     {0u, 0u, 0u}, {255u, 255u, 255u}, {85u, 170u, 255u}},
    {"ember", "warm accent on the same panel inks",
     {0u, 0u, 0u}, {255u, 255u, 255u}, {170u, 85u, 0u}},
    {"graphite", "deliberately marginal: accent one lattice step off base",
     {0u, 0u, 0u}, {170u, 170u, 170u}, {85u, 85u, 85u}},
};
#define N_ACCENTS ((int)(sizeof(g_accents) / sizeof(g_accents[0])))

/* A mark needs 3:1 against what it sits on; text needs 4.5:1 (WCAG 2.1 AA).
 * Kept in thousandths so the whole test is integer. */
#define CONTRAST_MARK_MILLI 3000
#define CONTRAST_TEXT_MILLI 4500

/* sRGB linearisation, INTEGER ONLY and only for the four lattice levels: the
 * contract permits no other channel value here, so four constants are the whole
 * table (and an off-lattice channel is a REFUSAL, not a silent snap — the
 * quantiser would otherwise be measuring a colour nobody asked for). Values are
 * 1e6 * the sRGB-to-linear transfer function at 85/255, 170/255 and 1. */
static long lattice_lin_1e6(int v) {
  switch (v) {
  case 0:
    return 0;
  case 85:
    return 90842;
  case 170:
    return 401978;
  case 255:
    return 1000000;
  default:
    return -1; /* off the lattice: refuse rather than measure a fiction */
  }
}

/* WCAG relative luminance, 1e6 units; *ok = 0 when a channel is off-lattice. */
static long lum_1e6(const rgb_t *c, int *ok) {
  const long r = lattice_lin_1e6(c->r);
  const long g = lattice_lin_1e6(c->g);
  const long b = lattice_lin_1e6(c->b);
  if (r < 0 || g < 0 || b < 0) {
    *ok = 0;
    return 0;
  }
  *ok = 1;
  /* (0.2126 R + 0.7152 G + 0.0722 B) with the 1e6 scale folded in. */
  return (2126 * r + 7152 * g + 722 * b) / 10000;
}

/* Contrast ratio in thousandths: (Yhi + 0.05) / (Ylo + 0.05). */
static long contrast_milli(const rgb_t *a, const rgb_t *b, int *ok) {
  int oka, okb;
  const long la = lum_1e6(a, &oka);
  const long lb = lum_1e6(b, &okb);
  const long hi = la > lb ? la : lb;
  const long lo = la > lb ? lb : la;
  if (!oka || !okb) {
    *ok = 0;
    return 0;
  }
  *ok = 1;
  return ((hi + 50000) * 1000) / (lo + 50000);
}

static void print_milli(const char *what, long m, int ok) {
  if (!ok)
    printf(" %s=off-lattice", what);
  else
    printf(" %s=%ld.%02ld:1", what, m / 1000, (m % 1000) / 10);
}

/* The carriers, in matrix order (row of the montage). */
enum { CARRIER_WEDGE = 0, CARRIER_NEEDLE = 1, CARRIER_TICK = 2 };
static const char *const g_carrier_names[] = {"wedge", "needle", "tick"};

/* The label treatments, in matrix order. -1 is "no words in the ring" (position
 * A): the hub keeps its word, which is the whole point of A. */
#define LABEL_NONE (-1)
static const int g_label_modes[] = {LABEL_NONE, LK_RADIAL_LABEL_TANGENT,
                                    LK_RADIAL_LABEL_RADIAL};

/* The label treatment's name. The mode VALUES are the library's (TANGENT is 0,
 * RADIAL is 1), so they cannot index this table; LABEL_NONE is this tool's
 * additive "no words in the ring" position and has no library value. */
static const char *label_name(int mode) {
  if (mode == LABEL_NONE)
    return "none";
  return mode == (int)LK_RADIAL_LABEL_RADIAL ? "radial" : "tangent";
}

/* The four bisector positions the sheet varies, as clock face -> BAM16 in the
 * y-down frame (0 = 3 o'clock, 16384 = 6 o'clock, 49152 = 12 o'clock). */
static const int g_clock[] = {12, 3, 6, 9};
static const int32_t g_clock_bam[] = {49152, 0, 16384, 32768};

/* The three system colours, through the PUBLIC setters (the same rows the Look
 * page edits), so nothing here writes the registry by hand. */
static void tokens_set(lk_core *c, const accent_t *a) {
  lk_tokens_fg_set(c, a->fg.r, a->fg.g, a->fg.b, 255);
  lk_tokens_bg_set(c, a->bg.r, a->bg.g, a->bg.b, 255);
  lk_tokens_ac_set(c, a->ac.r, a->ac.g, a->ac.b, 255);
}

/* The radial needle: a short run at the SELECTED sector's bisector, r 94..104,
 * three sample lines wide, in the accent. Host-only, integer-only, and built on
 * lk_bam_sincos — the one trigonometric table — with polar_point's rounding
 * convention (+32768 >> 16) copied from src/radial.c:119 so the sample lands on
 * the same lattice the renderer's do. */
static void draw_needle(lk_core *c, const lk_radial_t *r, const accent_t *a) {
  const int sel = lk_radial_selection(r);
  const int r0 = 94, r1 = LK_RADIAL_RING_OUT; /* 104 */
  const lk_cpaint p =
      lk_cpaint_solid((lk_rgba){a->ac.r, a->ac.g, a->ac.b, 255u});
  int32_t s, co;
  int j;
  if (sel < 0)
    return;
  lk_bam_sincos(lk_radial_bisector(r, sel), &s, &co);
  for (j = -1; j <= 1; j++) {
    /* The perpendicular of (cos, sin) is (-sin, cos); j offsets the needle
     * across the radius so it reads as a mark and not as a hairline. */
    const int ox = (int)((-(int64_t)j * s + 32768) >> 16);
    const int oy = (int)(((int64_t)j * co + 32768) >> 16);
    const int x0 = LK_RADIAL_CX + (int)(((int64_t)r0 * co + 32768) >> 16) + ox;
    const int y0 = LK_RADIAL_CY + (int)(((int64_t)r0 * s + 32768) >> 16) + oy;
    const int x1 = LK_RADIAL_CX + (int)(((int64_t)r1 * co + 32768) >> 16) + ox;
    const int y1 = LK_RADIAL_CY + (int)(((int64_t)r1 * s + 32768) >> 16) + oy;
    c_line(&c->cc, x0, y0, x1, y1, p);
  }
}

/* The bezel's selected tick, ALONE — for measuring what a tick costs. The radii
 * are band_bezel's own (src/radial.c:1116-1118: r0 = BEZEL_IN + 2,
 * r1 = BEZEL_OUT - 1 for the selected item), so the isolated segment is the
 * shipped one and not an approximation of it. */
static void draw_tick(lk_core *c, const lk_radial_t *r, const accent_t *a) {
  const int sel = lk_radial_selection(r);
  const lk_cpaint p =
      lk_cpaint_solid((lk_rgba){a->ac.r, a->ac.g, a->ac.b, 255u});
  int32_t s, co;
  int x0, y0, x1, y1;
  if (sel < 0)
    return;
  lk_bam_sincos(lk_radial_bisector(r, sel), &s, &co);
  x0 = LK_RADIAL_CX + (int)(((int64_t)(LK_RADIAL_BEZEL_IN + 2) * co + 32768) >> 16);
  y0 = LK_RADIAL_CY + (int)(((int64_t)(LK_RADIAL_BEZEL_IN + 2) * s + 32768) >> 16);
  x1 = LK_RADIAL_CX + (int)(((int64_t)(LK_RADIAL_BEZEL_OUT - 1) * co + 32768) >> 16);
  y1 = LK_RADIAL_CY + (int)(((int64_t)(LK_RADIAL_BEZEL_OUT - 1) * s + 32768) >> 16);
  c_line(&c->cc, x0, y0, x1, y1, p);
}

/* ONE carrier, alone on a clean plane (the memo's quantity). */
static void draw_carrier_only(lk_core *c, lk_radial_t *r, int carrier,
                              const accent_t *a) {
  if (carrier == CARRIER_NEEDLE)
    draw_needle(c, r, a);
  else if (carrier == CARRIER_TICK)
    draw_tick(c, r, a);
  else
    (void)lk_radial_fill_sectors(c, r, lk_radial_selection(r), 255);
}

/* The composed frame, in the contract's band order (hub, item ring, bezel) and
 * through the PUBLIC draw entry points only — band_item is literally
 * fill_sectors + draw_labels (src/radial.c:1096-1099), and band_bezel is
 * lk_radial_draw(BAND_BEZEL), so nothing here is a second composition. */
static void compose(lk_core *c, lk_radial_t *r, unsigned bands, int label,
                    int carrier, const accent_t *a) {
  tokens_set(c, a);
  if ((bands & LK_RADIAL_BAND_HUB) != 0u)
    lk_radial_draw(c, r, LK_RADIAL_BAND_HUB);
  if ((bands & LK_RADIAL_BAND_ITEM) != 0u) {
    if (carrier == CARRIER_WEDGE) {
      (void)lk_radial_fill_sectors(c, r, -1, 255);
    } else {
      /* No wedge: point the SELECTION token at BASE for the fill only, so the
       * selected sector is the same ink as its neighbours and the tool's own
       * carrier is the single selection mark. */
      lk_tokens_ac_set(c, a->bg.r, a->bg.g, a->bg.b, 255);
      (void)lk_radial_fill_sectors(c, r, -1, 255);
      lk_tokens_ac_set(c, a->ac.r, a->ac.g, a->ac.b, 255);
    }
    if (label >= 0) {
      if (carrier == CARRIER_WEDGE) {
        (void)lk_radial_draw_labels(c, r);
      } else {
        /* BASE doubles as the selected label's ink (label_colour), and on a
         * wedgeless ring BASE is the sector itself. Point BASE at TEXT for this
         * pass so the word is legible; restore immediately. */
        lk_tokens_bg_set(c, a->fg.r, a->fg.g, a->fg.b, 255);
        (void)lk_radial_draw_labels(c, r);
        lk_tokens_bg_set(c, a->bg.r, a->bg.g, a->bg.b, 255);
      }
    }
    if (carrier == CARRIER_NEEDLE)
      draw_needle(c, r, a);
  }
  if ((bands & LK_RADIAL_BAND_BEZEL) != 0u)
    lk_radial_draw(c, r, LK_RADIAL_BAND_BEZEL);
}

/* Smallest circular distance between two BAM16 angles. */
static int32_t bam_dist(int32_t a, int32_t b) {
  int32_t d = (a - b) % (int32_t)LK_TURN;
  if (d < 0)
    d += (int32_t)LK_TURN;
  return d > (int32_t)(LK_TURN / 2) ? (int32_t)LK_TURN - d : d;
}

/* Which sector's bisector is nearest the requested clock position? The sectors
 * are FIXED (lk_radial_angle: the grid does not rotate — INTERACTION.md §2), so
 * a ring of n items has a bisector on a clock position exactly when n divides
 * the circle into it: every n reaches 12 o'clock (item 0 sits on SLOT), only
 * multiples of 4 reach 3 o'clock exactly. The residual is returned, not hidden:
 * the row prints the achieved BAM and the error. */
static int index_for_clock(const lk_radial_t *r, int32_t target, int32_t *bam) {
  int best = 0, i;
  int32_t bestd = (int32_t)LK_TURN;
  const int n = lk_radial_count(r);
  for (i = 0; i < n; i++) {
    const int32_t b = lk_radial_bisector(r, i);
    const int32_t d = bam_dist(b, target);
    if (d < bestd) {
      bestd = d;
      best = i;
    }
  }
  *bam = lk_radial_bisector(r, best);
  return best;
}

static void write_montage_cell(uint8_t *montage, int cols, int col, int row,
                               const uint8_t *work) {
  int y;
  for (y = 0; y < LK_COLOR_H; y++) {
    const size_t dst = ((size_t)(row * LK_COLOR_H + y) * (size_t)(cols * LK_COLOR_W) +
                        (size_t)(col * LK_COLOR_W)) *
                       3u;
    memcpy(montage + dst, work + (size_t)y * LK_COLOR_STRIDE * 3u,
           (size_t)LK_COLOR_W * 3u);
  }
}

static int count_ink(const lk_core *c, int *ink, int *aperture_out) {
  int x, y, n = 0, out = 0;
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      const uint8_t *p =
          c->cc.work + ((size_t)y * LK_COLOR_STRIDE + (size_t)x) * 3u;
      const int dx = x - LK_RADIAL_CX;
      const int dy = y - LK_RADIAL_CY;
      if (p[0] == 0u && p[1] == 0u && p[2] == 0u)
        continue;
      n += 1;
      if (dx * dx + dy * dy > LK_RADIAL_APERTURE_R * LK_RADIAL_APERTURE_R)
        out += 1;
    }
  }
  *ink = n;
  *aperture_out = out;
  return n;
}

/* Pixels that differ between two composed frames, and the rows those pixels
 * occupy INSIDE THE ITEM BAND (r 46..104, the carrier's own band). The band
 * restriction is what makes the row count comparable to the memos' "dirty rows
 * for one wedge / one adjacent pair": the bezel's tick restyle lights rows all
 * round the ring on every detent, so an unrestricted row count is always the
 * whole ring and would say nothing about the carrier. */
static int count_changed(const uint8_t *a, const uint8_t *b, int *item_rows) {
  int x, y, n = 0, rows = 0;
  const int r_in2 = LK_RADIAL_RING_IN * LK_RADIAL_RING_IN;
  const int r_out2 = LK_RADIAL_RING_OUT * LK_RADIAL_RING_OUT;
  for (y = 0; y < LK_COLOR_H; y++) {
    const size_t o = (size_t)y * LK_COLOR_STRIDE * 3u;
    int hit = 0;
    for (x = 0; x < LK_COLOR_W; x++) {
      const int dx = x - LK_RADIAL_CX;
      const int dy = y - LK_RADIAL_CY;
      const int r2 = dx * dx + dy * dy;
      if (memcmp(a + o + (size_t)x * 3u, b + o + (size_t)x * 3u, 3u) != 0) {
        n += 1;
        if (r2 > r_in2 && r2 <= r_out2)
          hit = 1;
      }
    }
    rows += hit;
  }
  *item_rows = rows;
  return n;
}

/* ONE cell of the matrix: set the state up, measure, print one table row, write
 * one PPM, and drop the frame into the montage at (col,row).
 *
 * BACKGROUND PIXELS ARE BLACK, so "inked" is "not black" — the same predicate
 * the legacy frames use. */
static int sheet_cell(lk_core *c, const char *dir, int n, int bis, int label,
                      int carrier, int ai, int col, int row, int emit) {
  lk_radial_t r;
  const accent_t *a = &g_accents[ai];
  label_probe_t probe;
  int32_t bam = 0, err = 0;
  int idx, i, ink = 0, ap_out = 0;
  int dirty = 0, changed = 0, item_rows = 0, carrier_rows = 0;
  int sel_before;
  uint64_t h;
  char name[64], path[1100];
  const int chord = chord_at((LK_RADIAL_RING_IN + LK_RADIAL_RING_OUT) / 2, n);

  lk_radial_init(&r, n);
  lk_radial_labels(&r, g_labels, LK_RADIAL_ITEM_MAX);
  lk_radial_em(&r, LK_RADIAL_EM_DEFAULT);
  lk_radial_label_mode(&r, label >= 0 ? label : LK_RADIAL_LABEL_TANGENT);
  for (i = 0; i < 4096 && lk_radial_tick(&r) == 0; i++)
    ;
  idx = index_for_clock(&r, g_clock_bam[bis], &bam);
  (void)lk_radial_select(&r, idx);
  for (i = 0; i < 4096 && lk_radial_tick(&r) == 0; i++)
    ;
  sel_before = lk_radial_selection(&r);
  err = bam_dist(bam, g_clock_bam[bis]);

  /* (1) what the labels do on their own (widest, spill, where they land). The
   * "no words in the ring" position draws no ring label at all, so probing one
   * would report a fit for a word that is not in the frame. */
  memset(&probe, 0, sizeof(probe));
  probe.r2_min = -1;
  if (label >= 0)
    probe_labels(c, &r, &probe);

  /* (2) the composed frame at the selection under test. */
  c_dirty_reset(&c->cc);
  c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
  compose(c, &r, LK_RADIAL_BAND_ALL, label, carrier, a);
  memcpy(g_prev, c->cc.work, (size_t)LK_COLOR_STRIDE * LK_COLOR_H * 3u);

  /* (3) ONE DETENT's bus cost: ring + bezel repainted over the frame already on
   * the plane, which is exactly what a partial flush ships (test_radial's
   * gate_budget measures its turn the same way). The hub is not in the mask, by
   * contract. */
  (void)lk_radial_turn(&r, 1);
  for (i = 0; i < 4096 && lk_radial_tick(&r) == 0; i++)
    ;
  c_dirty_reset(&c->cc);
  compose(c, &r, LK_RADIAL_BAND_ITEM | LK_RADIAL_BAND_BEZEL, label, carrier, a);
  dirty = c_dirty_lines(&c->cc);

  /* (4) the PICTURE delta across that detent, both states composed on a CLEAN
   * plane. Composing the second state over the first would count the bezel's
   * 1-px accent outline at alpha 96 compositing over itself (~750 px) as
   * carrier cost; that is a property of repainting an alpha ring into a dirty
   * plane, not of the carrier, and the shipped frame path clears first
   * (src/draw.c:273-300), so it is not charged here. */
  c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
  compose(c, &r, LK_RADIAL_BAND_ALL, label, carrier, a);
  changed = count_changed(g_prev, c->cc.work, &item_rows);

  (void)lk_radial_turn(&r, -1);
  for (i = 0; i < 4096 && lk_radial_tick(&r) == 0; i++)
    ;
  if (lk_radial_selection(&r) != sel_before)
    return fail("a detent did not return to its own selection");

  /* (5) the carrier alone, on a clean plane: the memos' quantity. */
  c_clear(&c->cc, (lk_rgba){0u, 0u, 0u, 255u});
  c_dirty_reset(&c->cc);
  tokens_set(c, a);
  draw_carrier_only(c, &r, carrier, a);
  carrier_rows = c_dirty_lines(&c->cc);

  /* (6) put the composed frame back and measure it. */
  memcpy(c->cc.work, g_prev, (size_t)LK_COLOR_STRIDE * LK_COLOR_H * 3u);
  tokens_set(c, a);
  c_quantize_frame(&c->cc, 1);
  h = lk_frame_hash(c);
  count_ink(c, &ink, &ap_out);

  snprintf(name, sizeof(name), "a%d_n%d_b%d_l%s_c%s", ai, n, g_clock[bis],
           label_name(label), g_carrier_names[carrier]);
  if (emit != 0)
    printf("CELL %-26s n=%2d em=%2d bis=%2d bam=%5d err=%4d label=%-7s "
           "carrier=%-6s accent=%d hash=0x%016llx dirty=%3d changed=%5d "
           "item_rows=%3d carrier_rows=%2d widest=%2dpx chord=%3dpx "
           "fit=%3d%% spacing=%5d spill=%3d ink=%5d aperture_out=%d sel=%2d\n",
           name, n, LK_RADIAL_EM_DEFAULT, g_clock[bis], (int)bam, (int)err,
           label_name(label), g_carrier_names[carrier], ai,
           (unsigned long long)h, dirty, changed, item_rows, carrier_rows,
           probe.widest, chord, chord > 0 ? (probe.widest * 100) / chord : 0,
           lk_radial_spacing(&r), probe.spill, ink, ap_out,
           lk_radial_selection(&r));

  if (ap_out != 0)
    return fail("a carrier painted outside the 120 px aperture");

  write_montage_cell(g_matrix, MAT_COLS, col, row, c->cc.work);
  if (emit == 0)
    return 0;
  snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
  if (write_ppm(path, c->cc.work, LK_COLOR_W, LK_COLOR_H) != 0)
    return fail("cannot write a sheet frame");
  return 0;
}

/* Print the three triples and their ratios; return a bitmask of the ones that
 * pass BOTH tests (a mark needs 3:1, text needs 4.5:1 — and this ring uses the
 * BASE slot for the selected label and TEXT everywhere else, so all three pairs
 * below are real pairs, not hypothetical ones). */
static unsigned accent_report(void) {
  unsigned admitted = 0u;
  int i;
  printf("ACCENTS (RGB222 lattice only: 0/85/170/255; mark needs %d.%d:1, "
         "text needs %d.%d:1)\n",
         CONTRAST_MARK_MILLI / 1000, (CONTRAST_MARK_MILLI % 1000) / 100,
         CONTRAST_TEXT_MILLI / 1000, (CONTRAST_TEXT_MILLI % 1000) / 100);
  for (i = 0; i < N_ACCENTS; i++) {
    const accent_t *a = &g_accents[i];
    int ok_mark = 0, ok_t1 = 0, ok_t2 = 0;
    const long mark = contrast_milli(&a->ac, &a->bg, &ok_mark);
    const long text_base = contrast_milli(&a->fg, &a->bg, &ok_t1);
    const long text_sel = contrast_milli(&a->bg, &a->ac, &ok_t2);
    const int pass = ok_mark && ok_t1 && ok_t2 &&
                     mark >= CONTRAST_MARK_MILLI &&
                     text_base >= CONTRAST_TEXT_MILLI &&
                     text_sel >= CONTRAST_TEXT_MILLI;
    printf("ACCENT %d %-9s fg=%3d,%3d,%3d bg=%3d,%3d,%3d ac=%3d,%3d,%3d", i,
           a->name, a->fg.r, a->fg.g, a->fg.b, a->bg.r, a->bg.g, a->bg.b,
           a->ac.r, a->ac.g, a->ac.b);
    print_milli("mark(ac/bg)", mark, ok_mark);
    print_milli("text(fg/bg)", text_base, ok_t1);
    print_milli("text(bg/ac)", text_sel, ok_t2);
    printf(" verdict=%s why=\"%s\"\n", pass ? "ADMIT" : "REJECT", a->why);
    if (!pass)
      printf("ACCENT %d %-9s REJECTED: %s%s%s\n", i, a->name,
             ok_mark && mark < CONTRAST_MARK_MILLI ? "mark under 3:1; " : "",
             ok_t1 && text_base < CONTRAST_TEXT_MILLI
                 ? "ring text under 4.5:1; "
                 : "",
             ok_t2 && text_sel < CONTRAST_TEXT_MILLI
                 ? "selected label (bg on accent) under 4.5:1"
                 : (!ok_mark || !ok_t1 || !ok_t2 ? "an off-lattice channel" : ""));
    if (pass)
      admitted |= 1u << i;
  }
  return admitted;
}

static int sheet_run(lk_core *c, const char *dir, int accent_only) {
  static const int ns[] = {3, 8, 12, 16};
  unsigned admitted;
  int ai, ni, li, bi, ci;
  /* --accent N is a RESTRICTION, not a skip: when a triple is named the loop
   * must run over exactly that one. (It used to start at N+1 and end at N, so
   * a named accent produced no matrix at all and still exited 0 — a documented
   * flag that was a silent no-op.) */
  const int first = accent_only >= 0 ? accent_only : 0;
  const int last = accent_only >= 0 ? accent_only : N_ACCENTS - 1;

  if (mkdir(dir, 0777) != 0 && errno != EEXIST)
    return fail("cannot create the sheet directory");

  admitted = accent_report();
  if (admitted == 0u)
    return fail("no accent triple survived the contrast test");
  if (accent_only >= 0 && (admitted & (1u << accent_only)) == 0u)
    return fail("--accent named a triple that did not survive the contrast "
                "test; nothing was written for it");

  printf("MATRIX n={3,8,12,16} x bis={12,3,6,9} x label={none,tangent,radial} "
         "x carrier={wedge,needle,tick}, dir=%s\n", dir);
  printf("COLUMNS dirty=c_dirty_lines() over one detent's ITEM|BEZEL redraw "
         "(the bus cost, and it is the whole ring's row span whatever the "
         "carrier: that IS the finding), changed=pixels that differ across "
         "it, item_rows=rows those pixels occupy inside the item band (the "
         "memo's 'one sector / one adjacent pair'), carrier_rows=rows the "
         "carrier ALONE occupies (the memo's per-carrier figure), "
         "fit=widest*100/chord\n");

  for (ai = first; ai <= last; ai++) {
    if ((admitted & (1u << ai)) == 0u) {
      printf("SKIP accent %d %s (rejected above)\n", ai, g_accents[ai].name);
      continue;
    }
    for (ni = 0; ni < 4; ni++) {
      for (li = 0; li < 3; li++) {
        char path[1100];
        memset(g_matrix, 0, sizeof(g_matrix));
        for (bi = 0; bi < MAT_COLS; bi++) {
          for (ci = 0; ci < MAT_ROWS; ci++)
            if (sheet_cell(c, dir, ns[ni], bi, g_label_modes[li], ci, ai, bi,
                           ci, 1) != 0)
              return 1;
        }
        snprintf(path, sizeof(path), "%s/sheet_a%d_n%d_l%s.ppm", dir, ai,
                 ns[ni], label_name(g_label_modes[li]));
        if (write_ppm(path, g_matrix, MAT_COLS * LK_COLOR_W,
                      MAT_ROWS * LK_COLOR_H) != 0)
          return fail("cannot write a contact sheet");
        printf("SHEET %s %dx%d hash=0x%016llx  (cols bis=12/3/6/9, rows "
               "carrier=wedge/needle/tick)\n",
               path, MAT_COLS * LK_COLOR_W, MAT_ROWS * LK_COLOR_H,
               (unsigned long long)fnv1a(
                   g_matrix,
                   (size_t)MAT_COLS * LK_COLOR_W * MAT_ROWS * LK_COLOR_H * 3u));
      }
    }
  }

  /* THE DECIDING ARTEFACT: no words in the ring at n = 3/8/12/16, the shipped
   * bezel tick carrying the selection, one row, 1:1 (960x240). It is composed
   * from cells the matrix already wrote, so it prints no CELL rows of its own. */
  {
    char path[1100];
    int strip_ai = accent_only;
    if (strip_ai < 0)
      for (strip_ai = 0; (admitted & (1u << strip_ai)) == 0u; strip_ai++)
        ;
    memset(g_matrix, 0, sizeof(g_matrix));
    for (ni = 0; ni < 4; ni++)
      if (sheet_cell(c, dir, ns[ni], 0, LABEL_NONE, CARRIER_TICK, strip_ai, ni,
                     0, 0) != 0)
        return 1;
    snprintf(path, sizeof(path), "%s/nolabel_1to1.ppm", dir);
    if (write_ppm(path, g_matrix, 4 * LK_COLOR_W, LK_COLOR_H) != 0)
      return fail("cannot write the no-label strip");
    printf("SHEET %s %dx%d hash=0x%016llx  (n=3,8,12,16, label=none, "
           "carrier=tick, accent=%d)\n",
           path, 4 * LK_COLOR_W, LK_COLOR_H,
           (unsigned long long)fnv1a(
               g_matrix, (size_t)4 * LK_COLOR_W * LK_COLOR_H * 3u),
           strip_ai);
  }
  return 0;
}

int main(int argc, char **argv) {
  const char *metrics = 0, *atlas = 0, *out = 0, *sheet = 0;
  int accent_only = -1;
  lk_core *c;
  long atlas_len = 0;
  int aw, ah, i;
  static const frame_t frames[] = {
      /* the counts the contract asks to see */
      {"n3_em12", 3, 12, LK_RADIAL_LABEL_TANGENT, -1, 0, 0, LK_RADIAL_BAND_ALL},
      {"n6_em12", 6, 12, LK_RADIAL_LABEL_TANGENT, -1, 0, 0, LK_RADIAL_BAND_ALL},
      {"n8_em12", 8, 12, LK_RADIAL_LABEL_TANGENT, -1, 0, 0, LK_RADIAL_BAND_ALL},
      {"n12_em12", 12, 12, LK_RADIAL_LABEL_TANGENT, -1, 0, 0, LK_RADIAL_BAND_ALL},
      {"n16_em12", 16, 12, LK_RADIAL_LABEL_TANGENT, -1, 0, 0, LK_RADIAL_BAND_ALL},
      /* the same counts at a larger em: where does it stop fitting? */
      {"n6_em16", 6, 16, LK_RADIAL_LABEL_TANGENT, -1, 0, 0, LK_RADIAL_BAND_ALL},
      {"n8_em16", 8, 16, LK_RADIAL_LABEL_TANGENT, -1, 0, 0, LK_RADIAL_BAND_ALL},
      {"n12_em16", 12, 16, LK_RADIAL_LABEL_TANGENT, -1, 0, 0, LK_RADIAL_BAND_ALL},
      {"n16_em10", 16, 10, LK_RADIAL_LABEL_TANGENT, -1, 0, 0, LK_RADIAL_BAND_ALL},
      {"n8_em12_radial", 8, 12, LK_RADIAL_LABEL_RADIAL, -1, 0, 0, LK_RADIAL_BAND_ALL},
      /* a ROTATED ring: one detent, three damp ticks, so the grid is caught
       * between two parks and the labels are mid-turn */
      {"n8_rotated", 8, 12, LK_RADIAL_LABEL_TANGENT, -1, 1, 3, LK_RADIAL_BAND_ALL},
      {"n8_index", 8, 12, LK_RADIAL_LABEL_TANGENT, 4, 0, 0, LK_RADIAL_BAND_ALL},
      {"n12_index", 12, 12, LK_RADIAL_LABEL_TANGENT, 11, 0, 0, LK_RADIAL_BAND_ALL},
      /* selection styling: a different item selected */
      {"n12_sel3", 12, 12, LK_RADIAL_LABEL_TANGENT, -1, 3, 0, LK_RADIAL_BAND_ALL},
      {"n3_em16", 3, 16, LK_RADIAL_LABEL_TANGENT, -1, 0, 0, LK_RADIAL_BAND_ALL},
  };
  const int nframes = (int)(sizeof(frames) / sizeof(frames[0]));

  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--metrics") == 0 && i + 1 < argc)
      metrics = argv[++i];
    else if (strcmp(argv[i], "--atlas") == 0 && i + 1 < argc)
      atlas = argv[++i];
    else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
      out = argv[++i];
    else if (strcmp(argv[i], "--sheet") == 0)
      sheet = SHEET_DIR_DEFAULT;
    else if (strcmp(argv[i], "--sheet-dir") == 0 && i + 1 < argc)
      sheet = argv[++i];
    else if (strcmp(argv[i], "--accent") == 0 && i + 1 < argc)
      accent_only = (int)strtol(argv[++i], 0, 10);
    else {
      printf("usage: radialpreview --metrics H --atlas P [--out PREFIX]\n"
             "                     [--sheet [--sheet-dir DIR]] [--accent N]\n"
             "  --metrics  a generated sepia_metrics.h\n"
             "  --atlas    atlas.rgb (w*h*3 bytes, RGB, row-major, top-down)\n"
             "  --out      path PREFIX: writes PREFIX-sheet.ppm and one\n"
             "             PREFIX-<frame>.ppm per frame\n"
             "  --sheet    ALSO write the comparison matrix (default dir\n"
             "             " SHEET_DIR_DEFAULT "): one PPM per cell, one\n"
             "             contact sheet per (accent, n, label), and\n"
             "             nolabel_1to1.ppm. Additive: the frames above are\n"
             "             unchanged when --out is also given.\n"
             "  --sheet-dir DIR  write the sheet to DIR instead\n"
             "  --accent N restrict the sheet to accent triple N\n");
      return 2;
    }
  }
  /* --out stays required for the legacy frame set; --sheet alone is enough for
   * a sheet-only run, and neither flag changes the other's output. */
  if (metrics == 0 || atlas == 0 || (out == 0 && sheet == 0))
    return fail("--metrics and --atlas are required, plus --out or --sheet");

  if (parse_metrics(metrics) <= 0)
    return fail("cannot parse the metrics header");

  g_rgb = read_file(atlas, &atlas_len);
  if (g_rgb == 0)
    return fail("cannot read the atlas");
  /* The artefact's plane is square (one bake); the size is the file's area
   * under that assumption, and it must at least cover the face's bake. */
  aw = ah = 0;
  {
    long side = 1;
    while (side * side * 3 < atlas_len)
      side += 1;
    if (side * side * 3 == atlas_len) {
      aw = ah = (int)side;
    }
  }
  if (aw == 0)
    return fail("atlas is not a square RGB plane");

  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  if (c == 0)
    return fail("core init");
  lk_text_bind_metrics(c, &g_font);
  if (lk_text_bind_atlas(c, g_rgb, aw, ah) == 0)
    return fail("the atlas is refused by the sampler (extent vs bake_px)");
  printf("face: %d glyphs, %d kerns, upm %d, bake %d, atlas %dx%d\n",
         (int)g_font.glyph_count, (int)g_font.kern_count, (int)g_font.upm,
         (int)g_font.bake_px, aw, ah);

  for (i = 0; i < nframes && out != 0; i++) {
    char path[1024];
    draw_frame(c, &frames[i]);
    snprintf(path, sizeof(path), "%s-%s.ppm", out, frames[i].name);
    if (write_ppm(path, c->cc.work, LK_COLOR_W, LK_COLOR_H) != 0)
      return fail("cannot write a frame");
    printf("  wrote %s\n", path);
  }
  if (out != 0) {
    char path[1024];
    snprintf(path, sizeof(path), "%s-sheet.ppm", out);
    if (write_ppm(path, g_sheet, SHEET_COLS * LK_COLOR_W,
                  SHEET_ROWS * LK_COLOR_H) != 0)
      return fail("cannot write the sheet");
    printf("sheet: %s (%dx%d)\n", path, SHEET_COLS * LK_COLOR_W,
           SHEET_ROWS * LK_COLOR_H);
    printf("sheet hash 0x%016llx\n",
           (unsigned long long)fnv1a(g_sheet, sizeof(g_sheet)));
  }
  if (sheet != 0 && sheet_run(c, sheet, accent_only) != 0) {
    free(g_rgb);
    return 1;
  }
  free(g_rgb);
  return 0;
}
