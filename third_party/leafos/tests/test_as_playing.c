/* test_as_playing.c — the fixture writer, wire oracle and replay verifier for
 * the PLAYING page-fact parity gate.
 *
 * WRITE MODE (default): `test_as_playing <dir>` generates the deterministic
 * RGB222 cover with cover_fill (the same pattern as test_core.c), binds it
 * with lk_cover_bind, installs a CALLER-OWNED resource store, fixes the
 * registry tokens, the layer gates, PLAYING's playing/flash/touch facts and
 * the LIKED store, then drives the REAL C page — lk_playing_draw, not a
 * painter copied here. lk_sketch_capture_set records its closed segments. The
 * binary INTERPRETS those segments into PAGE FACTS: token channels and pen
 * alphas, the layer/finger facts, the rim and medallion geometry, the medallion
 * sprite fields (resource id, box, angle, flags, dither, alpha), the twelve
 * control lines with exact RGBA, the pip, and one NAMED BLOB per string (five
 * KIN glyphs and the state row) with every coverage row, once-per-segment face
 * and run intent. No RGB444 payload, opcode, frame header, CRC, segment
 * boundary or payload byte range is packed.
 *
 * VERIFY MODE: `test_as_playing verify <dir> <case>` compares C and AS op
 * streams byte for byte, seeds the caller's resource store with the same
 * RGB444 snapshot, replays both streams on fresh cores through
 * gfx_exec_frame_res and compares lk_frame_hash.
 *
 * DUMP MODE: `test_as_playing dump <dir> <case>` prints the captured op
 * sequence; a diagnostic, never part of a gate.
 *
 * Host code: libc is fine; this binary is never linked into the core module. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gyrfalcon.h"       /* gfx_hash_frame */
#include "gyrfalcon_color.h" /* c_init, c_quantize_frame */
#include "gyrfalcon_ops.h"   /* gfx_exec_frame_res */
#include "gyrfalcon_res.h"   /* the caller-owned RGB444 store */
#include "leafos_core.h"
#include "leafos_sketch.h"
#include "leafos_user.h"
#include "screens/table.h"   /* lk_playing_draw, the real page hook */

#define CAPTURE_BYTES 262144u
#define INPUT_BYTES 262144u
#define HEADER_BYTES 66u
#define LINE_FIXED 12u
#define TEXT_FIXED 14u
#define COV_FIXED 16u
#define RUN_FIXED 14u
#define MAX_LINES 16
#define MAX_TEXTS 8
#define MAX_COVS 512
#define MAX_RUNS 64
#define MAX_NAME 16
#define MAX_FACE_NAME 64
#define MAX_BLOB_BYTES 32768u

/* The packed fact layout, mirrored in as/screens/playing/state.ts. */
enum {
  P_FACE_LAYER = 2u, P_ROWS_LAYER = 3u, P_BAND_LAYER = 4u, P_SCRIM = 5u,
  P_PLAYING = 6u, P_PLAY_TOUCH = 7u, P_VOLUME = 8u, P_SEEK = 9u,
  P_BATTERY_KNOWN = 10u, P_BATTERY_PCT = 11u, P_CHARGING = 12u,
  P_FLASH = 13u,
  P_FG = 14u, P_BG = 17u, P_AC = 20u,
  P_WASH_A = 23u, P_RIM_A = 24u, P_GROUND_A = 25u,
  P_ACCENT_A = 26u, P_INK_A = 27u,
  P_RIM_W = 28u, P_RIM_R = 29u, P_DISC_R = 31u,
  P_CX = 33u, P_CY = 35u,
  P_PIP_X = 37u, P_PIP_Y = 39u, P_PIP_W = 41u, P_PIP_H = 43u,
  P_PIP = 45u,
  P_SPRITE_ID = 49u, P_SPRITE_X = 51u, P_SPRITE_Y = 53u,
  P_SPRITE_W = 55u, P_SPRITE_H = 57u, P_SPRITE_ANGLE = 59u,
  P_SPRITE_FLAGS = 61u, P_SPRITE_DITHER = 62u, P_SPRITE_ALPHA = 63u,
  P_LINES = 64u, P_TEXTS = 65u
};

#define PLAYING_MAGIC_BYTE 0x56u
#define PLAYING_VERSION_BYTE 1u
#define MED_RES_ID 0xE000u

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
  uint8_t name_len, face_font, face_flags, face_fallback, face_name_len;
  uint16_t face_weight;
  uint8_t face_name[MAX_FACE_NAME];
  uint32_t blob_at, blob_len;
  uint32_t cov_at, cov_count;
  uint32_t run_at, run_count;
} text_fact;

static uint8_t g_arena[LK_CORE_ARENA_BYTES];
static uint8_t g_capture[CAPTURE_BYTES];
static uint8_t g_input[INPUT_BYTES];
static uint8_t g_stream_c[CAPTURE_BYTES];
static uint8_t g_stream_as[CAPTURE_BYTES];
static uint8_t g_cover[240 * 240];
static uint8_t g_cov_bytes[INPUT_BYTES];
static uint8_t g_blob_bytes[MAX_BLOB_BYTES];
static gfx_res_store g_res_store;

static line_fact g_lines[MAX_LINES];
static cov_fact g_covs[MAX_COVS];
static run_fact g_runs[MAX_RUNS];
static text_fact g_texts[MAX_TEXTS];
static uint32_t g_lines_n, g_covs_n, g_runs_n, g_texts_n;
static uint32_t g_blob_n, g_cov_n;
static int g_current_text = -1;
static uint32_t g_fills, g_strokes, g_rings, g_discs, g_sprites, g_segments;
static uint8_t g_token[3][3];
static uint8_t g_wash_a, g_rim_a, g_ground_a, g_accent_a, g_ink_a;
static uint8_t g_rim_w;
static uint16_t g_rim_r, g_disc_r, g_cx, g_cy;
static int16_t g_pip_x, g_pip_y;
static uint16_t g_pip_w, g_pip_h;
static uint8_t g_pip[4];
static uint16_t g_sprite_id, g_sprite_w, g_sprite_h, g_sprite_angle;
static int16_t g_sprite_x, g_sprite_y;
static uint8_t g_sprite_flags, g_sprite_dither, g_sprite_alpha;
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

/* ── the deterministic cover ─────────────────────────────────────────────
 * The same position-dependent RGB222 pattern as tests/test_core.c's
 * cover_fill. It is bound through lk_cover_bind (never written into core
 * state), resampled once into the caller's RGB444 snapshot, and afterwards
 * only the sprite's resource id crosses into the AssemblyScript page. */
static void cover_fill(void) {
  int x, y;
  for (y = 0; y < 240; y++) {
    for (x = 0; x < 240; x++) {
      unsigned r = ((unsigned)x >> 5) & 3u;
      unsigned g = ((unsigned)y >> 5) & 3u;
      unsigned b = (((unsigned)x >> 3) ^ ((unsigned)y >> 3)) & 3u;
      g_cover[y * 240 + x] = (uint8_t)((r << 4) | (g << 2) | b);
    }
  }
}

/* ── the bound Latin face (the state row's alphabet) ───────────────────── */

#define ATLAS_W 64
#define ATLAS_H 64

static uint8_t g_atlas[ATLAS_W * ATLAS_H * 3];
static sepia_glyph_t g_glyphs[16];
static sepia_font_t g_font;

static void font_build(void) {
  static const uint16_t cp[] = {
    0x20u, 0x41u, 0x47u, 0x49u, 0x4Cu, 0x4Eu, 0x50u, 0x59u
  };
  int x, y, i;
  const uint32_t count = (uint32_t)(sizeof(cp) / sizeof(cp[0]));
  for (y = 0; y < ATLAS_H; y++) {
    for (x = 0; x < ATLAS_W; x++) {
      size_t p = ((size_t)y * ATLAS_W + (size_t)x) * 3u;
      int cx = (x & 31) * 2 + 1 - 32;
      int cy = (y & 31) * 2 + 1 - 32;
      int v = 128 - ((cx * cx + cy * cy - 18 * 18) / 72) * 32;
      if (v < 0) v = 0;
      if (v > 255) v = 255;
      g_atlas[p] = g_atlas[p + 1u] = g_atlas[p + 2u] = (uint8_t)v;
    }
  }
  for (i = 0; i < (int)count; i++) {
    sepia_glyph_t *gl = &g_glyphs[i];
    gl->codepoint = cp[i];
    gl->adv_fu = (uint16_t)(cp[i] == 0x20u ? 300u : 600u);
    gl->bear_x_fu = 0;
    gl->bear_y_fu = -640;
    gl->atlas_x = (uint8_t)(cp[i] == 0x20u ? 32u : 0u);
    gl->atlas_y = 0;
    gl->w_px = 32u;
    gl->h_px = 32u;
    gl->atlas_index = (uint16_t)(i + 1);
    gl->flags = (uint8_t)(cp[i] == 0x20u ? 0u : 1u);
    gl->reserved = 0u;
  }
  g_font.glyphs = g_glyphs;
  g_font.glyph_count = count;
  g_font.kerns = 0;
  g_font.kern_count = 0u;
  g_font.upm = 1000;
  g_font.ascender_fu = 958;
  g_font.descender_fu = -242;
  g_font.linegap_fu = 0;
  g_font.pxrange_q8 = 1024u;
  g_font.bake_px = 32u;
  g_font.reserved[0] = g_font.reserved[1] = g_font.reserved[2] = 0u;
}

/* ── capture → structured facts ─────────────────────────────────────────── */

static size_t op_len(const uint8_t *f, size_t i, size_t n) {
  uint8_t op;
  if (i >= n) return n + 1u;
  op = f[i];
  if (op == 0x47u) return 3u;          /* fill */
  if (op == 0x49u) return 4u;          /* stroke */
  if (op == 0x4Bu) return 7u;          /* ring */
  if (op == 0x50u) return 2u;          /* pen_alpha */
  if (op == 0x51u) return 9u;          /* pen_rect */
  if (op == 0x52u) return 7u;          /* pen_disc */
  if (op == 0x53u) return 5u;          /* pen_rgb888 */
  if (op == 0xC5u) return 13u;         /* line_rgba */
  if (op == 0xC8u) return 17u + (size_t)le16(f + i + 11u);
  if (op == 0x84u) return 7u + (size_t)f[i + 6u];
  if (op == 0x06u) return 10u + (size_t)f[i + 9u];
  if (op == 0xC2u) return 12u + (size_t)f[i + 11u];
  if (op == 0xC9u) return 16u;         /* sprite */
  CHECK(0, "unexpected opcode 0x%02x in the C capture", (unsigned)op);
  return n + 1u;
}

static void start_text(void) {
  text_fact *out;
  uint32_t t = g_texts_n;
  if (t >= MAX_TEXTS) {
    CHECK(0, "text-record capacity");
    return;
  }
  out = &g_texts[t];
  memset(out, 0, sizeof(*out));
  if (t < 5u) {
    snprintf(out->name, sizeof(out->name), "ICON%u", (unsigned)t);
  } else {
    strcpy(out->name, "STATE");
  }
  out->name_len = (uint8_t)strlen(out->name);
  out->blob_at = (uint32_t)g_blob_n;
  out->cov_at = (uint32_t)g_covs_n;
  out->run_at = (uint32_t)g_runs_n;
  g_current_text = (int)t;
  g_texts_n++;
}

static void finish_text(void) {
  text_fact *out;
  if (g_current_text < 0) {
    CHECK(0, "an intent segment needs an open text record");
    return;
  }
  out = &g_texts[g_current_text];
  out->blob_len = (uint32_t)g_blob_n - out->blob_at;
  out->cov_count = (uint32_t)g_covs_n - out->cov_at;
  out->run_count = (uint32_t)g_runs_n - out->run_at;
  g_current_text = -1;
}

/* The pen's three-op colour triple: enable, exact channels, alpha. The
 * caller's token row owns the channels; only the alpha becomes a page fact. */
static void check_triple(const uint8_t *f, size_t i, uint8_t op, uint8_t which,
                         const uint8_t *token, uint8_t *alpha_out) {
  /* `stroke` carries its weight in the enable, so its exact-channel triple
   * starts one byte later than `fill`'s. Both end at the one pen_alpha. */
  const size_t rgb = (op == 0x49u) ? i + 4u : i + 3u;
  const size_t alpha = rgb + 5u;
  CHECK(f[i] == op && f[rgb] == 0x53u && f[rgb + 1u] == which &&
        f[alpha] == 0x50u, "the pen emits enable, exact channels, alpha");
  CHECK(le16(f + i + 1u) == token_rgb565(token[0], token[1], token[2]),
        "the enable colour is the lossy view of the token");
  CHECK(f[rgb + 2u] == token[0] && f[rgb + 3u] == token[1] &&
        f[rgb + 4u] == token[2],
        "the exact channels are the registry token's");
  *alpha_out = f[alpha + 1u];
}

static void record_wash(const uint8_t *f) {
  CHECK(g_fills == 0u, "the first fill is the wash");
  check_triple(f, 6u, 0x47u, 0u, g_token[1], &g_wash_a);
  CHECK(g_wash_a == 255u, "the wash is opaque");
  CHECK(lei16(f + 17u) == 0 && lei16(f + 19u) == 0 &&
        le16(f + 21u) == 240u && le16(f + 23u) == 240u,
        "the wash is the whole 240x240 panel");
  CHECK(f[16u] == 0x51u, "the wash closes with pen_rect");
  g_fills++;
}

static void record_rim_and_ground(const uint8_t *f) {
  CHECK(g_strokes == 0u && g_rings == 0u && g_discs == 0u,
        "one rim/ground segment");
  check_triple(f, 6u, 0x49u, 1u, g_token[2], &g_rim_a);
  g_rim_w = f[9u];
  CHECK(f[17u] == 0x4Bu, "the stroked rim is one ring");
  g_rim_r = le16(f + 22u);
  g_cx = (uint16_t)lei16(f + 18u);
  g_cy = (uint16_t)lei16(f + 20u);
  CHECK(f[24u] == 0x47u, "the medallion ground follows the rim in one segment");
  /* The bound cover's medallion ground is the SELECTION lip the composer
   * paints under the art; the BASE placeholder disc is not on this frame. */
  check_triple(f, 24u, 0x47u, 0u, g_token[2], &g_ground_a);
  CHECK(f[34u] == 0x52u, "the ground is one pen disc");
  g_disc_r = le16(f + 39u);
  CHECK(lei16(f + 35u) == (int16_t)g_cx && lei16(f + 37u) == (int16_t)g_cy,
        "the rim and the ground share one centre");
  g_strokes++; g_rings++; g_discs++;
}

static void record_sprite(const uint8_t *f) {
  CHECK(g_sprites == 0u, "one cover sprite per frame");
  g_sprite_id = le16(f + 7u);
  g_sprite_x = lei16(f + 9u);
  g_sprite_y = lei16(f + 11u);
  g_sprite_w = le16(f + 13u);
  g_sprite_h = le16(f + 15u);
  g_sprite_angle = le16(f + 17u);
  g_sprite_flags = f[19u];
  g_sprite_dither = f[20u];
  g_sprite_alpha = f[21u];
  CHECK(g_sprite_id == MED_RES_ID, "the sprite names the medallion's resource id");
  CHECK(g_sprite_x == (int16_t)g_cx && g_sprite_y == (int16_t)g_cy,
        "the sprite is centred on the medallion");
  CHECK(g_sprite_w == 2u * LK_MEDALLION_R && g_sprite_h == 2u * LK_MEDALLION_R,
        "the sprite's box is the medallion LOD's own side");
  g_sprites++;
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
  CHECK(out->r == g_token[2][0] && out->g == g_token[2][1] &&
        out->b == g_token[2][2] && out->a == g_accent_a,
        "every divider is SELECTION ink at the accent alpha");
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

static void record_face(const uint8_t *f, size_t i, text_fact *text) {
  uint8_t nb = f[i + 6u];
  if (nb == 0u || nb > MAX_FACE_NAME) {
    CHECK(0, "the face name must fit the fact record");
    return;
  }
  if (text->face_name_len == 0u) {
    text->face_font = f[i + 1u];
    text->face_flags = f[i + 2u];
    text->face_weight = le16(f + i + 3u);
    text->face_fallback = f[i + 5u];
    text->face_name_len = nb;
    memcpy(text->face_name, f + i + 7u, nb);
  } else {
    CHECK(text->face_font == f[i + 1u] && text->face_flags == f[i + 2u] &&
          text->face_weight == le16(f + i + 3u) &&
          text->face_fallback == f[i + 5u] &&
          text->face_name_len == nb &&
          memcmp(text->face_name, f + i + 7u, nb) == 0,
          "one string's intent segments declare the same face");
  }
}

static void record_run(const uint8_t *f, size_t i, uint8_t op,
                       text_fact *text) {
  const size_t fixed = (op == 0x06u) ? 10u : 12u;
  uint8_t nb = f[i + fixed - 1u];
  run_fact *out;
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
  out->align = 0u;
  out->blob_at = (uint8_t)(g_blob_n - text->blob_at);
  out->n = nb;
  memcpy(g_blob_bytes + g_blob_n, f + i + fixed, nb);
  g_blob_n += nb;
  g_runs_n++;
}

static void record_pip(const uint8_t *f) {
  CHECK(g_fills == 1u && g_texts_n == 5u,
        "the pip closes the controls after five glyph strings");
  check_triple(f, 6u, 0x47u, 0u, g_token[2], &g_accent_a);
  CHECK(f[16u] == 0x51u, "the pip is one pen_rect");
  g_pip_x = lei16(f + 17u);
  g_pip_y = lei16(f + 19u);
  g_pip_w = le16(f + 21u);
  g_pip_h = le16(f + 23u);
  g_pip[0] = f[11u]; g_pip[1] = f[12u]; g_pip[2] = f[13u];
  g_pip[3] = f[15u];
  g_fills++;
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
    CHECK(ops > 0u, "segment %u carries at least one op", (unsigned)g_segments);
    if (codes[0] == 0x47u) {
      if (g_fills == 0u) {
        CHECK(ops == 4u && codes[1] == 0x53u && codes[2] == 0x50u &&
              codes[3] == 0x51u, "the first segment is the wash");
        record_wash(f);
      } else {
        CHECK(ops == 4u && codes[1] == 0x53u && codes[2] == 0x50u &&
              codes[3] == 0x51u, "the pip is fill + exact ink + rect");
        record_pip(f);
      }
    } else if (codes[0] == 0x49u) {
      CHECK(ops == 8u && codes[1] == 0x53u && codes[2] == 0x50u &&
            codes[3] == 0x4Bu && codes[4] == 0x47u && codes[5] == 0x53u &&
            codes[6] == 0x50u && codes[7] == 0x52u,
            "the rim and the medallion ground share one segment");
      record_rim_and_ground(f);
    } else if (codes[0] == 0xC9u) {
      CHECK(ops == 1u, "the sprite closes its own segment");
      record_sprite(f);
    } else if (codes[0] == 0xC5u) {
      CHECK(ops == 1u, "each exact line closes its own segment");
      record_line(f, starts[0]);
    } else if (codes[0] == 0xC8u) {
      CHECK(ops == 1u, "each coverage row closes its own segment");
      if (g_current_text < 0) start_text();
      record_cov(f, starts[0]);
    } else if (codes[0] == 0x84u) {
      size_t k;
      CHECK(g_current_text >= 0, "an intent segment follows its coverage rows");
      record_face(f, starts[0], &g_texts[g_current_text]);
      for (k = 1u; k < ops; k++) {
        CHECK(codes[k] == 0x06u || codes[k] == 0xC2u,
              "the intent segment carries only run intents after its face");
        record_run(f, starts[k], codes[k], &g_texts[g_current_text]);
      }
      finish_text();
    } else {
      CHECK(0, "unexpected first op 0x%02x in segment %u",
            (unsigned)codes[0], (unsigned)g_segments);
    }
    g_segments++;
    off += 2u + n;
  }
  CHECK(off == len && g_segments > 0u, "the whole capture was decoded");
  CHECK(g_fills == 2u, "one wash and one LIKED pip");
  CHECK(g_strokes == 1u && g_rings == 1u && g_discs == 1u && g_sprites == 1u,
        "one rim, one ground disc and one cover sprite");
  CHECK(g_lines_n == 12u, "twelve control lines");
  CHECK(g_texts_n == 6u && g_runs_n >= 6u && g_covs_n > 0u,
        "five glyph strings, one state string and C raster rows");
  CHECK(g_texts[5].face_name_len > 0u, "the state string declares its face");
  printf("CAPTURE segments=%u lines=%u texts=%u runs=%u cov_rows=%u "
         "sprite=%04x/%d,%d,%ux%u/%u/%u/%u/%u\n",
         (unsigned)g_segments, (unsigned)g_lines_n, (unsigned)g_texts_n,
         (unsigned)g_runs_n, (unsigned)g_covs_n, (unsigned)g_sprite_id,
         (int)g_sprite_x, (int)g_sprite_y, (unsigned)g_sprite_w,
         (unsigned)g_sprite_h, (unsigned)g_sprite_angle,
         (unsigned)g_sprite_flags, (unsigned)g_sprite_dither,
         (unsigned)g_sprite_alpha);
}

/* ── pack the interpreted facts ───────────────────────────────────────────── */

static size_t pack_text(const text_fact *t, size_t at) {
  uint32_t k;
  CHECK(at + TEXT_FIXED + t->name_len + t->face_name_len + t->blob_len <=
        INPUT_BYTES, "packed text record fits");
  put8(g_input, at, t->name_len);
  put8(g_input, at + 1u, t->face_font);
  put8(g_input, at + 2u, t->face_flags);
  put16(g_input, at + 3u, t->face_weight);
  put8(g_input, at + 5u, t->face_fallback);
  put8(g_input, at + 6u, t->face_name_len);
  put16(g_input, at + 7u, t->blob_len);
  put16(g_input, at + 9u, t->cov_count);
  put16(g_input, at + 11u, t->run_count);
  put8(g_input, at + 13u, 0u); /* the align fact is carried by each run */
  at += TEXT_FIXED;
  memcpy(g_input + at, t->name, t->name_len);
  at += t->name_len;
  memcpy(g_input + at, t->face_name, t->face_name_len);
  at += t->face_name_len;
  memcpy(g_input + at, g_blob_bytes + t->blob_at, t->blob_len);
  at += t->blob_len;
  for (k = 0u; k < t->cov_count; k++) {
    const cov_fact *c = &g_covs[t->cov_at + k];
    CHECK(at + COV_FIXED + c->n <= INPUT_BYTES, "packed coverage row fits");
    put16(g_input, at, (uint32_t)(uint16_t)c->x);
    put16(g_input, at + 2u, (uint32_t)(uint16_t)c->y);
    put16(g_input, at + 4u, c->w);
    put16(g_input, at + 6u, c->h);
    put16(g_input, at + 8u, c->stride);
    put16(g_input, at + 10u, c->n);
    g_input[at + 12u] = c->r; g_input[at + 13u] = c->g;
    g_input[at + 14u] = c->b; g_input[at + 15u] = c->a;
    memcpy(g_input + at + COV_FIXED, g_cov_bytes + c->at, c->n);
    at += COV_FIXED + c->n;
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
    put8(g_input, at + 10u, r->align);
    put16(g_input, at + 11u, r->blob_at);
    g_input[at + 13u] = r->n;
    at += RUN_FIXED;
  }
  return at;
}

static size_t pack_input(const lk_core *c) {
  size_t at = HEADER_BYTES;
  uint32_t i;
  int pct = 0, charging = 0, battery_known = 0;
  memset(g_input, 0, sizeof(g_input));
  for (i = 0u; i < 3u; i++) {
    g_input[P_FG + i] = g_token[0][i];
    g_input[P_BG + i] = g_token[1][i];
    g_input[P_AC + i] = g_token[2][i];
  }
  put8(g_input, 0u, PLAYING_MAGIC_BYTE);
  put8(g_input, 1u, PLAYING_VERSION_BYTE);
  put8(g_input, P_FACE_LAYER, c->reg.layers[0].visible != 0u ? 1u : 0u);
  put8(g_input, P_ROWS_LAYER, c->reg.layers[1].visible != 0u ? 1u : 0u);
  put8(g_input, P_BAND_LAYER, c->reg.layers[3].visible != 0u ? 1u : 0u);
  put8(g_input, P_SCRIM, lk_scrim_alpha(c) > 0 ? 1u : 0u);
  put8(g_input, P_PLAYING, c->playing != 0u ? 1u : 0u);
  put8(g_input, P_PLAY_TOUCH, c->play_touch);
  put8(g_input, P_VOLUME, (uint32_t)lk_volume(c));
  put8(g_input, P_SEEK, (uint32_t)lk_seek(c));
  battery_known = lk_battery(c, &pct, &charging);
  put8(g_input, P_BATTERY_KNOWN, battery_known != 0 ? 1u : 0u);
  put8(g_input, P_BATTERY_PCT, (uint32_t)(pct < 0 ? 0 : pct));
  put8(g_input, P_CHARGING, charging != 0 ? 1u : 0u);
  put8(g_input, P_FLASH, (uint32_t)c->flash_ticks);
  put8(g_input, P_WASH_A, g_wash_a);
  put8(g_input, P_RIM_A, g_rim_a);
  put8(g_input, P_GROUND_A, g_ground_a);
  put8(g_input, P_ACCENT_A, g_accent_a);
  put8(g_input, P_INK_A, g_ink_a);
  put8(g_input, P_RIM_W, g_rim_w);
  put16(g_input, P_RIM_R, g_rim_r);
  put16(g_input, P_DISC_R, g_disc_r);
  puti16(g_input, P_CX, g_cx);
  puti16(g_input, P_CY, g_cy);
  puti16(g_input, P_PIP_X, g_pip_x);
  puti16(g_input, P_PIP_Y, g_pip_y);
  put16(g_input, P_PIP_W, g_pip_w);
  put16(g_input, P_PIP_H, g_pip_h);
  for (i = 0u; i < 4u; i++) g_input[P_PIP + i] = g_pip[i];
  put16(g_input, P_SPRITE_ID, g_sprite_id);
  puti16(g_input, P_SPRITE_X, g_sprite_x);
  puti16(g_input, P_SPRITE_Y, g_sprite_y);
  put16(g_input, P_SPRITE_W, g_sprite_w);
  put16(g_input, P_SPRITE_H, g_sprite_h);
  put16(g_input, P_SPRITE_ANGLE, g_sprite_angle);
  put8(g_input, P_SPRITE_FLAGS, g_sprite_flags);
  put8(g_input, P_SPRITE_DITHER, g_sprite_dither);
  put8(g_input, P_SPRITE_ALPHA, g_sprite_alpha);
  put8(g_input, P_LINES, g_lines_n);
  put8(g_input, P_TEXTS, g_texts_n);
  for (i = 0u; i < g_lines_n; i++) {
    const line_fact *l = &g_lines[i];
    put16(g_input, at, (uint32_t)(uint16_t)l->x0);
    put16(g_input, at + 2u, (uint32_t)(uint16_t)l->y0);
    put16(g_input, at + 4u, (uint32_t)(uint16_t)l->x1);
    put16(g_input, at + 6u, (uint32_t)(uint16_t)l->y1);
    g_input[at + 8u] = l->r; g_input[at + 9u] = l->g;
    g_input[at + 10u] = l->b; g_input[at + 11u] = l->a;
    at += LINE_FIXED;
  }
  for (i = 0u; i < g_texts_n; i++) at = pack_text(&g_texts[i], at);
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
  g_lines_n = g_covs_n = g_runs_n = g_texts_n = 0u;
  g_blob_n = g_cov_n = 0u;
  g_current_text = -1;
  g_fills = g_strokes = g_rings = g_discs = g_sprites = g_segments = 0u;
  g_wash_a = g_rim_a = g_ground_a = g_accent_a = g_ink_a = 0u;
  g_rim_w = 0u;
  g_rim_r = g_disc_r = g_cx = g_cy = 0u;
  g_pip_x = g_pip_y = 0;
  g_pip_w = g_pip_h = 0u;
  memset(g_pip, 0, sizeof(g_pip));
  memset(g_token, 0, sizeof(g_token));
  g_sprite_id = g_sprite_w = g_sprite_h = g_sprite_angle = 0u;
  g_sprite_x = g_sprite_y = 0;
  g_sprite_flags = g_sprite_dither = g_sprite_alpha = 0u;
  /* The divider check needs the expected accent alpha before the pip segment
   * is interpreted: the line facts are packed ahead of the pip in the C frame. */
  g_accent_a = (uint8_t)LEAFOS_STYLE_ACCENT_ALPHA;
}

static void make_case(const char *dir) {
  lk_core *c;
  char inputs_path[1024], ops_path[1024];
  size_t n, in_n;
  memset(g_arena, 0, sizeof(g_arena));
  memset(g_capture, 0, sizeof(g_capture));
  reset_facts();
  cover_fill();
  font_build();

  c = lk_init(g_arena, sizeof(g_arena), 0);
  CHECK(c != 0, "the core inits");
  if (c == 0) return;
  lk_screen_request(c, (uint8_t)LK_SCREEN_PLAYING);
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
  c->reg.layers[0].visible = 1u;
  c->reg.layers[1].visible = 1u;
  c->reg.layers[2].visible = 1u;
  c->reg.layers[3].visible = 0u; /* no status band in this fixture */
  c->scrim_touch = 0u;           /* no touch scrim */
  c->playing = 1;
  c->volume = 128;
  c->seek = 64;
  c->flash_ticks = LK_FLASH_TICKS;
  c->play_touch = (uint8_t)LK_PLAYING_PLAY;
  lk_queue_set_repeat(c, 1);
  CHECK(lk_record_bind(c, 0) == 0, "the transport names record 0");
  CHECK(lk_liked_toggle(c, 0) == 0, "record 0 is liked, so the pip draws");
  CHECK(lk_playing_scrub(c) == 0, "no scrub window, so no CD verb is in scope");

  /* THE CALLER-OWNED STORE: the cover's RGB444 snapshot goes here, never
   * through the page fact record and never through the AssemblyScript module. */
  gfx_res_init(&g_res_store);
  CHECK(lk_sketch_res_store(c, &g_res_store) == GFX_OP_OK,
        "the fixture installs its own resource store");
  lk_cover_bind(c, g_cover, 240, 240);
  lk_text_bind_metrics(c, &g_font);
  CHECK(c->text_metrics == &g_font, "the state face binds");
  CHECK(lk_text_bind_atlas(c, g_atlas, ATLAS_W, ATLAS_H) != 0,
        "the state atlas binds");
  CHECK(lk_sketch_capture_set(c, g_capture, sizeof(g_capture)) == GFX_OP_OK,
        "the capture door installs at a segment boundary");
  lk_playing_draw(c); /* the REAL page; no painter reimplemented here */
  n = lk_sketch_capture_len(c);
  CHECK(n != 0u && n < CAPTURE_BYTES, "the page closed captured segments: %u B",
        (unsigned)n);
  CHECK(lk_sketch_capture_overflow(c) == 0, "the capture door did not overflow");
  decode_capture(g_capture, n);

  in_n = pack_input(c);
  path(inputs_path, sizeof(inputs_path), dir, "inputs0.bin");
  path(ops_path, sizeof(ops_path), dir, "c_ops0.bin");
  write_file(inputs_path, g_input, in_n);
  write_file(ops_path, g_capture, n);
  printf("FIXTURE case=0 inputs=%u c_ops=%u lines=%u texts=%u runs=%u "
         "cov_rows=%u\n",
         (unsigned)in_n, (unsigned)n, (unsigned)g_lines_n,
         (unsigned)g_texts_n, (unsigned)g_runs_n, (unsigned)g_covs_n);
}

/* ── verify mode: the caller's store holds the real RGB444 art ──────────── */

static void seed_resource_store(lk_core *c) {
  const uint16_t id = MED_RES_ID;
  const uint16_t side = (uint16_t)(2u * LK_MEDALLION_R);
  const uint32_t bytes = (uint32_t)side * (uint32_t)side * 2u;
  const uint8_t *snap = lk_med_small(c);
  uint32_t row;
  const char *why;
  gfx_res_init(&g_res_store);
  gfx_res_evict(&g_res_store, id);
  why = gfx_res_declare(&g_res_store, id, GFX_RES_KIND_IMAGE, 0, side, side,
                        GFX_RES_FMT_RGB444, bytes);
  CHECK(why == 0, "the snapshot declares: %s", why ? why : "ok");
  for (row = 0u; row < (uint32_t)side; row++) {
    why = gfx_res_chunk(&g_res_store, id, row * (uint32_t)side * 2u,
                        snap + (size_t)row * (size_t)side * 2u,
                        (uint16_t)((uint32_t)side * 2u));
    if (why != 0) break;
  }
  CHECK(why == 0, "the snapshot streams: %s", why ? why : "ok");
  why = gfx_res_commit(&g_res_store, id, 0u);
  CHECK(why == 0, "the snapshot commits: %s", why ? why : "ok");
}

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
  lk_cover_bind(c, g_cover, 240, 240);
  seed_resource_store(c);
  while (off + 2u <= len) {
    size_t n = (size_t)stream[off] | ((size_t)stream[off + 1u] << 8);
    gfx_exec_result r;
    if (n == 0u || off + 2u + n > len) {
      CHECK(0, "malformed capture stream at %u", (unsigned)off);
      break;
    }
    r = gfx_exec_frame_res(&c->cc, &g_res_store, stream + off + 2u, n);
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
  cover_fill();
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
      printf("usage: test_as_playing verify <dir> <case>\n");
      return 2;
    }
    verify(argv[2], (uint32_t)strtoul(argv[3], 0, 10));
    return g_failures == 0 ? 0 : 1;
  }
  if (argc >= 2 && strcmp(argv[1], "dump") == 0) {
    if (argc < 4) {
      printf("usage: test_as_playing dump <dir> <case>\n");
      return 2;
    }
    dump(argv[2], (uint32_t)strtoul(argv[3], 0, 10));
    return 0;
  }
  if (argc < 2) {
    printf("usage: test_as_playing <dir>\n");
    return 2;
  }
  make_case(argv[1]);
  return g_failures == 0 ? 0 : 1;
}
