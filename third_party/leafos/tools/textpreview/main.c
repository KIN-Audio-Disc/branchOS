/* main.c — textpreview: look at the MSDF sampler with your own eyes.
 *
 * Host-only (tools/README.md rule 1: never linked into firmware; libc is fine
 * here). It reads the REAL artefact — a generated `sepia_metrics.h` and the
 * `atlas.rgb` plane next to it — binds both, draws one line through
 * `lk_text_draw`, and writes the 240x240 working plane as a P6 PPM so a human
 * (or a viewer) can see whether the thing is upright, kerned, rotated,
 * clipped, blurry or wrong. No PNG library, no image dependency: PPM is
 * header + raw bytes, the same reasoning that made atlas.rgb the sampler's
 * input.
 *
 * It parses the generated header rather than being compiled with it, so a
 * re-bake needs no rebuild. The row format is the artefact's (FONT_ARTEFACT
 * §2.1) — this tool is the second reader of that format, which is a feature:
 * a format change has to be understood twice.
 *
 *   textpreview --metrics out/book/sepia_metrics.h --atlas out/book/atlas.rgb \
 *               --text "NOW PLAYING" --x 20 --y 130 --em 24 --angle 0 \
 *               --color 0 --out /tmp/book.ppm
 *
 * Prints: the run count, the runs DRAWN, a per-run line (pen, glyph, cell,
 * em, angle, palette slot) and the FNV-1a of the frame plane — the same hash
 * form the gates print, so a picture and a number can be compared.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "leafos_core.h"

#define MAX_GLYPHS 4096
#define MAX_KERNS 65536

static uint8_t g_arena[LK_CORE_ARENA_BYTES];
static sepia_glyph_t g_glyphs[MAX_GLYPHS];
static sepia_kern_t g_kerns[MAX_KERNS];
static sepia_font_t g_font;
static uint8_t *g_rgb;

static int fail(const char *what) {
  fprintf(stderr, "textpreview: %s\n", what);
  return 1;
}

/* One comma-separated token out of a `{ ... }` row, whitespace-trimmed. */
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

/* Parse a generated header: the glyph rows, the kern rows and the face block.
 * Returns the number of rows parsed, or -1 on a shape it does not recognise. */
static int parse_metrics(const char *path) {
  FILE *f = fopen(path, "rb");
  static char text[1 << 20];
  size_t n;
  char *line;
  char *save_line = 0;
  int nglyph = 0;
  int nkern = 0;
  int in_face = 0;
  int face[11];
  int nface = 0;
  if (f == 0)
    return -1;
  n = fread(text, 1, sizeof(text) - 1, f);
  fclose(f);
  text[n] = '\0';
  /* strtok_r, not strtok: the face-block loop tokenises a SECOND buffer while
   * this loop is walking the file, and one global state would end the walk. */
  for (line = strtok_r(text, "\n", &save_line); line != 0;
       line = strtok_r(0, "\n", &save_line)) {
    const char *p = line;
    char tok[16][24];
    int nt = 0;
    if (in_face) {
      /* Between `const sepia_font_t sepia_font_x = {` and its `};`: the
       * numbers in order, with pointer members (they name an array) and
       * comments stripped. The reserved tail is a braced triple of zeros. */
      char buf[96];
      const char *q = strstr(line, "/*");
      size_t len = q != 0 ? (size_t)(q - line) : strlen(line);
      size_t k = 0;
      size_t i;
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
        char *save_tok = 0;
        for (t = strtok_r(buf, "{},;", &save_tok); t != 0;
             t = strtok_r(0, "{},;", &save_tok)) {
          if (nface < 11 && (t[0] == '-' || (t[0] >= '0' && t[0] <= '9')))
            face[nface++] = (int)strtol(t, 0, 10);
        }
      }
      continue;
    }
    if (strstr(line, "const sepia_font_t sepia_font_") != 0 &&
        strstr(line, "= {") != 0) {
      in_face = 1;
      continue;
    }
    if (strncmp(line, "  { 0x", 6) == 0) {
      p = line + 3; /* past the row's opening brace */
      while (nt < 16 && next_token(&p, tok[nt], sizeof(tok[nt])))
        nt += 1;
      if (nt == 11) { /* codepoint, 8 numbers, flags, reserved */
        if (nglyph < MAX_GLYPHS) {
          g_glyphs[nglyph].codepoint = (uint16_t)tok_num(tok[0]);
          g_glyphs[nglyph].adv_fu = (int16_t)tok_num(tok[1]);
          g_glyphs[nglyph].bear_x_fu = (int16_t)tok_num(tok[2]);
          g_glyphs[nglyph].bear_y_fu = (int16_t)tok_num(tok[3]);
          g_glyphs[nglyph].atlas_x = (uint8_t)tok_num(tok[4]);
          g_glyphs[nglyph].atlas_y = (uint8_t)tok_num(tok[5]);
          g_glyphs[nglyph].w_px = (uint8_t)tok_num(tok[6]);
          g_glyphs[nglyph].h_px = (uint8_t)tok_num(tok[7]);
          g_glyphs[nglyph].atlas_index = (uint16_t)tok_num(tok[8]);
          g_glyphs[nglyph].flags = (uint8_t)tok_num(tok[9]);
          g_glyphs[nglyph].reserved = (uint8_t)tok_num(tok[10]);
          nglyph += 1;
        }
      } else if (nt == 3) { /* left, right, delta */
        if (nkern < MAX_KERNS) {
          g_kerns[nkern].left_cp = (uint16_t)tok_num(tok[0]);
          g_kerns[nkern].right_cp = (uint16_t)tok_num(tok[1]);
          g_kerns[nkern].kern_fu = (int16_t)tok_num(tok[2]);
          nkern += 1;
        }
      }
      continue;
    }
  }
  if (nglyph <= 0 || nface != 11)
    return -1;
  g_font.glyphs = g_glyphs;
  g_font.kerns = nkern > 0 ? g_kerns : 0;
  g_font.glyph_count = (uint32_t)nglyph;
  g_font.kern_count = (uint32_t)nkern;
  /* The face block order: glyph_count, kern_count, upm, asc, desc, linegap,
   * pxrange_q8, bake_px, reserved[3]. */
  g_font.upm = face[2];
  g_font.ascender_fu = face[3];
  g_font.descender_fu = face[4];
  g_font.linegap_fu = face[5];
  g_font.pxrange_q8 = face[6];
  g_font.bake_px = (uint8_t)face[7];
  g_font.reserved[0] = 0;
  g_font.reserved[1] = 0;
  g_font.reserved[2] = 0;
  return nglyph;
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

/* ── per-draw statistics (the "is it the same weight?" numbers) ───────────
 *
 * The plane is cleared to zero before every draw and the palette slot is the
 * foreground at alpha 255, so a working byte IS the coverage (source-over of
 * cov on a zero destination rounds back to cov): ink = cov > 0, edge =
 * 0 < cov < 255, mass = sum of cov. `weight` scales mass by the em square, so
 * the number is comparable ACROSS sizes — a stem keeps the same share of its
 * em whatever the em is, which is exactly the property a thinner-looking size
 * breaks. */
typedef struct {
  long ink_px;
  long edge_px;
  long mass;
  long weight;   /* mass * 1000 / em^2, per mille of a full em square */
  long mean_x10; /* mean coverage over ink pixels x 10 */
  long bbox_x0, bbox_y0, bbox_x1, bbox_y1;
  long changed;
} preview_stats_t;

static void clear_plane(lk_core *c) {
  memset(c->work, 0, (size_t)LK_COLOR_WORK_BYTES);
  c_dirty_reset(&c->cc);
}

static void measure_plane(const lk_core *c, int em, preview_stats_t *st) {
  int x, y;
  int any = 0;
  memset(st, 0, sizeof(*st));
  for (y = 0; y < LK_COLOR_H; y++) {
    for (x = 0; x < LK_COLOR_W; x++) {
      const uint8_t *p =
          c->work + ((size_t)y * LK_COLOR_W + (size_t)x) * 3u;
      int cov = (int)p[0];
      if (cov == 0)
        continue;
      if (!any) {
        st->bbox_x0 = st->bbox_x1 = x;
        st->bbox_y0 = st->bbox_y1 = y;
        any = 1;
      } else {
        if (x < st->bbox_x0)
          st->bbox_x0 = x;
        if (x > st->bbox_x1)
          st->bbox_x1 = x;
        if (y < st->bbox_y0)
          st->bbox_y0 = y;
        if (y > st->bbox_y1)
          st->bbox_y1 = y;
      }
      st->ink_px += 1;
      st->mass += cov;
      if (cov < 255)
        st->edge_px += 1;
    }
  }
  if (em > 0) {
    int64_t sq = (int64_t)em * (int64_t)em;
    st->weight = (long)(((int64_t)st->mass * 1000) / sq);
  }
  if (st->ink_px > 0)
    st->mean_x10 = (st->mass * 10) / st->ink_px;
}

typedef struct {
  const char *text;
  int x, y, em, angle, color;
  int tracking_q8, word_q8, align, flags;
  int band_top, band_h;
} preview_row_t;

/* Draw one row. `clear` zeroes the working plane first: the sheet and the
 * measurement table want a black page (so a byte IS a coverage), while the
 * single-line report deliberately draws onto lk_init's backdrop wash — that is
 * the frame the committed anchor hash was taken on. Returns the runs DRAWN. */
static int draw_row(lk_core *c, const preview_row_t *row, lk_text_style_t *st,
                    preview_stats_t *stats, int clear) {
  int drawn;
  st->tracking_q8 = (int16_t)row->tracking_q8;
  st->word_q8 = (int16_t)row->word_q8;
  st->align = (uint8_t)row->align;
  st->flags = (uint8_t)row->flags;
  if (clear)
    clear_plane(c);
  drawn = lk_text_draw_styled(c, row->x, row->y, row->text,
                              (int)strlen(row->text), row->em,
                              (uint16_t)(row->angle & 0xFFFF),
                              (uint8_t)row->color, st);
  if (stats != 0)
    measure_plane(c, row->em, stats);
  return drawn;
}

static void usage(void) {
  printf("usage: textpreview --metrics H --atlas P [--text S] [--x N] [--y N]\n"
         "                   [--em N] [--angle N] [--color N] [--out F.ppm]\n"
         "                   [--tracking Q8] [--word Q8] [--align 0|1|2]\n"
         "                   [--flags N] [--measure] [--sheet F.ppm]\n"
         "  --metrics  a generated sepia_metrics.h (the full table or a demo)\n"
         "  --atlas    atlas.rgb: w*h*3 bytes, 8-bit RGB, row-major, top-down\n"
         "  --atlas-w/--atlas-h override the extent (default: the bake is "
         "square,\n             so the plane's size is inferred from the file)\n"
         "  --tracking letter-spacing in 1/256 em (64 = a quarter em)\n"
         "  --word     extra advance for U+0020 only, 1/256 em\n"
         "  --align    0 left, 1 centre (x is the centre), 2 right (x is the "
         "edge)\n"
         "  --flags    bit0 trim the first glyph's left bearing, bit1 disable\n"
         "             optical weight compensation\n"
         "  --measure  per-em table: ink, mass, weight, edge population, with\n"
         "             the optical bias ON and OFF (the weight comparison)\n"
         "  --sheet    write the comparison sheet: em 16/24/32/48/64 rows, a\n"
         "             tracking series, centred and right-aligned rows and two\n"
         "             45-degree rows with and without tracking (P6 PPM)\n");
}

/* ── --measure: the optical-weight table ─────────────────────────────────
 *
 * The same string at em 16/24/32/48, drawn twice: with the size-dependent
 * bias (the default) and with LK_TEXT_STYLE_NO_OPTICAL. `weight` is the
 * size-invariant one to read: ink mass per em square. Before the bias, weight
 * falls off below the bake size; after it, the small sizes carry the same
 * weight as the bake size. */
static void run_measure(lk_core *c, const char *text, int x, int y, int color) {
  static const int k_em[] = {16, 24, 32, 48};
  size_t k;
  printf("MEASURE text=\"%s\" upm=%d bake=%d K_q8=%d max_q8=%d\n", text,
         (int)g_font.upm, (int)g_font.bake_px, (int)LK_TEXT_OPTICAL_K_Q8,
         (int)LK_TEXT_OPTICAL_MAX_Q8);
  printf("MEASURE %-4s %-9s %6s %6s %7s %6s %6s %6s\n", "em", "bias", "ink",
         "edge", "edge%", "mass", "weight", "mean");
  for (k = 0; k < sizeof(k_em) / sizeof(k_em[0]); k++) {
    int pass;
    for (pass = 0; pass < 2; pass++) {
      preview_row_t row;
      lk_text_style_t st;
      preview_stats_t stats;
      row.text = text;
      row.x = x;
      row.y = y;
      row.em = k_em[k];
      row.angle = 0;
      row.color = color;
      row.tracking_q8 = 0;
      row.word_q8 = 0;
      row.align = 0;
      row.flags = pass == 1 ? LK_TEXT_STYLE_NO_OPTICAL : 0;
      row.band_top = 0;
      row.band_h = 0;
      draw_row(c, &row, &st, &stats, 1);
      printf("MEASURE %-4d %-9s %6ld %6ld %6ld %6ld %7ld %6ld\n", k_em[k],
             pass == 0 ? "on" : "off", stats.ink_px, stats.edge_px,
             stats.ink_px > 0 ? (stats.edge_px * 100) / stats.ink_px : 0L,
             stats.mass, stats.weight, stats.mean_x10);
    }
  }
}

/* ── --sheet: the comparison sheet ───────────────────────────────────────
 *
 * One command, one file. Rows are drawn one at a time on a zeroed 240x240
 * plane and a horizontal BAND of each is copied into a tall PPM, so the sheet
 * needs no compositor, no image library and no second renderer: it is the same
 * working plane the firmware draws into, cropped. A one-pixel grey line
 * separates rows (written into the sheet buffer, never into the plane).
 *
 * Rows: em 16/24/32/48/64 of one string (does weight hold?), the tracking
 * series 0 / +64 / +128 q8 at em 32 (is the spacing even?), centred and
 * right-aligned rows, and the same 45-degree line with and without tracking
 * (does it stop colliding?). */
static int emit_sheet(lk_core *c, const char *out_path, const char *text,
                      int color) {
  static preview_row_t rows[12];
  int nrows = 0;
  int sheet_w = LK_COLOR_W;
  int sheet_h = 0;
  uint8_t *sheet;
  int y_off = 0;
  int i;
  uint64_t rows_hash = 14695981039346656037ull;

  /* em rows: one string, five sizes, baseline at 168 so a 64 px em's
   * ascender and descender both stay inside the 96-row band. */
  {
    static const int k_em[] = {16, 24, 32, 48, 64};
    int k;
    for (k = 0; k < 5; k++) {
      preview_row_t r;
      memset(&r, 0, sizeof(r));
      r.text = text;
      r.x = 8;
      r.y = 168;
      r.em = k_em[k];
      r.color = color;
      r.band_top = 96;
      r.band_h = 96;
      rows[nrows++] = r;
    }
  }
  /* tracking series at em 32: 0, +64 (a quarter em = 8 px), +128 (half em). */
  {
    static const int k_track[] = {0, 64, 128};
    int k;
    for (k = 0; k < 3; k++) {
      preview_row_t r;
      memset(&r, 0, sizeof(r));
      r.text = "WAVE";
      r.x = 8;
      r.y = 168;
      r.em = 32;
      r.color = color;
      r.tracking_q8 = k_track[k];
      r.band_top = 96;
      r.band_h = 96;
      rows[nrows++] = r;
    }
  }
  /* alignment: the origin is the centre / the right edge of the line. */
  {
    preview_row_t r;
    memset(&r, 0, sizeof(r));
    r.text = "centred";
    r.x = 120;
    r.y = 168;
    r.em = 32;
    r.color = color;
    r.align = 1;
    r.band_top = 96;
    r.band_h = 96;
    rows[nrows++] = r;
    memset(&r, 0, sizeof(r));
    r.text = "right";
    r.x = 232;
    r.y = 168;
    r.em = 32;
    r.color = color;
    r.align = 2;
    r.band_top = 96;
    r.band_h = 96;
    rows[nrows++] = r;
  }
  /* the 45-degree line, without and with tracking. angle 57344 is -45 degrees
   * in the core's y-down frame, i.e. up and to the right from a low baseline —
   * the direction that fits the plane. */
  {
    int k;
    for (k = 0; k < 2; k++) {
      preview_row_t r;
      memset(&r, 0, sizeof(r));
      r.text = "KIN";
      r.x = 40;
      r.y = 210;
      r.em = 40;
      r.angle = 57344;
      r.color = color;
      r.tracking_q8 = k == 0 ? 0 : 96;
      r.band_top = 64;
      r.band_h = 176;
      rows[nrows++] = r;
    }
  }

  for (i = 0; i < nrows; i++)
    sheet_h += rows[i].band_h;
  sheet = (uint8_t *)malloc((size_t)sheet_w * (size_t)sheet_h * 3u);
  if (sheet == 0)
    return fail("out of memory for the sheet");
  memset(sheet, 0, (size_t)sheet_w * (size_t)sheet_h * 3u);

  for (i = 0; i < nrows; i++) {
    const preview_row_t *r = &rows[i];
    lk_text_style_t st;
    preview_stats_t stats;
    int drawn = draw_row(c, r, &st, &stats, 1);
    size_t band_bytes = (size_t)sheet_w * (size_t)r->band_h * 3u;
    size_t dst = (size_t)y_off * (size_t)sheet_w * 3u;
    uint64_t h;
    memcpy(sheet + dst,
           c->work + ((size_t)r->band_top * (size_t)LK_COLOR_W) * 3u,
           band_bytes);
    h = fnv1a(sheet + dst, band_bytes);
    rows_hash = (rows_hash ^ h) * 1099511628211ull;
    printf("SHEETROW i=%02d text=\"%s\" em=%d angle=%d track=%d word=%d "
           "align=%d flags=%d basel=(%d,%d) band=%d..%d laid=%d drawn=%d "
           "ink=%ld edge=%ld mass=%ld weight=%ld hash=0x%016llx\n",
           i, r->text, r->em, r->angle, r->tracking_q8, r->word_q8,
           r->align, r->flags, r->x, r->y, r->band_top,
           r->band_top + r->band_h - 1, lk_text_run_count(c), drawn,
           stats.ink_px, stats.edge_px, stats.mass, stats.weight,
           (unsigned long long)h);
    /* the separator: one row of a mid grey, in the SHEET only */
    {
      int x;
      uint8_t *p = sheet + dst;
      for (x = 0; x < sheet_w; x++) {
        p[((size_t)(r->band_h - 1) * (size_t)sheet_w + (size_t)x) * 3u + 0] = 40u;
        p[((size_t)(r->band_h - 1) * (size_t)sheet_w + (size_t)x) * 3u + 1] = 40u;
        p[((size_t)(r->band_h - 1) * (size_t)sheet_w + (size_t)x) * 3u + 2] = 40u;
      }
    }
    y_off += r->band_h;
  }
  if (write_ppm(out_path, sheet, sheet_w, sheet_h) != 0) {
    free(sheet);
    return fail("could not write the sheet PPM");
  }
  free(sheet);
  printf("SHEET rows=%d size=%dx%d hash=0x%016llx path=%s\n", nrows, sheet_w,
         sheet_h, (unsigned long long)rows_hash, out_path);
  return 0;
}

int main(int argc, char **argv) {
  const char *metrics_path = 0;
  const char *atlas_path = 0;
  const char *text = "LEAFOS";
  const char *out_path = 0;
  const char *sheet_path = 0;
  int x = 20;
  int y = 120;
  int em = 32;
  int angle = 0;
  int color = 0;
  int tracking = 0;
  int word = 0;
  int align = 0;
  int flags = 0;
  int do_measure = 0;
  int aw = 0;
  int ah = 0;
  int nglyph;
  lk_core *c;
  const lk_glyph_run_t *runs;
  int drawn;
  int i;

  for (i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--metrics") == 0 && i + 1 < argc)
      metrics_path = argv[++i];
    else if (strcmp(argv[i], "--atlas") == 0 && i + 1 < argc)
      atlas_path = argv[++i];
    else if (strcmp(argv[i], "--text") == 0 && i + 1 < argc)
      text = argv[++i];
    else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc)
      out_path = argv[++i];
    else if (strcmp(argv[i], "--sheet") == 0 && i + 1 < argc)
      sheet_path = argv[++i];
    else if (strcmp(argv[i], "--measure") == 0)
      do_measure = 1;
    else if (strcmp(argv[i], "--x") == 0 && i + 1 < argc)
      x = atoi(argv[++i]);
    else if (strcmp(argv[i], "--y") == 0 && i + 1 < argc)
      y = atoi(argv[++i]);
    else if (strcmp(argv[i], "--em") == 0 && i + 1 < argc)
      em = atoi(argv[++i]);
    else if (strcmp(argv[i], "--angle") == 0 && i + 1 < argc)
      angle = atoi(argv[++i]);
    else if (strcmp(argv[i], "--color") == 0 && i + 1 < argc)
      color = atoi(argv[++i]);
    else if (strcmp(argv[i], "--tracking") == 0 && i + 1 < argc)
      tracking = atoi(argv[++i]);
    else if (strcmp(argv[i], "--word") == 0 && i + 1 < argc)
      word = atoi(argv[++i]);
    else if (strcmp(argv[i], "--align") == 0 && i + 1 < argc)
      align = atoi(argv[++i]);
    else if (strcmp(argv[i], "--flags") == 0 && i + 1 < argc)
      flags = atoi(argv[++i]);
    else if (strcmp(argv[i], "--atlas-w") == 0 && i + 1 < argc)
      aw = atoi(argv[++i]);
    else if (strcmp(argv[i], "--atlas-h") == 0 && i + 1 < argc)
      ah = atoi(argv[++i]);
    else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
      usage();
      return 0;
    } else {
      fprintf(stderr, "textpreview: unknown argument %s\n", argv[i]);
      usage();
      return 2;
    }
  }
  if (metrics_path == 0 || atlas_path == 0) {
    usage();
    return 2;
  }
  nglyph = parse_metrics(metrics_path);
  if (nglyph < 0)
    return fail("could not parse the metrics header (glyph rows + face block)");

  /* The atlas plane: read the file, infer a square extent unless told. */
  {
    FILE *f = fopen(atlas_path, "rb");
    long bytes;
    if (f == 0)
      return fail("could not open the atlas");
    fseek(f, 0, SEEK_END);
    bytes = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (bytes <= 0)
      return fail("the atlas is empty");
    g_rgb = (uint8_t *)malloc((size_t)bytes);
    if (g_rgb == 0)
      return fail("out of memory for the atlas");
    if (fread(g_rgb, 1, (size_t)bytes, f) != (size_t)bytes) {
      fclose(f);
      return fail("short read on the atlas");
    }
    fclose(f);
    if (aw <= 0 || ah <= 0) {
      long px = bytes / 3;
      long side = 1;
      while (side * side < px)
        side += 1;
      if (side * side != px)
        return fail("the atlas is not square: pass --atlas-w / --atlas-h");
      aw = (int)side;
      ah = (int)side;
    }
    if ((long)aw * (long)ah * 3 != bytes)
      return fail("the atlas extent does not match the file size");
  }

  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  if (c == 0)
    return fail("lk_init refused the arena");
  lk_text_bind_metrics(c, &g_font);
  if (lk_text_bind_atlas(c, g_rgb, aw, ah) == 0)
    return fail("lk_text_bind_atlas refused the plane (extent vs. bake_px/cells)");

  printf("textpreview: %s\t\"%s\" len=%d x=%d y=%d em=%d angle=%d color=%d "
         "tracking=%d word=%d align=%d flags=%d\n",
         metrics_path, text, (int)strlen(text), x, y, em, angle, color,
         tracking, word, align, flags);
  printf("  face       upm=%d bake_px=%d pxrange=%d/256 nglyph=%u nkern=%u\n",
         (int)g_font.upm, (int)g_font.bake_px, (int)g_font.pxrange_q8,
         (unsigned)g_font.glyph_count, (unsigned)g_font.kern_count);
  printf("  atlas      %dx%d (%ld bytes)\n", aw, ah, (long)aw * (long)ah * 3);
  printf("  optical    K_q8=%d max_q8=%d (bias applies below bake_px)\n",
         (int)LK_TEXT_OPTICAL_K_Q8, (int)LK_TEXT_OPTICAL_MAX_Q8);

  {
    preview_row_t row;
    lk_text_style_t st;
    preview_stats_t stats;
    memset(&row, 0, sizeof(row));
    row.text = text;
    row.x = x;
    row.y = y;
    row.em = em;
    row.angle = angle;
    row.color = color;
    row.tracking_q8 = tracking;
    row.word_q8 = word;
    row.align = align;
    row.flags = flags;
    /* (1) ON THE WASH: the frame the anchor hash is taken on, plus how many
     * plane bytes the text actually changed (the wash fills every pixel, so
     * "nonzero" would count the wash and say nothing). */
    {
      uint8_t *before = (uint8_t *)malloc((size_t)LK_COLOR_WORK_BYTES);
      long changed = 0;
      int k;
      if (before == 0)
        return fail("out of memory for the pre-draw snapshot");
      memcpy(before, c->work, (size_t)LK_COLOR_WORK_BYTES);
      drawn = draw_row(c, &row, &st, 0, 0);
      for (k = 0; k < LK_COLOR_WORK_BYTES; k++)
        if (before[k] != c->work[k])
          changed += 1;
      printf("  changed    %ld of %d plane bytes\n", changed,
             (int)LK_COLOR_WORK_BYTES);
      free(before);
      printf("  frame      fnv1a=0x%016llx\n",
             (unsigned long long)fnv1a(c->work, (size_t)LK_COLOR_WORK_BYTES));
    }
    /* (2) ON A ZEROED PLANE: the coverage statistics (a byte IS a coverage
     * there), which is what --measure and the sheet report. */
    drawn = draw_row(c, &row, &st, &stats, 1);
    printf("  metrics    ink=%ld edge=%ld mass=%ld weight=%ld bbox=%ld,%ld.."
           "%ld,%ld\n",
           stats.ink_px, stats.edge_px, stats.mass, stats.weight,
           stats.bbox_x0, stats.bbox_y0, stats.bbox_x1, stats.bbox_y1);
  }
  runs = lk_text_runs(c);

  printf("  runs       laid_out=%d drawn=%d\n", lk_text_run_count(c), drawn);
  for (i = 0; i < lk_text_run_count(c); i++) {
    const lk_glyph_run_t *r = &runs[i];
    uint32_t g;
    printf("  run %2d    pen=(%d,%d) frac=(%u,%u) atlas=%u em_q8=%u angle=%u "
           "color=%u flags=%u",
           i, (int)r->x, (int)r->y, (unsigned)r->frac_x, (unsigned)r->frac_y,
           (unsigned)r->atlas_index, (unsigned)r->em_q8,
           (unsigned)r->angle_bam16, (unsigned)r->color, (unsigned)r->flags);
    for (g = 0; g < g_font.glyph_count; g++) {
      if (g_font.glyphs[g].atlas_index == r->atlas_index) {
        printf(" cp=U+%04X cell=(%d,%d %dx%d) adv=%d bear=(%d,%d) flags=%u",
               (unsigned)g_font.glyphs[g].codepoint,
               (int)g_font.glyphs[g].atlas_x, (int)g_font.glyphs[g].atlas_y,
               (int)g_font.glyphs[g].w_px, (int)g_font.glyphs[g].h_px,
               (int)g_font.glyphs[g].adv_fu, (int)g_font.glyphs[g].bear_x_fu,
               (int)g_font.glyphs[g].bear_y_fu,
               (unsigned)g_font.glyphs[g].flags);
        break;
      }
    }
    printf("\n");
  }
  if (do_measure)
    run_measure(c, text, x, y, color);
  if (sheet_path != 0) {
    if (emit_sheet(c, sheet_path, text, color) != 0) {
      free(g_rgb);
      return 1;
    }
  }
  if (out_path != 0) {
    if (write_ppm(out_path, c->work, LK_COLOR_W, LK_COLOR_H) != 0)
      return fail("could not write the PPM");
    printf("  wrote      %s (P6 %dx%d)\n", out_path, LK_COLOR_W, LK_COLOR_H);
  }
  free(g_rgb);
  return drawn > 0 ? 0 : 1;
}
