/* test_as_history.c — the fixture writer, wire oracle and replay verifier for
 * the HISTORY page-fact parity gate.
 *
 * WRITE MODE (default): `test_as_history <dir>` loads the COMMITTED synthetic
 * user image (tests/fixtures/history.synthetic.bin) with lk_user_load, binds a
 * deterministic face, fixes the registry tokens and the two menu gates, sets
 * one of two cursors, and drives the REAL C page -- lk_history_page_draw, not a
 * painter copied here. The sketch capture door records its closed segments.
 * This binary INTERPRETS those ops into PAGE FACTS: token channels and alphas,
 * both menu gates, the stored and clamped cursor, the first visible row, the
 * row count, each line's geometry and exact RGBA, every coverage row the C
 * rasteriser produced, one NAMED BLOB per string (title, each stamp, each
 * right-aligned entry), the once-per-segment face and every run intent
 * (x, y, font, size, colour, angle, align, blob slice). No opcode, frame
 * header, CRC, segment boundary or payload byte range is packed. Two cases are
 * written: cursor 1 (top window) and cursor 5 (scrolled window, first row 2).
 *
 * VERIFY MODE: `test_as_history verify <dir> <case>` compares C and AS op
 * streams byte for byte and replays both on fresh cores through gfx_exec_frame
 * before comparing lk_frame_hash.
 *
 * DUMP MODE: `test_as_history dump <dir> <case>` prints the captured op
 * sequence; a diagnostic, never part of a gate.
 *
 * Host code: libc is fine; this binary is never linked into the core module. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gyrfalcon.h"       /* gfx_hash_frame */
#include "gyrfalcon_color.h" /* c_init, c_quantize_frame */
#include "gyrfalcon_ops.h"   /* gfx_exec_frame */
#include "leafos_core.h"
#include "leafos_sketch.h"
#include "leafos_user.h"
#include "screens/table.h"   /* lk_history_page_draw, the real page hook */

#ifndef LEAFOS_FIXTURES_DIR_BUILD
#define LEAFOS_FIXTURES_DIR_BUILD "tests/fixtures"
#endif
#define USER_IMAGE_PATH LEAFOS_FIXTURES_DIR_BUILD "/history.synthetic.bin"

#define CAPTURE_BYTES 262144u
#define INPUT_BYTES 262144u
#define HEADER_BYTES 32u
#define LINE_FIXED 12u
#define TEXT_FIXED 8u
#define ROW_FIXED 16u
#define RUN_FIXED 14u
#define MAX_LINES 64
#define MAX_TEXTS 16
#define MAX_COVS 8192
#define MAX_RUNS 2048
#define MAX_ITEMS 128
#define MAX_NAME 16
#define MAX_FACE_NAME 64
#define MAX_BLOB_BYTES 32768u

/* The packed fact layout, mirrored in as/screens/history/state.ts. */
enum {
  P_MAGIC = 0u, P_VERSION = 1u, P_ROWS = 2u, P_ROW_COUNT = 4u,
  P_CURSOR_STORED = 6u, P_CURSOR_CLAMPED = 8u, P_FIRST = 10u,
  P_FG = 12u, P_BG = 15u, P_AC = 18u,
  P_WASH_A = 21u, P_HAIR_A = 22u, P_ACCENT_A = 23u,
  P_MENU_LAYER = 24u, P_MENU_POLAR = 25u,
  P_FACE_FONT = 26u, P_FACE_FLAGS = 27u, P_FACE_WEIGHT = 28u,
  P_FACE_FALLBACK = 30u, P_FACE_NAME_LEN = 31u
};

#define HISTORY_MAGIC_BYTE 0x55u
#define HISTORY_VERSION_BYTE 1u

typedef struct {
  int16_t x0, y0, x1, y1;
  uint8_t r, g, b, a;
} line_fact;

typedef struct {
  int16_t x, y;
  uint16_t w, h, stride, n;
  uint8_t r, g, b, a;
  uint32_t at; /* into g_cov_bytes */
} cov_fact;

typedef struct {
  int16_t x, y;
  uint8_t font, size, align, n;
  uint16_t colour, blob_at;
  int16_t angle;
} run_fact;

typedef struct {
  char name[MAX_NAME];
  uint8_t name_len, align;
  uint32_t blob_at, blob_len;
  uint32_t cov_at, cov_count;
  uint32_t run_at, run_count;
} text_fact;

typedef struct {
  uint8_t kind; /* 0 line, 1 text */
  uint16_t idx;
} draw_item;

static uint8_t g_arena[LK_CORE_ARENA_BYTES];
static uint8_t g_capture[CAPTURE_BYTES];
static uint8_t g_input[INPUT_BYTES];
static uint8_t g_stream_c[CAPTURE_BYTES];
static uint8_t g_stream_as[CAPTURE_BYTES];
static uint8_t g_image[LK_USER_IMAGE_BYTES];
static uint8_t g_cov_bytes[INPUT_BYTES];
static uint8_t g_blob_bytes[MAX_BLOB_BYTES];
static uint8_t g_face_name[MAX_FACE_NAME];

static line_fact g_lines[MAX_LINES];
static cov_fact g_covs[MAX_COVS];
static run_fact g_runs[MAX_RUNS];
static text_fact g_texts[MAX_TEXTS];
static draw_item g_items[MAX_ITEMS];
static uint32_t g_lines_n, g_covs_n, g_runs_n, g_texts_n, g_items_n;
static uint32_t g_blob_n, g_cov_n;
static int g_current_text = -1;
static uint32_t g_fills, g_rects, g_caps, g_segments, g_line_groups;
static uint8_t g_hair_a, g_accent_a;
static uint8_t g_face_font, g_face_flags, g_face_fallback, g_face_name_len;
static uint16_t g_face_weight;
static uint8_t g_token[3][3];
static int g_failures;

#define CHECK(cond, ...)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      g_failures++;                                                            \
      printf("CHECK FAILED: ");                                                \
      printf(__VA_ARGS__);                                                     \
      printf("\n");                                                            \
    }                                                                          \
  } while (0)

static void path(char *dst, size_t cap, const char *dir, const char *name) {
  size_t n = strlen(dir);
  if (n > 0 && dir[n - 1u] == '/') n--;
  if (n + 1u + strlen(name) + 1u > cap) {
    CHECK(0, "fixture path too long");
    dst[0] = '\0';
    return;
  }
  memcpy(dst, dir, n);
  dst[n] = '/';
  strcpy(dst + n + 1u, name);
}

static void put8(uint8_t *b, size_t off, uint32_t v) { b[off] = (uint8_t)v; }

static void put16(uint8_t *b, size_t off, uint32_t v) {
  b[off] = (uint8_t)v;
  b[off + 1u] = (uint8_t)(v >> 8);
}

static void puti16(uint8_t *b, size_t off, int32_t v) {
  put16(b, off, (uint32_t)(uint16_t)v);
}

static uint16_t le16(const uint8_t *b) {
  return (uint16_t)((uint16_t)b[0] | ((uint16_t)b[1] << 8));
}

static int16_t lei16(const uint8_t *b) { return (int16_t)le16(b); }

static size_t read_file(const char *name, uint8_t *dst, size_t cap) {
  FILE *f = fopen(name, "rb");
  size_t n;
  if (f == 0) {
    CHECK(0, "cannot open %s", name);
    return 0u;
  }
  n = fread(dst, 1u, cap, f);
  if (ferror(f) != 0) {
    CHECK(0, "reading %s", name);
  }
  fclose(f);
  return n;
}

static int write_file(const char *name, const uint8_t *src, size_t n) {
  FILE *f = fopen(name, "wb");
  if (f == 0) {
    CHECK(0, "cannot write %s", name);
    return 0;
  }
  if (n != 0u && fwrite(src, 1u, n, f) != n) {
    CHECK(0, "short write to %s", name);
    fclose(f);
    return 0;
  }
  fclose(f);
  return 1;
}

static uint16_t token_rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((uint16_t)(r >> 3) << 11) |
                    ((uint16_t)(g >> 2) << 5) |
                    (uint16_t)(b >> 3));
}

/* ── the bound face (a deterministic synthetic atlas for HISTORY's alphabet) ─ */

#define ATLAS_W 64
#define ATLAS_H 64

static uint8_t g_atlas[ATLAS_W * ATLAS_H * 3];
static sepia_glyph_t g_glyphs[32];
static sepia_font_t g_font;

static void font_build(void) {
  static const uint16_t cp[] = {
    0x20u, 0x2Du, 0x30u, 0x31u, 0x32u, 0x33u, 0x34u, 0x35u, 0x36u, 0x37u,
    0x38u, 0x39u, 0x3Au, 0x3Eu, 0x44u, 0x45u, 0x48u, 0x49u, 0x4Du, 0x4Eu,
    0x4Fu, 0x52u, 0x53u, 0x54u, 0x55u, 0x59u
  };
  int x, y, i;
  const uint32_t count = (uint32_t)(sizeof(cp) / sizeof(cp[0]));
  CHECK(count <= (uint32_t)(sizeof(g_glyphs) / sizeof(g_glyphs[0])),
        "the synthetic alphabet fits the glyph table");
  for (y = 0; y < ATLAS_H; y++) {
    for (x = 0; x < ATLAS_W; x++) {
      size_t p = ((size_t)y * ATLAS_W + (size_t)x) * 3u;
      uint8_t v = 0u;
      if (x < 32 && y < 32) {
        int cx = x * 2 + 1 - 32;
        int cy = y * 2 + 1 - 32;
        int t = 128 - ((cx * cx + cy * cy - 18 * 18) / 72) * 32;
        if (t < 0) t = 0;
        if (t > 255) t = 255;
        v = (uint8_t)t;
      }
      /* x>=32 is the space cell: all zero, so a space paints no coverage. */
      g_atlas[p] = g_atlas[p + 1u] = g_atlas[p + 2u] = v;
    }
  }
  for (i = 0; i < (int)count; i++) {
    sepia_glyph_t *g = &g_glyphs[i];
    g->codepoint = cp[i];
    g->adv_fu = (uint16_t)(cp[i] == 0x20u ? 300u : 600u);
    g->bear_x_fu = 0;
    g->bear_y_fu = -640;
    g->atlas_x = cp[i] == 0x20u ? 32u : 0u;
    g->atlas_y = 0u;
    g->w_px = 32u;
    g->h_px = 32u;
    g->atlas_index = (uint16_t)(i + 1);
    g->flags = (uint8_t)(cp[i] == 0x20u ? 0u : 1u);
    g->reserved = 0u;
  }
  g_font.glyphs = g_glyphs;
  g_font.glyph_count = (uint16_t)count;
  g_font.kerns = 0;
  g_font.kern_count = 0u;
  g_font.upm = 1000u;
  g_font.ascender_fu = 958;
  g_font.descender_fu = -242;
  g_font.linegap_fu = 0;
  g_font.pxrange_q8 = 1024u;
  g_font.bake_px = 32u;
  g_font.reserved[0] = g_font.reserved[1] = g_font.reserved[2] = 0u;
}

/* ── capture → structured facts ───────────────────────────────────────────── */

static size_t op_len(const uint8_t *f, size_t i, size_t n) {
  uint8_t op;
  if (i >= n) return n + 1u;
  op = f[i];
  if (op == 0x47u) return 3u;          /* fill */
  if (op == 0x50u) return 2u;          /* pen_alpha */
  if (op == 0x53u) return 5u;          /* pen_rgb888 */
  if (op == 0x51u) return 9u;          /* pen_rect */
  if (op == 0xC5u) return 13u;         /* line_rgba */
  if (op == 0xC8u) return 17u + (size_t)le16(f + i + 11u);
  if (op == 0x84u) return 7u + (size_t)f[i + 6u];
  if (op == 0x06u) return 10u + (size_t)f[i + 9u];
  if (op == 0xC2u) return 12u + (size_t)f[i + 11u];
  CHECK(0, "unexpected opcode 0x%02x in the C capture", (unsigned)op);
  return n + 1u;
}

static void push_item(uint8_t kind, uint16_t idx) {
  if (g_items_n >= MAX_ITEMS) {
    CHECK(0, "draw-item capacity");
    return;
  }
  g_items[g_items_n].kind = kind;
  g_items[g_items_n].idx = idx;
  g_items_n++;
}

/* A text record begins at its first coverage row and ends at its intent
 * segment. The driver owns the page's draw order: title, then per visible row
 * the rule/bars and the two strings. Assigning names and alignment here is a
 * statement about the picture, never about an op byte. */
static void start_text(void) {
  uint32_t t = g_texts_n;
  text_fact *out;
  uint32_t row;
  if (t >= MAX_TEXTS) {
    CHECK(0, "text-record capacity");
    return;
  }
  out = &g_texts[t];
  memset(out, 0, sizeof(*out));
  if (t == 0u) {
    strcpy(out->name, "TITLE");
    out->align = 0u; /* LK_TEXT_ALIGN_LEFT */
  } else {
    row = (t - 1u) / 2u;
    CHECK(row < 4u, "at most four visible HISTORY rows");
    if (((t - 1u) & 1u) == 0u) {
      snprintf(out->name, sizeof(out->name), "STAMP%u", (unsigned)row);
      out->align = 0u;
    } else {
      snprintf(out->name, sizeof(out->name), "ENTRY%u", (unsigned)row);
      out->align = 2u; /* LK_TEXT_ALIGN_RIGHT; x is the column's right edge */
    }
  }
  out->name_len = (uint8_t)strlen(out->name);
  out->blob_at = (uint32_t)g_blob_n;
  out->cov_at = (uint32_t)g_covs_n; /* an index into g_covs, not a byte offset */
  out->run_at = (uint32_t)g_runs_n;
  g_current_text = (int)t;
  g_texts_n++;
}

static void record_wash(const uint8_t *f, size_t n) {
  size_t i = 6u;
  CHECK(i + 10u + 9u <= n, "the wash segment carries fill + pen_rect");
  CHECK(f[i] == 0x47u && f[i + 3u] == 0x53u && f[i + 4u] == 0x00u &&
        f[i + 8u] == 0x50u && f[i + 10u] == 0x51u,
        "the C pen emits fill, exact channels, alpha and rect in that order");
  CHECK(f[i + 1u] == (uint8_t)token_rgb565(g_token[1][0], g_token[1][1],
                                            g_token[1][2]) &&
        f[i + 2u] == (uint8_t)(token_rgb565(g_token[1][0], g_token[1][1],
                                            g_token[1][2]) >> 8),
        "the enable colour is the lossy view of the BASE token");
  CHECK(f[i + 5u] == g_token[1][0] && f[i + 6u] == g_token[1][1] &&
        f[i + 7u] == g_token[1][2], "the wash's exact channels are BASE");
  CHECK(f[i + 9u] == 255u, "the wash is opaque");
  CHECK(lei16(f + i + 11u) == 0 && lei16(f + i + 13u) == 0 &&
        le16(f + i + 15u) == 240u && le16(f + i + 17u) == 240u,
        "the wash is the whole 240x240 panel");
  g_fills++;
  g_rects++;
}

static void record_line(const uint8_t *f, size_t i) {
  line_fact *out;
  if (g_lines_n >= MAX_LINES) {
    CHECK(0, "line-fact capacity");
    return;
  }
  out = &g_lines[g_lines_n];
  out->x0 = lei16(f + i + 1u);
  out->y0 = lei16(f + i + 3u);
  out->x1 = lei16(f + i + 5u);
  out->y1 = lei16(f + i + 7u);
  out->r = f[i + 9u]; out->g = f[i + 10u];
  out->b = f[i + 11u]; out->a = f[i + 12u];
  if (g_items_n == 0u || g_items[g_items_n - 1u].kind != 0u) g_line_groups++;
  CHECK(g_line_groups <= 4u, "four visible rows, four line groups");
  if (out->x0 == 26 && out->x1 == 214) {
    CHECK(out->r == g_token[0][0] && out->g == g_token[0][1] &&
          out->b == g_token[0][2] && out->a == LEAFOS_STYLE_HAIRLINE_ALPHA,
          "the rule is TEXT ink at the hairline weight");
    g_hair_a = out->a;
  } else {
    CHECK(out->x0 == 20 && out->x1 == 22 && out->y1 == out->y0,
          "the remaining lines are the 11 horizontal accent bars");
    CHECK(out->r == g_token[2][0] && out->g == g_token[2][1] &&
          out->b == g_token[2][2] && out->a == LEAFOS_STYLE_ACCENT_ALPHA,
          "the bars are SELECTION ink at the accent alpha");
    g_accent_a = out->a;
  }
  push_item(0u, (uint16_t)g_lines_n);
  g_lines_n++;
}

static void record_cov(const uint8_t *f, size_t i) {
  cov_fact *out;
  uint16_t nb = le16(f + i + 11u);
  if (g_current_text < 0) start_text();
  if (g_covs_n >= MAX_COVS || g_cov_n + nb > INPUT_BYTES) {
    CHECK(0, "coverage-fact capacity");
    return;
  }
  CHECK(le16(f + i + 7u) == 1u && le16(f + i + 9u) == nb,
        "one C coverage row, stride == width == n");
  out = &g_covs[g_covs_n];
  out->x = lei16(f + i + 1u);
  out->y = lei16(f + i + 3u);
  out->w = le16(f + i + 5u);
  out->h = le16(f + i + 7u);
  out->stride = le16(f + i + 9u);
  out->n = nb;
  out->r = f[i + 13u]; out->g = f[i + 14u];
  out->b = f[i + 15u]; out->a = f[i + 16u];
  out->at = (uint32_t)g_cov_n;
  memcpy(g_cov_bytes + g_cov_n, f + i + 17u, nb);
  g_cov_n += nb;
  g_covs_n++;
}

static void record_face(const uint8_t *f, size_t i) {
  uint8_t nb = f[i + 6u];
  if (nb == 0u || nb > MAX_FACE_NAME) {
    CHECK(0, "the face name must fit the fact record");
    return;
  }
  if (g_face_name_len == 0u) {
    g_face_font = f[i + 1u];
    g_face_flags = f[i + 2u];
    g_face_weight = le16(f + i + 3u);
    g_face_fallback = f[i + 5u];
    g_face_name_len = nb;
    memcpy(g_face_name, f + i + 7u, nb);
  } else {
    CHECK(g_face_font == f[i + 1u] && g_face_flags == f[i + 2u] &&
          g_face_weight == le16(f + i + 3u) &&
          g_face_fallback == f[i + 5u] && g_face_name_len == nb &&
          memcmp(g_face_name, f + i + 7u, nb) == 0,
          "every intent segment declares the same face");
  }
}

static void record_run(const uint8_t *f, size_t i, uint8_t op,
                       const text_fact *text) {
  size_t fixed = (op == 0x06u) ? 10u : 12u;
  uint8_t nb = f[i + fixed - 1u];
  run_fact *out;
  if (g_current_text < 0) {
    CHECK(0, "a run needs an open text record");
    return;
  }
  if (g_runs_n >= MAX_RUNS || g_blob_n + nb > MAX_BLOB_BYTES) {
    CHECK(0, "run-fact capacity");
    return;
  }
  out = &g_runs[g_runs_n];
  out->x = lei16(f + i + 1u);
  out->y = lei16(f + i + 3u);
  out->font = f[i + 5u];
  out->size = f[i + 6u];
  out->colour = le16(f + i + 7u);
  out->angle = (op == 0xC2u) ? lei16(f + i + 9u) : 0;
  out->align = text->align;
  /* A run names a slice of ITS OWN named blob, not a global buffer offset. */
  out->blob_at = (uint8_t)(g_blob_n - text->blob_at);
  out->n = nb;
  memcpy(g_blob_bytes + g_blob_n, f + i + fixed, nb);
  g_blob_n += nb;
  g_runs_n++;
}

static void finish_text(void) {
  text_fact *out;
  if (g_current_text < 0) {
    CHECK(0, "an intent segment needs an open text record");
    return;
  }
  out = &g_texts[g_current_text];
  out->blob_len = (uint32_t)g_blob_n - out->blob_at;
  push_item(1u, (uint16_t)g_current_text);
  g_current_text = -1;
}

/* The coverage COUNT is an index difference in g_covs, not in g_cov_bytes.
 * Keep both cursors so a row's bytes and its fact stay paired. */
static uint32_t g_cov_rows_n;
static uint32_t g_cov_rows_at[MAX_TEXTS];

static void finish_text_rows(void) {
  text_fact *out = &g_texts[g_current_text];
  out->cov_count = g_cov_rows_n - g_cov_rows_at[g_current_text];
  out->run_count = (uint32_t)g_runs_n - out->run_at;
}

static void decode_capture(const uint8_t *buf, size_t len) {
  size_t off = 0u;
  while (off + 2u <= len) {
    size_t n = (size_t)buf[off] | ((size_t)buf[off + 1u] << 8);
    const uint8_t *f;
    size_t i, used, ops = 0u;
    uint8_t codes[512];
    size_t starts[512];
    if (n < 9u || off + 2u + n > len) {
      CHECK(0, "malformed capture segment at %u", (unsigned)off);
      return;
    }
    f = buf + off + 2u;
    CHECK(f[0] == 2u && f[1] == (uint8_t)g_segments,
          "the captured frame header carries version 2 and seq %u",
          (unsigned)g_segments);
    i = 6u;
    while (i < n && f[i] != 0u && ops < 512u) {
      codes[ops] = f[i];
      starts[ops] = i;
      used = op_len(f, i, n);
      if (used == 0u || i + used > n) {
        CHECK(0, "op decode overran segment %u", (unsigned)g_segments);
        return;
      }
      i += used;
      ops++;
    }
    CHECK(i + 3u == n && f[i] == 0u,
          "segment %u ends with one END_FRAME", (unsigned)g_segments);
    {
      uint32_t sum = 0xffffu, bit;
      size_t k;
      for (k = 6u; k < i; k++) {
        sum ^= (uint32_t)f[k] << 8;
        for (bit = 0u; bit < 8u; bit++)
          sum = (sum & 0x8000u) != 0u ? ((sum << 1) ^ 0x1021u) & 0xffffu
                                      : (sum << 1) & 0xffffu;
      }
      CHECK(le16(f + i + 1u) == (uint16_t)sum,
            "segment %u checksum matches the C wire", (unsigned)g_segments);
    }
    CHECK(ops > 0u, "segment %u carries at least one op", (unsigned)g_segments);
    if (codes[0] == 0x47u) {
      CHECK(ops == 4u && codes[1] == 0x53u && codes[2] == 0x50u &&
            codes[3] == 0x51u, "the first segment is the wash");
      record_wash(f, n);
    } else if (codes[0] == 0xC5u) {
      CHECK(ops == 1u, "each exact line closes its own segment");
      record_line(f, starts[0]);
    } else if (codes[0] == 0xC8u) {
      CHECK(ops == 1u, "each coverage row closes its own segment");
      if (g_current_text < 0) {
        start_text();
        if (g_current_text >= 0)
          g_cov_rows_at[g_current_text] = g_cov_rows_n;
      }
      record_cov(f, starts[0]);
      g_cov_rows_n++;
    } else if (codes[0] == 0x84u) {
      size_t k;
      CHECK(g_current_text >= 0, "an intent segment follows its coverage rows");
      record_face(f, starts[0]);
      for (k = 1u; k < ops; k++) {
        CHECK(codes[k] == 0x06u || codes[k] == 0xC2u,
              "the intent segment carries only run intents after its face");
        record_run(f, starts[k], codes[k], &g_texts[g_current_text]);
      }
      finish_text_rows();
      finish_text();
    } else {
      CHECK(0, "unexpected first op 0x%02x in segment %u",
            (unsigned)codes[0], (unsigned)g_segments);
    }
    g_segments++;
    off += 2u + n;
  }
  CHECK(off == len && g_segments > 0u, "the whole capture was decoded");
  CHECK(g_fills == 1u && g_rects == 1u, "one wash, no other fills or rects");
  CHECK(g_line_groups == 4u && g_lines_n == 15u,
        "four rows, one rule each and 11 bars on the selected row");
  CHECK(g_texts_n == 9u && g_runs_n > 0u && g_covs_n > 0u,
        "one title, four stamps, four entries and C raster rows");
  CHECK(g_face_name_len > 0u, "the once-per-segment face is a fact");
  printf("CAPTURE segments=%u lines=%u rows=%u texts=%u runs=%u cov_rows=%u\n",
         (unsigned)g_segments, (unsigned)g_lines_n, (unsigned)g_line_groups,
         (unsigned)g_texts_n, (unsigned)g_runs_n, (unsigned)g_cov_rows_n);
}

/* ── pack the interpreted facts ───────────────────────────────────────────── */

static size_t pack_text(const text_fact *t, size_t at) {
  uint32_t k;
  CHECK(at + TEXT_FIXED + t->name_len + t->blob_len <= INPUT_BYTES,
        "packed text record fits");
  put8(g_input, at, (uint32_t)t->name_len);
  put8(g_input, at + 1u, (uint32_t)t->align);
  put16(g_input, at + 2u, t->blob_len);
  put16(g_input, at + 4u, t->cov_count);
  put16(g_input, at + 6u, t->run_count);
  at += TEXT_FIXED;
  memcpy(g_input + at, t->name, t->name_len);
  at += t->name_len;
  memcpy(g_input + at, g_blob_bytes + t->blob_at, t->blob_len);
  at += t->blob_len;
  for (k = 0u; k < t->cov_count; k++) {
    const cov_fact *c = &g_covs[t->cov_at + k];
    CHECK(at + ROW_FIXED + c->n <= INPUT_BYTES, "packed coverage row fits");
    put16(g_input, at, (uint32_t)(uint16_t)c->x);
    put16(g_input, at + 2u, (uint32_t)(uint16_t)c->y);
    put16(g_input, at + 4u, c->w);
    put16(g_input, at + 6u, c->h);
    put16(g_input, at + 8u, c->stride);
    put16(g_input, at + 10u, c->n);
    g_input[at + 12u] = c->r; g_input[at + 13u] = c->g;
    g_input[at + 14u] = c->b; g_input[at + 15u] = c->a;
    memcpy(g_input + at + ROW_FIXED, g_cov_bytes + c->at, c->n);
    at += ROW_FIXED + c->n;
  }
  for (k = 0u; k < t->run_count; k++) {
    const run_fact *r = &g_runs[t->run_at + k];
    CHECK(at + RUN_FIXED <= INPUT_BYTES, "packed run intent fits");
    put16(g_input, at, (uint32_t)(uint16_t)r->x);
    put16(g_input, at + 2u, (uint32_t)(uint16_t)r->y);
    g_input[at + 4u] = r->font;
    g_input[at + 5u] = r->size;
    put16(g_input, at + 6u, r->colour);
    put16(g_input, at + 8u, (uint32_t)(uint16_t)r->angle);
    g_input[at + 10u] = r->align;
    put16(g_input, at + 11u, r->blob_at);
    g_input[at + 13u] = r->n;
    at += RUN_FIXED;
  }
  return at;
}

static size_t pack_input(const lk_core *c) {
  size_t at = HEADER_BYTES;
  uint32_t i;
  uint32_t stored = 0u, clamped = 0u, first = 0u;
  memset(g_input, 0, sizeof(g_input));
  stored = (uint32_t)(int32_t)lk_history_cursor_readback(c);
  clamped = (uint32_t)(int32_t)lk_history_cursor(c);
  first = clamped >= 4u ? clamped - 3u : 0u;
  for (i = 0u; i < 3u; i++) {
    g_input[P_FG + i] = g_token[0][i];
    g_input[P_BG + i] = g_token[1][i];
    g_input[P_AC + i] = g_token[2][i];
  }
  put8(g_input, P_MAGIC, HISTORY_MAGIC_BYTE);
  put8(g_input, P_VERSION, HISTORY_VERSION_BYTE);
  put16(g_input, P_ROWS, g_line_groups);
  put16(g_input, P_ROW_COUNT, (uint32_t)lk_history_rows(c));
  puti16(g_input, P_CURSOR_STORED, (int32_t)stored);
  puti16(g_input, P_CURSOR_CLAMPED, (int32_t)clamped);
  puti16(g_input, P_FIRST, (int32_t)first);
  put8(g_input, P_WASH_A, 255u);
  put8(g_input, P_HAIR_A, g_hair_a);
  put8(g_input, P_ACCENT_A, g_accent_a);
  put8(g_input, P_MENU_LAYER, c->reg.layers[2].visible != 0u ? 1u : 0u);
  put8(g_input, P_MENU_POLAR, c->menu_polar != 0u ? 1u : 0u);
  put8(g_input, P_FACE_FONT, g_face_font);
  put8(g_input, P_FACE_FLAGS, g_face_flags);
  put16(g_input, P_FACE_WEIGHT, g_face_weight);
  put8(g_input, P_FACE_FALLBACK, g_face_fallback);
  put8(g_input, P_FACE_NAME_LEN, g_face_name_len);
  memcpy(g_input + at, g_face_name, g_face_name_len);
  at += g_face_name_len;
  for (i = 0u; i < g_items_n; i++) {
    if (g_items[i].kind == 1u) {
      at = pack_text(&g_texts[g_items[i].idx], at);
    } else {
      uint32_t end = i, count, k;
      while (end < g_items_n && g_items[end].kind == 0u) end++;
      count = end - i;
      CHECK(count == 1u || count == 12u, "a row has a rule and, if selected, 11 bars");
      put8(g_input, at, count);
      at++;
      for (k = i; k < end; k++) {
        const line_fact *l = &g_lines[g_items[k].idx];
        put16(g_input, at, (uint32_t)(uint16_t)l->x0);
        put16(g_input, at + 2u, (uint32_t)(uint16_t)l->y0);
        put16(g_input, at + 4u, (uint32_t)(uint16_t)l->x1);
        put16(g_input, at + 6u, (uint32_t)(uint16_t)l->y1);
        g_input[at + 8u] = l->r; g_input[at + 9u] = l->g;
        g_input[at + 10u] = l->b; g_input[at + 11u] = l->a;
        at += LINE_FIXED;
      }
      i = end - 1u;
    }
  }
  CHECK(at <= INPUT_BYTES, "packed page facts fit in %u B (used %u)",
        INPUT_BYTES, (unsigned)at);
  return at;
}

/* ── write mode ────────────────────────────────────────────────────────────── */

static void reset_facts(void) {
  memset(g_lines, 0, sizeof(g_lines));
  memset(g_covs, 0, sizeof(g_covs));
  memset(g_runs, 0, sizeof(g_runs));
  memset(g_texts, 0, sizeof(g_texts));
  memset(g_items, 0, sizeof(g_items));
  g_lines_n = g_covs_n = g_runs_n = g_texts_n = g_items_n = 0u;
  g_blob_n = g_cov_n = g_cov_rows_n = 0u;
  g_current_text = -1;
  g_fills = g_rects = g_caps = g_segments = g_line_groups = 0u;
  g_hair_a = g_accent_a = 0u;
  g_face_font = g_face_flags = g_face_fallback = g_face_name_len = 0u;
  g_face_weight = 0u;
  memset(g_token, 0, sizeof(g_token));
  memset(g_face_name, 0, sizeof(g_face_name));
}

static void make_case(const char *dir, uint32_t case_no, int32_t cursor) {
  lk_core *c;
  char inputs_path[1024], ops_path[1024];
  char stamp[32];
  size_t n, in_n;
  memset(g_arena, 0, sizeof(g_arena));
  memset(g_capture, 0, sizeof(g_capture));
  reset_facts();
  font_build();

  n = read_file(USER_IMAGE_PATH, g_image, sizeof(g_image));
  CHECK(n == LK_USER_IMAGE_BYTES, "the committed synthetic image is %u B, got %u",
        (unsigned)LK_USER_IMAGE_BYTES, (unsigned)n);
  if (n != LK_USER_IMAGE_BYTES) return;
  c = lk_init(g_arena, sizeof(g_arena), 0);
  CHECK(c != 0, "the core inits");
  if (c == 0) return;
  CHECK(lk_user_load(c, g_image, (uint32_t)n) == LK_USER_OK,
        "the committed synthetic history image loads");
  CHECK(lk_history_rows(c) > 4, "the image has more than four sessions");
  lk_screen_request(c, (uint8_t)LK_SCREEN_HISTORY);
  c->reg.tokens.fg_r = 238u; c->reg.tokens.fg_g = 238u; c->reg.tokens.fg_b = 242u;
  c->reg.tokens.bg_r = 16u;  c->reg.tokens.bg_g = 20u;  c->reg.tokens.bg_b = 32u;
  c->reg.tokens.ac_r = 80u;  c->reg.tokens.ac_g = 140u; c->reg.tokens.ac_b = 255u;
  g_token[0][0] = c->reg.tokens.fg_r;
  g_token[0][1] = c->reg.tokens.fg_g;
  g_token[0][2] = c->reg.tokens.fg_b;
  g_token[1][0] = c->reg.tokens.bg_r;
  g_token[1][1] = c->reg.tokens.bg_g;
  g_token[1][2] = c->reg.tokens.bg_b;
  g_token[2][0] = c->reg.tokens.ac_r;
  g_token[2][1] = c->reg.tokens.ac_g;
  g_token[2][2] = c->reg.tokens.ac_b;
  c->reg.layers[2].visible = 1u;
  c->menu_polar = 1u;
  c->reg.layers[3].visible = 0u;
  c->scrim_touch = 0u;
  c->cover_src = 0u;
  c->cover_stride = 0u;
  c->cover_h = 0u;
  c->selection = cursor; /* the chosen cursor, stored raw */
  CHECK(lk_history_cursor(c) == cursor && lk_history_cursor_readback(c) == cursor,
        "the chosen cursor is both stored and clamped in range");
  lk_text_bind_metrics(c, &g_font);
  CHECK(lk_text_bind_atlas(c, g_atlas, ATLAS_W, ATLAS_H) != 0,
        "the synthetic alphabet binds");
  CHECK(lk_sketch_capture_set(c, g_capture, sizeof(g_capture)) == GFX_OP_OK,
        "the capture door installs at a segment boundary");
  lk_history_page_draw(c); /* the REAL page; no painter reimplemented here */
  n = lk_sketch_capture_len(c);
  CHECK(n != 0u && n < CAPTURE_BYTES, "the page closed captured segments: %u B",
        (unsigned)n);
  CHECK(lk_sketch_capture_overflow(c) == 0, "the capture door did not overflow");
  decode_capture(g_capture, n);

  in_n = pack_input(c);
  snprintf(stamp, sizeof(stamp), "inputs%u.bin", (unsigned)case_no);
  path(inputs_path, sizeof(inputs_path), dir, stamp);
  snprintf(stamp, sizeof(stamp), "c_ops%u.bin", (unsigned)case_no);
  path(ops_path, sizeof(ops_path), dir, stamp);
  write_file(inputs_path, g_input, in_n);
  write_file(ops_path, g_capture, n);
  printf("FIXTURE case=%u cursor=%d first=%d inputs=%u c_ops=%u lines=%u "
         "texts=%u cov_rows=%u runs=%u\n",
         (unsigned)case_no, (int)cursor,
         cursor >= 4 ? cursor - 3 : 0, (unsigned)in_n, (unsigned)n,
         (unsigned)g_lines_n, (unsigned)g_texts_n,
         (unsigned)g_cov_rows_n, (unsigned)g_runs_n);
}

/* ── verify mode: both streams on two identical fresh cores ────────────────── */

static uint64_t replay(const uint8_t *stream, size_t len) {
  uint8_t *arena = (uint8_t *)malloc(LK_CORE_ARENA_BYTES);
  lk_core *c;
  size_t off = 0u;
  int segments = 0;
  if (arena == 0) {
    CHECK(0, "replay arena allocation");
    return 0u;
  }
  memset(arena, 0, (size_t)LK_CORE_ARENA_BYTES);
  c = lk_init(arena, (size_t)LK_CORE_ARENA_BYTES, 0);
  if (c == 0) {
    CHECK(0, "replay core init");
    free(arena);
    return 0u;
  }
  memset(c->work, 0, (size_t)LK_COLOR_WORK_BYTES);
  memset(c->fb, 0, (size_t)LK_COLOR_FB_BYTES);
  c_init(&c->cc, c->work, c->fb, LK_COLOR_W, LK_COLOR_H);
  while (off + 2u <= len) {
    size_t n = (size_t)stream[off] | ((size_t)stream[off + 1u] << 8);
    gfx_exec_result r;
    if (n == 0u || off + 2u + n > len) {
      CHECK(0, "malformed capture stream at %u", (unsigned)off);
      break;
    }
    r = gfx_exec_frame(&c->cc, stream + off + 2u, n);
    if (r.status != GFX_EXEC_OK)
      CHECK(0, "exec status %d at segment %d", (int)r.status, segments);
    off += 2u + n;
    segments++;
  }
  CHECK(off == len && segments > 0, "the whole stream was %d segments", segments);
  c_quantize_frame(&c->cc, 0);
  {
    uint64_t h = lk_frame_hash(c);
    free(arena);
    return h;
  }
}

static void verify(const char *dir, uint32_t case_no) {
  char c_path[1024], as_path[1024], stamp[32];
  size_t nc, na, i;
  int identical;
  uint64_t hc, ha;
  snprintf(stamp, sizeof(stamp), "c_ops%u.bin", (unsigned)case_no);
  path(c_path, sizeof(c_path), dir, stamp);
  snprintf(stamp, sizeof(stamp), "as_ops%u.bin", (unsigned)case_no);
  path(as_path, sizeof(as_path), dir, stamp);
  nc = read_file(c_path, g_stream_c, sizeof(g_stream_c));
  na = read_file(as_path, g_stream_as, sizeof(g_stream_as));
  identical = (nc == na);
  if (identical) {
    for (i = 0u; i < nc; i++) {
      if (g_stream_c[i] != g_stream_as[i]) { identical = 0; break; }
    }
  }
  if (!identical) {
    CHECK(0, "op bytes differ in case %u (c=%u as=%u)", (unsigned)case_no,
          (unsigned)nc, (unsigned)na);
  }
  hc = replay(g_stream_c, nc);
  ha = replay(g_stream_as, na);
  if (hc != ha)
    CHECK(0, "frame hash differs case %u c=%016llx as=%016llx",
          (unsigned)case_no, (unsigned long long)hc, (unsigned long long)ha);
  printf("VERIFY case=%u identical=%d hash_equal=%d c_hash=%016llx "
         "as_hash=%016llx\n",
         (unsigned)case_no, identical, hc == ha,
         (unsigned long long)hc, (unsigned long long)ha);
}

/* A diagnostic: the C page's op order, never used to build the facts. */
static void dump(const char *dir, uint32_t case_no) {
  char c_path[1024], stamp[32];
  size_t nc, off = 0u;
  uint32_t seg = 0u;
  snprintf(stamp, sizeof(stamp), "c_ops%u.bin", (unsigned)case_no);
  path(c_path, sizeof(c_path), dir, stamp);
  nc = read_file(c_path, g_capture, sizeof(g_capture));
  while (off + 2u <= nc) {
    size_t n = (size_t)g_capture[off] | ((size_t)g_capture[off + 1u] << 8);
    const uint8_t *f = g_capture + off + 2u;
    size_t i = 6u;
    printf("DUMP seg=%u ops:", (unsigned)seg);
    while (i < n && f[i] != 0u) {
      size_t used = op_len(f, i, n);
      printf(" %02x", (unsigned)f[i]);
      if (used == 0u || i + used > n) break;
      i += used;
    }
    printf("\n");
    off += 2u + n;
    seg++;
  }
}

int main(int argc, char **argv) {
  if (argc >= 2 && strcmp(argv[1], "verify") == 0) {
    if (argc < 4) {
      printf("usage: test_as_history verify <dir> <case>\n");
      return 2;
    }
    verify(argv[2], (uint32_t)strtoul(argv[3], 0, 10));
    return g_failures == 0 ? 0 : 1;
  }
  if (argc >= 2 && strcmp(argv[1], "dump") == 0) {
    if (argc < 4) {
      printf("usage: test_as_history dump <dir> <case>\n");
      return 2;
    }
    dump(argv[2], (uint32_t)strtoul(argv[3], 0, 10));
    return 0;
  }
  if (argc < 2) {
    printf("usage: test_as_history <dir>\n");
    return 2;
  }
  make_case(argv[1], 0u, 1);   /* top window */
  make_case(argv[1], 1u, 5);   /* scrolled window: first row 2 */
  return g_failures == 0 ? 0 : 1;
}
