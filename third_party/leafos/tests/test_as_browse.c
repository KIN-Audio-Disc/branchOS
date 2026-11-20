/* test_as_browse.c — the fixture writer, wire oracle and replay verifier for
 * the BROWSE page-fact parity gate.
 *
 * WRITE MODE (default): `test_as_browse <dir>` mounts the PINNED catalog pack
 * through the same pica path and path macro as test_pack_bind.c, binds the
 * same sepia metrics + atlas, fixes the registry tokens and both menu gates,
 * sets the browse cursor and a zero filter, leaves layers[3] and scrim_touch
 * at zero, and drives the REAL C page — lk_browse_page_draw, not a painter
 * copied here. lk_sketch_capture_set records its closed segments. The binary
 * INTERPRETS those segments into PAGE FACTS: token channels and pen alphas,
 * every scaled image fact (resource id, box, flags, dither, alpha) for the ten
 * side covers and their floor reflections, the dim shadow ellipse, the
 * medallion's committed id/footprint, its clipped reflected foot, and any
 * placeholder/outline rects and caption coverage/face/run facts. No RGB444
 * payload, opcode, frame header, CRC or segment boundary is packed. A separate
 * seed file names the release whose tile the caller streams into its own store
 * before each replayed segment; that host-side evidence never enters AS.
 *
 * VERIFY MODE: `test_as_browse verify <dir> <case>` compares C and AS op
 * streams byte for byte, seeds the same caller-owned store for both and
 * replays them through gfx_exec_frame_res before comparing lk_frame_hash.
 *
 * DUMP MODE is a diagnostic, never part of a gate.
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
#include "leafos_coverflow.h"
#include "leafos_pack.h"
#include "leafos_sketch.h"
#include "leafos_styles.h"
#include "screens/table.h"   /* lk_browse_page_draw, the real page hook */

#define SEPIA_METRICS_IMPLEMENT 1
#include "sepia_metrics.h"

#define CAPTURE_BYTES 262144u
#define INPUT_BYTES 262144u
#define HEADER_BYTES 40u
#define IMAGE_FIXED 14u
#define ELLIPSE_FIXED 12u
#define SPRITE_FIXED 17u
#define RECT_FIXED 14u
#define TEXT_FIXED 14u
#define COV_FIXED 16u
#define RUN_FIXED 14u
#define MAX_SIDE_IMAGES 32u
#define MAX_SPRITES 4u
#define MAX_RECTS 16u
#define MAX_TEXTS 8u
#define MAX_COVS 2048u
#define MAX_RUNS 128u
#define MAX_NAME 16u
#define MAX_FACE_NAME 64u
#define MAX_BLOB_BYTES 32768u
#define MAX_SEED 512u

/* The packed fact layout, mirrored in as/screens/browse/state.ts. */
enum {
  P_MAGIC = 0u, P_VERSION = 1u, P_MENU_LAYER = 2u, P_MENU_POLAR = 3u,
  P_MOUNTED = 4u, P_FILTER = 5u, P_SIDE_IMAGES = 6u, P_MEDALLION_EMIT = 7u,
  P_SPRITES = 8u, P_RECTS = 9u, P_TEXTS = 10u, P_ELLIPSE = 11u,
  P_CURSOR = 12u, P_COUNT = 16u, P_FG = 20u, P_BG = 23u, P_AC = 26u,
  P_WASH_A = 29u, P_DIM_A = 30u, P_ACCENT_A = 31u, P_GROUND_A = 32u
};
#define BROWSE_MAGIC_BYTE 0x58u
#define BROWSE_VERSION_BYTE 1u
#define MED_RES_ID 0xE000u
#define TILE_RES_ID 0xE001u

#ifndef LEAFOS_SRCDIR
#define LEAFOS_SRCDIR "."
#endif
#ifndef LEAFOS_KIN_ENGINES_DIR_BUILD
#define LEAFOS_KIN_ENGINES_DIR_BUILD LEAFOS_SRCDIR "/third_party/kin-engines"
#endif
#define PACK_PATH LEAFOS_KIN_ENGINES_DIR_BUILD "/pica/fixtures/catalog.seed.pack"
#define FONT_DIR LEAFOS_SRCDIR "/fonts/ppneuemontreal-book"
#define PACK_BYTES_EXPECTED 676888u
#define PACK_RELEASES_EXPECTED 10u
#define BROWSE_CURSOR 1

typedef struct {
  uint16_t res;
  int16_t x, y;
  uint16_t w, h;
  uint8_t flags, dither, alpha, pad;
} image_fact;

typedef struct {
  int16_t cx, cy;
  uint16_t rx, ry;
  uint8_t r, g, b, a;
} ellipse_fact;

typedef struct {
  uint16_t id;
  int16_t x, y;
  uint16_t w, h, angle;
  uint8_t flags, dither, alpha, emit;
} sprite_fact;

typedef struct {
  uint8_t kind;
  int16_t x, y;
  uint16_t w, h;
  uint8_t weight;
  uint8_t r, g, b, a;
} rect_fact;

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
static uint8_t g_pack[PACK_BYTES_EXPECTED + 4096u];
static uint8_t g_atlas[232u * 232u * 3u];
static uint8_t g_tile[2u * 52u * 52u];
static uint8_t g_cov_bytes[INPUT_BYTES];
static uint8_t g_blob_bytes[MAX_BLOB_BYTES];
static uint8_t g_seed[MAX_SEED]; /* one release id per captured segment */
static gfx_res_store g_res_store;
static uint32_t g_pack_len;

static image_fact g_sides[MAX_SIDE_IMAGES];
static ellipse_fact g_ellipse;
static image_fact g_med_reflect;
static sprite_fact g_sprites[MAX_SPRITES];
static rect_fact g_rects[MAX_RECTS];
static cov_fact g_covs[MAX_COVS];
static run_fact g_runs[MAX_RUNS];
static text_fact g_texts[MAX_TEXTS];
static uint32_t g_sides_n, g_sprites_n, g_rects_n;
static uint32_t g_covs_n, g_runs_n, g_texts_n;
static uint32_t g_blob_n, g_cov_n;
static int32_t g_current_text = -1;
static uint8_t g_token[3][3];
static uint8_t g_wash[4], g_dim[4];
static uint8_t g_menu_layer, g_menu_polar, g_mounted, g_filter;
static int32_t g_cursor, g_count;
static uint32_t g_ellipse_n, g_med_reflect_n, g_segments;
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
  if (n > 0u && dir[n - 1u] == '/') n--;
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
static void puti16(uint8_t *b, size_t off, int32_t v) { put16(b, off, (uint32_t)(uint16_t)v); }
static void puti32(uint8_t *b, size_t off, int32_t v) { put16(b, off, (uint32_t)v); put16(b, off + 2u, (uint32_t)v >> 16); }
static uint16_t le16(const uint8_t *b) { return (uint16_t)((uint16_t)b[0] | ((uint16_t)b[1] << 8)); }
static int16_t lei16(const uint8_t *b) { return (int16_t)le16(b); }

static size_t read_file(const char *name, uint8_t *dst, size_t cap) {
  FILE *f = fopen(name, "rb");
  size_t n;
  if (f == 0) { CHECK(0, "cannot open %s", name); return 0u; }
  n = fread(dst, 1u, cap, f);
  if (ferror(f)) CHECK(0, "reading %s", name);
  fclose(f);
  return n;
}

static int write_file(const char *name, const uint8_t *src, size_t n) {
  FILE *f = fopen(name, "wb");
  if (f == 0) { CHECK(0, "cannot write %s", name); return 0; }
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
                    ((uint16_t)(b >> 3)));
}

static int load_pack(void) {
  FILE *f;
  size_t n;
  if (g_pack_len != 0u) return 1;
  f = fopen(PACK_PATH, "rb");
  if (f == 0) { printf("CHECK FAILED: cannot open %s\n", PACK_PATH); return 0; }
  n = fread(g_pack, 1u, sizeof(g_pack), f);
  fclose(f);
  g_pack_len = (uint32_t)n;
  return n == PACK_BYTES_EXPECTED ? 1 : 0;
}

static int load_atlas(void) {
  FILE *f = fopen(FONT_DIR "/atlas.rgb", "rb");
  size_t n;
  if (f == 0) { CHECK(0, "cannot open %s", FONT_DIR "/atlas.rgb"); return 0; }
  n = fread(g_atlas, 1u, sizeof(g_atlas), f);
  fclose(f);
  return n == sizeof(g_atlas) ? 1 : 0;
}

static void bind_face(lk_core *c) {
  lk_text_bind_metrics(c, &sepia_font_ppneuemontreal_book);
  CHECK(lk_text_bind_atlas(c, g_atlas, 232, 232) != 0, "the caption atlas binds");
}

static void set_core(lk_core *c) {
  lk_screen_request(c, (uint8_t)LK_SCREEN_BROWSE);
  c->reg.tokens.fg_r = 238u; c->reg.tokens.fg_g = 238u; c->reg.tokens.fg_b = 242u;
  c->reg.tokens.bg_r = 16u;  c->reg.tokens.bg_g = 20u;  c->reg.tokens.bg_b = 32u;
  c->reg.tokens.ac_r = 80u;  c->reg.tokens.ac_g = 140u; c->reg.tokens.ac_b = 255u;
  g_token[0][0] = c->reg.tokens.fg_r; g_token[0][1] = c->reg.tokens.fg_g;
  g_token[0][2] = c->reg.tokens.fg_b;
  g_token[1][0] = c->reg.tokens.bg_r; g_token[1][1] = c->reg.tokens.bg_g;
  g_token[1][2] = c->reg.tokens.bg_b;
  g_token[2][0] = c->reg.tokens.ac_r; g_token[2][1] = c->reg.tokens.ac_g;
  g_token[2][2] = c->reg.tokens.ac_b;
  c->reg.layers[2].visible = 1u;
  c->reg.layers[3].visible = 0u; /* no status band in this fixture */
  c->scrim_touch = 0u;           /* no touch scrim */
  c->menu_polar = 1u;
  lk_browse_set(&c->browse, BROWSE_CURSOR);
  lk_browse_filter_set(&c->browse, 0);
  c->reg.crate.selected = BROWSE_CURSOR;
  CHECK(lk_pack_mount(c, g_pack, g_pack_len) == LK_PACK_OK, "the pinned pack mounts");
  bind_face(c);
  g_menu_layer = c->reg.layers[2].visible != 0u ? 1u : 0u;
  g_menu_polar = c->menu_polar != 0u ? 1u : 0u;
  g_mounted = lk_pack_mounted(c) != 0 ? 1u : 0u;
  g_filter = lk_browse_filter(&c->browse) != 0 ? 1u : 0u;
  g_cursor = lk_browse_cursor(&c->browse);
  g_count = lk_pack_release_count(c);
  CHECK((int)g_count == (int)PACK_RELEASES_EXPECTED, "the fixture has ten releases");
}

static void reset_facts(void) {
  memset(g_sides, 0, sizeof(g_sides));
  memset(&g_ellipse, 0, sizeof(g_ellipse));
  memset(&g_med_reflect, 0, sizeof(g_med_reflect));
  memset(g_sprites, 0, sizeof(g_sprites));
  memset(g_rects, 0, sizeof(g_rects));
  memset(g_covs, 0, sizeof(g_covs));
  memset(g_runs, 0, sizeof(g_runs));
  memset(g_texts, 0, sizeof(g_texts));
  memset(g_seed, 255, sizeof(g_seed));
  memset(g_wash, 0, sizeof(g_wash));
  memset(g_dim, 0, sizeof(g_dim));
  memset(g_token, 0, sizeof(g_token));
  g_sides_n = g_sprites_n = g_rects_n = 0u;
  g_covs_n = g_runs_n = g_texts_n = 0u;
  g_blob_n = g_cov_n = 0u;
  g_ellipse_n = g_med_reflect_n = g_segments = 0u;
  g_current_text = -1;
}

/* ── capture → structured facts ─────────────────────────────────────────── */

static size_t op_len(const uint8_t *f, size_t i, size_t n) {
  uint8_t op = f[i];
  size_t extra;
  switch (op) {
  case 0x00: case 0x45: case 0x46: case 0x48: case 0x4a: return 1u;
  case 0x50: return 2u;
  case 0x01: case 0x47: case 0x83: return 3u;
  case 0x49: return 4u;
  case 0x53: return 5u;
  case 0x4b: case 0x52: return 7u;
  case 0x82: return 7u;
  case 0x06: extra = f[i + 9u]; return 10u + extra;
  case 0x84: extra = f[i + 6u]; return 7u + extra;
  case 0xc8: extra = le16(f + i + 11u); return 17u + extra;
  default: break;
  }
  if (op == 0x04 || op == 0x4d || op == 0x51 || op == 0xc7) return 9u;
  if (op == 0x02 || op == 0x4c) return 11u;
  if (op == 0x03 || op == 0x05 || op == 0x07 || op == 0xc3) return 12u;
  if (op == 0x80) return 14u;
  if (op == 0x81) return 9u + le16(f + i + 7u);
  if (op == 0xc5 || op == 0xca || op == 0xc6) return 14u;
  if (op == 0xc9) return 16u;
  CHECK(0, "unexpected opcode 0x%02x in the C capture", (unsigned)op);
  return n + 1u;
}

static void check_triple(const uint8_t *f, size_t i, uint8_t op,
                         const uint8_t *token, uint8_t *out) {
  CHECK(f[i] == op && f[i + 3u] == 0x53u && f[i + 8u] == 0x50u,
        "the pen emits enable, exact channels, alpha");
  CHECK(le16(f + i + 1u) == token_rgb565(token[0], token[1], token[2]),
        "the enable colour is the lossy view of the token");
  CHECK(f[i + 4u] == 0u && f[i + 5u] == token[0] &&
        f[i + 6u] == token[1] && f[i + 7u] == token[2],
        "the exact channels are the registry token's");
  out[0] = token[0]; out[1] = token[1]; out[2] = token[2];
  out[3] = f[i + 9u];
}

static void record_wash(const uint8_t *f) {
  check_triple(f, 6u, 0x47u, g_token[1], g_wash);
  CHECK(g_wash[3] == 255u, "the wash is opaque");
  CHECK(f[16u] == 0x51u && lei16(f + 17u) == 0 && lei16(f + 19u) == 0 &&
        le16(f + 21u) == 240u && le16(f + 23u) == 240u,
        "the wash is one pen_rect over the whole panel");
}

static void record_ellipse(const uint8_t *f, size_t i) {
  CHECK(g_ellipse_n == 0u, "one dim ground ellipse in this fixture");
  check_triple(f, i, 0x47u, g_token[2], g_dim);
  CHECK(f[i + 10u] == 0x4du, "the ground is one pen ellipse");
  g_ellipse.cx = lei16(f + i + 11u);
  g_ellipse.cy = lei16(f + i + 13u);
  g_ellipse.rx = le16(f + i + 15u);
  g_ellipse.ry = le16(f + i + 17u);
  g_ellipse.r = g_dim[0]; g_ellipse.g = g_dim[1];
  g_ellipse.b = g_dim[2]; g_ellipse.a = g_dim[3];
  g_ellipse_n = 1u;
}

static void record_image(const uint8_t *f, size_t i) {
  image_fact *out;
  int32_t idx;
  if (g_med_reflect_n == 0u && (f[i + 11u] & GFX_IMAGE_FLAG_CLIP_REFLECT) != 0u) {
    out = &g_med_reflect;
    g_med_reflect_n = 1u;
    idx = g_cursor;
  } else {
    if (g_sides_n >= MAX_SIDE_IMAGES) { CHECK(0, "side image capacity"); return; }
    out = &g_sides[g_sides_n++];
    {
      static const uint16_t widths[5] = { 44u, 35u, 28u, 22u, 17u };
      static const uint8_t alphas[5] = { 210u, 180u, 150u, 120u, 90u };
      int32_t dist = -1, d, dir;
      for (d = 0; d < 5; d++) if (le16(f + i + 7u) == widths[d]) dist = d + 1;
      CHECK(dist > 0, "a side image has one of the five falloff widths");
      if (dist < 0) dist = 1;
      CHECK(f[i + 13u] == alphas[dist - 1], "a side image carries the table alpha");
      dir = lei16(f + i + 3u) < LK_COVERFLOW_CX ? -1 : 1;
      idx = lk_coverflow_index_at(g_cursor, dir * dist, g_count);
    }
  }
  out->res = le16(f + i + 1u);
  out->x = lei16(f + i + 3u);
  out->y = lei16(f + i + 5u);
  out->w = le16(f + i + 7u);
  out->h = le16(f + i + 9u);
  out->flags = f[i + 11u];
  out->dither = f[i + 12u];
  out->alpha = f[i + 13u];
  out->pad = 0u;
  CHECK(out->res == TILE_RES_ID, "the tile names the committed 0xE001 LOD");
  CHECK(out->dither == GFX_IMAGE_DITHER_ORDERED, "photographic art takes ordered dither");
  CHECK(idx >= 0 && idx < g_count, "the seeded release is in range");
  g_seed[g_segments] = (uint8_t)idx;
}

static void record_sprite(const uint8_t *f, size_t i) {
  sprite_fact *out;
  if (g_sprites_n >= MAX_SPRITES) { CHECK(0, "sprite capacity"); return; }
  out = &g_sprites[g_sprites_n++];
  out->id = le16(f + i + 1u);
  out->x = lei16(f + i + 3u);
  out->y = lei16(f + i + 5u);
  out->w = le16(f + i + 7u);
  out->h = le16(f + i + 9u);
  out->angle = le16(f + i + 11u);
  out->flags = f[i + 13u];
  out->dither = f[i + 14u];
  out->alpha = f[i + 15u];
  out->emit = 1u;
  g_seed[g_segments] = 254u; /* restream the snapshot before this segment */
}

/* C's 128 px centre is a direct rotation walk (r 64 is not the snapshot's
 * 88 px radius), so the captured stream carries no 0xC9. The medallion fact is
 * still packed — id, footprint, angle, dither, alpha — with emit == 0: the AS
 * page keeps the fact but must not invent a byte the C page never writes. */
static void arm_medallion_fact(lk_core *c) {
  sprite_fact *sp;
  int32_t ang;
  if (g_sprites_n != 0u || lk_pack_medallion_ready(c) == 0) return;
  if (g_sprites_n >= MAX_SPRITES) { CHECK(0, "sprite capacity"); return; }
  sp = &g_sprites[g_sprites_n++];
  sp->id = (uint16_t)MED_RES_ID;
  sp->x = (int16_t)(LK_COVERFLOW_CX - LK_COVERFLOW_CENTER_R);
  sp->y = (int16_t)(LK_COVERFLOW_CY - LK_COVERFLOW_CENTER_R);
  sp->w = (uint16_t)LK_COVERFLOW_CENTER_D;
  sp->h = (uint16_t)LK_COVERFLOW_CENTER_D;
  ang = lk_medallion_angle(c);
  sp->angle = (uint16_t)(ang == 0 ? 1 : ang);
  sp->flags = 0u;
  sp->dither = GFX_SPRITE_DITHER_ORDERED;
  sp->alpha = 255u;
  sp->emit = 0u;
}

static void record_rect(const uint8_t *f, size_t i, uint8_t op) {
  rect_fact *out;
  if (g_rects_n >= MAX_RECTS) { CHECK(0, "rect capacity"); return; }
  out = &g_rects[g_rects_n++];
  out->kind = (op == 0x51u) ? 0u : 1u;
  out->x = lei16(f + i + 1u);
  out->y = lei16(f + i + 3u);
  out->w = le16(f + i + 5u);
  out->h = le16(f + i + 7u);
  out->weight = (op == 0x51u) ? 0u : f[i + 9u];
  out->r = g_dim[0]; out->g = g_dim[1]; out->b = g_dim[2]; out->a = g_dim[3];
}

static void start_text(void) {
  text_fact *out;
  uint32_t t = g_texts_n;
  if (t >= MAX_TEXTS) { CHECK(0, "text-record capacity"); return; }
  out = &g_texts[t];
  memset(out, 0, sizeof(*out));
  snprintf(out->name, sizeof(out->name), "CAPTION%u", (unsigned)t);
  out->name_len = (uint8_t)strlen(out->name);
  out->blob_at = g_blob_n;
  out->cov_at = g_covs_n;
  out->run_at = g_runs_n;
  g_current_text = (int32_t)t;
  g_texts_n++;
}

static void finish_text(void) {
  text_fact *out;
  if (g_current_text < 0) { CHECK(0, "an intent segment needs an open caption"); return; }
  out = &g_texts[g_current_text];
  out->blob_len = g_blob_n - out->blob_at;
  out->cov_count = g_covs_n - out->cov_at;
  out->run_count = g_runs_n - out->run_at;
  g_current_text = -1;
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
  out->x = lei16(f + i + 1u); out->y = lei16(f + i + 3u);
  out->w = le16(f + i + 5u); out->h = le16(f + i + 7u);
  out->stride = le16(f + i + 9u); out->n = nb;
  out->r = f[i + 13u]; out->g = f[i + 14u];
  out->b = f[i + 15u]; out->a = f[i + 16u];
  out->at = g_cov_n;
  memcpy(g_cov_bytes + g_cov_n, f + i + 17u, nb);
  g_cov_n += nb;
  g_covs_n++;
}

static void record_face(const uint8_t *f, size_t i, text_fact *text) {
  uint8_t nb = f[i + 6u];
  if (nb == 0u || nb > MAX_FACE_NAME) { CHECK(0, "face name capacity"); return; }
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
          text->face_fallback == f[i + 5u] && text->face_name_len == nb &&
          memcmp(text->face_name, f + i + 7u, nb) == 0,
          "one caption declares the same face in every intent segment");
  }
}

static void record_run(const uint8_t *f, size_t i, uint8_t op, text_fact *text) {
  size_t fixed = (op == 0x06u) ? 10u : 12u;
  uint8_t nb = f[i + fixed - 1u];
  run_fact *out;
  if (g_runs_n >= MAX_RUNS || g_blob_n + nb > MAX_BLOB_BYTES) {
    CHECK(0, "run-fact capacity");
    return;
  }
  out = &g_runs[g_runs_n];
  out->x = lei16(f + i + 1u); out->y = lei16(f + i + 3u);
  out->font = f[i + 5u]; out->size = f[i + 6u];
  out->colour = le16(f + i + 7u);
  out->angle = (op == 0xc2u) ? lei16(f + i + 9u) : 0;
  out->align = 0u;
  out->blob_at = (uint16_t)(g_blob_n - text->blob_at);
  out->n = nb;
  memcpy(g_blob_bytes + g_blob_n, f + i + fixed, nb);
  g_blob_n += nb;
  g_runs_n++;
}

static void decode_capture(const uint8_t *buf, size_t len) {
  size_t off = 0u;
  while (off + 2u <= len) {
    size_t n = (size_t)buf[off] | ((size_t)buf[off + 1u] << 8);
    const uint8_t *f;
    size_t i, ops = 0u;
    if (n < 9u || off + 2u + n > len || g_segments >= MAX_SEED) {
      CHECK(0, "malformed capture segment at %u", (unsigned)off);
      return;
    }
    f = buf + off + 2u;
    CHECK(f[0] == 2u && f[1] == (uint8_t)g_segments,
          "the captured frame carries version 2 and seq %u", (unsigned)g_segments);
    i = 6u;
    while (i < n && f[i] != 0u && ops < 128u) {
      size_t used = op_len(f, i, n);
      if (used == 0u || i + used > n) {
        CHECK(0, "op decode overran segment %u", (unsigned)g_segments);
        return;
      }
      i += used;
      ops++;
    }
    CHECK(i + 3u == n && f[i] == 0u, "segment %u ends with one END_FRAME",
          (unsigned)g_segments);
    CHECK(ops > 0u, "segment %u carries an op", (unsigned)g_segments);
    if (g_segments == 0u) {
      CHECK(ops == 4u && f[6u] == 0x47u && f[9u] == 0x53u &&
            f[14u] == 0x50u && f[16u] == 0x51u, "the first segment is the wash");
      record_wash(f);
    } else if (f[6u] == 0xcau) {
      CHECK(ops == 1u, "each scaled image closes its own segment");
      record_image(f, 6u);
    } else if (f[6u] == 0x47u && ops == 4u && f[16u] == 0x4du) {
      record_ellipse(f, 6u);
    } else if (f[6u] == 0xc9u) {
      CHECK(ops == 1u, "a sprite closes its own segment");
      record_sprite(f, 6u);
    } else if (f[6u] == 0x51u || f[6u] == 0xc6u) {
      record_rect(f, 6u, f[6u]);
    } else if (f[6u] == 0xc8u) {
      CHECK(ops == 1u, "each C coverage row closes its own segment");
      record_cov(f, 6u);
    } else if (f[6u] == 0x84u) {
      CHECK(g_current_text >= 0, "an intent segment follows its coverage rows");
      record_face(f, 6u, &g_texts[g_current_text]);
      {
        size_t at = 6u + 7u + f[6u + 6u];
        while (at < n && f[at] != 0u) {
          uint8_t op = f[at];
          CHECK(op == 0x06u || op == 0xc2u, "only run intents follow a face");
          record_run(f, at, op, &g_texts[g_current_text]);
          at += (op == 0x06u) ? 10u + f[at + 9u] : 12u + f[at + 11u];
        }
      }
      finish_text();
    } else {
      CHECK(0, "unexpected first op 0x%02x in segment %u",
            (unsigned)f[6u], (unsigned)g_segments);
    }
    g_segments++;
    off += 2u + n;
  }
  CHECK(off == len, "the whole capture was decoded");
  CHECK(g_wash[3] == 255u, "a wash fact was captured");
  CHECK(g_ellipse_n == 1u && g_med_reflect_n == 1u,
        "one shadow ellipse and one clipped centre reflection");
  CHECK(g_sides_n > 0u && (g_sides_n & 1u) == 0u,
        "side covers are captured as tile + reflection pairs");
  CHECK((g_sides_n / 2u) == (uint32_t)PACK_RELEASES_EXPECTED,
        "all ten releases contribute a side cover");
  CHECK(g_rects_n == 0u && g_texts_n == 0u,
        "the mounted centre is the medallion: no placeholder or caption facts");
}

/* ── pack the interpreted facts ─────────────────────────────────────────── */

static size_t pack_image(uint8_t *b, size_t at, const image_fact *im) {
  put16(b, at, im->res);
  puti16(b, at + 2u, im->x); puti16(b, at + 4u, im->y);
  put16(b, at + 6u, im->w); put16(b, at + 8u, im->h);
  b[at + 10u] = im->flags; b[at + 11u] = im->dither;
  b[at + 12u] = im->alpha; b[at + 13u] = 0u;
  return at + IMAGE_FIXED;
}

static size_t pack_text(const text_fact *t, size_t at) {
  uint32_t k;
  CHECK(at + TEXT_FIXED + t->name_len + t->face_name_len + t->blob_len <= INPUT_BYTES,
        "packed caption fits");
  memset(g_input + at, 0, TEXT_FIXED);
  g_input[at] = t->name_len;
  g_input[at + 1u] = t->face_font;
  g_input[at + 2u] = t->face_flags;
  put16(g_input, at + 3u, t->face_weight);
  g_input[at + 5u] = t->face_fallback;
  g_input[at + 6u] = t->face_name_len;
  put16(g_input, at + 7u, t->blob_len);
  put16(g_input, at + 9u, t->cov_count);
  put16(g_input, at + 11u, t->run_count);
  at += TEXT_FIXED;
  memcpy(g_input + at, t->name, t->name_len); at += t->name_len;
  memcpy(g_input + at, t->face_name, t->face_name_len); at += t->face_name_len;
  memcpy(g_input + at, g_blob_bytes + t->blob_at, t->blob_len); at += t->blob_len;
  for (k = 0u; k < t->cov_count; k++) {
    const cov_fact *c = &g_covs[t->cov_at + k];
    CHECK(at + COV_FIXED + c->n <= INPUT_BYTES, "packed coverage fits");
    puti16(g_input, at, c->x); puti16(g_input, at + 2u, c->y);
    put16(g_input, at + 4u, c->w); put16(g_input, at + 6u, c->h);
    put16(g_input, at + 8u, c->stride); put16(g_input, at + 10u, c->n);
    g_input[at + 12u] = c->r; g_input[at + 13u] = c->g;
    g_input[at + 14u] = c->b; g_input[at + 15u] = c->a;
    memcpy(g_input + at + COV_FIXED, g_cov_bytes + c->at, c->n);
    at += COV_FIXED + c->n;
  }
  for (k = 0u; k < t->run_count; k++) {
    const run_fact *r = &g_runs[t->run_at + k];
    puti16(g_input, at, r->x); puti16(g_input, at + 2u, r->y);
    g_input[at + 4u] = r->font; g_input[at + 5u] = r->size;
    put16(g_input, at + 6u, r->colour);
    puti16(g_input, at + 8u, r->angle);
    g_input[at + 10u] = r->align;
    put16(g_input, at + 11u, r->blob_at);
    g_input[at + 13u] = r->n;
    at += RUN_FIXED;
  }
  return at;
}

static size_t pack_input(void) {
  size_t at = HEADER_BYTES;
  uint32_t i;
  memset(g_input, 0, sizeof(g_input));
  put8(g_input, P_MAGIC, BROWSE_MAGIC_BYTE);
  put8(g_input, P_VERSION, BROWSE_VERSION_BYTE);
  put8(g_input, P_MENU_LAYER, g_menu_layer);
  put8(g_input, P_MENU_POLAR, g_menu_polar);
  put8(g_input, P_MOUNTED, g_mounted);
  put8(g_input, P_FILTER, g_filter);
  put8(g_input, P_SIDE_IMAGES, (uint32_t)g_sides_n);
  put8(g_input, P_MEDALLION_EMIT, g_sprites_n != 0u && g_sprites[0].emit != 0u ? 1u : 0u);
  put8(g_input, P_SPRITES, g_sprites_n);
  put8(g_input, P_RECTS, g_rects_n);
  put8(g_input, P_TEXTS, g_texts_n);
  put8(g_input, P_ELLIPSE, g_ellipse_n);
  puti32(g_input, P_CURSOR, g_cursor);
  puti32(g_input, P_COUNT, g_count);
  for (i = 0u; i < 3u; i++) {
    g_input[P_FG + i] = g_token[0][i];
    g_input[P_BG + i] = g_token[1][i];
    g_input[P_AC + i] = g_token[2][i];
  }
  g_input[P_WASH_A] = g_wash[3];
  g_input[P_DIM_A] = g_dim[3];
  g_input[P_ACCENT_A] = LEAFOS_STYLE_ACCENT_ALPHA;
  g_input[P_GROUND_A] = LEAFOS_STYLE_GROUND_ALPHA;
  for (i = 0u; i < g_sides_n; i++) at = pack_image(g_input, at, &g_sides[i]);
  if (g_ellipse_n != 0u) {
    puti16(g_input, at, g_ellipse.cx); puti16(g_input, at + 2u, g_ellipse.cy);
    put16(g_input, at + 4u, g_ellipse.rx); put16(g_input, at + 6u, g_ellipse.ry);
    g_input[at + 8u] = g_ellipse.r; g_input[at + 9u] = g_ellipse.g;
    g_input[at + 10u] = g_ellipse.b; g_input[at + 11u] = g_ellipse.a;
    at += ELLIPSE_FIXED;
  }
  for (i = 0u; i < g_sprites_n; i++) {
    const sprite_fact *sp = &g_sprites[i];
    put16(g_input, at, sp->id);
    puti16(g_input, at + 2u, sp->x); puti16(g_input, at + 4u, sp->y);
    put16(g_input, at + 6u, sp->w); put16(g_input, at + 8u, sp->h);
    put16(g_input, at + 10u, sp->angle);
    g_input[at + 12u] = sp->flags; g_input[at + 13u] = sp->dither;
    g_input[at + 14u] = sp->alpha; g_input[at + 15u] = sp->emit;
    g_input[at + 16u] = 0u;
    at += SPRITE_FIXED;
  }
  at = pack_image(g_input, at, &g_med_reflect);
  for (i = 0u; i < g_rects_n; i++) {
    const rect_fact *r = &g_rects[i];
    g_input[at] = r->kind;
    puti16(g_input, at + 1u, r->x); puti16(g_input, at + 3u, r->y);
    put16(g_input, at + 5u, r->w); put16(g_input, at + 7u, r->h);
    g_input[at + 9u] = r->weight;
    g_input[at + 10u] = r->r; g_input[at + 11u] = r->g;
    g_input[at + 12u] = r->b; g_input[at + 13u] = r->a;
    at += RECT_FIXED;
  }
  for (i = 0u; i < g_texts_n; i++) at = pack_text(&g_texts[i], at);
  CHECK(at <= 65536u, "packed page facts fit the AS input cap: %u B", (unsigned)at);
  return at;
}

/* ── the fixture's state ────────────────────────────────────────────────── */

static void make_case(const char *dir) {
  lk_core *c;
  char inputs_path[1024], ops_path[1024], seed_path[1024];
  size_t n, in_n;
  if (!load_pack() || !load_atlas()) return;
  memset(g_arena, 0, sizeof(g_arena));
  memset(g_capture, 0, sizeof(g_capture));
  reset_facts();
  c = lk_init(g_arena, sizeof(g_arena), &LK_PROFILE_KIN_BASE);
  CHECK(c != 0, "the core inits");
  if (c == 0) return;
  set_core(c);
  lk_tick(c, 0, 0); /* settle the medallion snapshot before the capture */
  gfx_res_init(&g_res_store);
  CHECK(lk_sketch_res_store(c, &g_res_store) == GFX_OP_OK,
        "the fixture installs its own resource store");
  CHECK(lk_sketch_capture_set(c, g_capture, sizeof(g_capture)) == GFX_OP_OK,
        "the capture door installs at a segment boundary");
  lk_browse_page_draw(c); /* the REAL page; no painter reimplemented here */
  n = lk_sketch_capture_len(c);
  CHECK(n != 0u && n < CAPTURE_BYTES, "the page closed captured segments: %u B",
        (unsigned)n);
  CHECK(lk_sketch_capture_overflow(c) == 0, "the capture door did not overflow");
  decode_capture(g_capture, n);
  arm_medallion_fact(c);
  printf("CAPTURE segments=%u sides=%u ellipse=%d sprite_facts=%u "
         "reflect_flags=%02x rects=%u texts=%u\n",
         (unsigned)g_segments, (unsigned)g_sides_n, (int)g_ellipse_n,
         (unsigned)g_sprites_n, (unsigned)g_med_reflect.flags,
         (unsigned)g_rects_n, (unsigned)g_texts_n);
  in_n = pack_input();
  path(inputs_path, sizeof(inputs_path), dir, "inputs0.bin");
  path(ops_path, sizeof(ops_path), dir, "c_ops0.bin");
  path(seed_path, sizeof(seed_path), dir, "seeds0.bin");
  write_file(inputs_path, g_input, in_n);
  write_file(ops_path, g_capture, n);
  write_file(seed_path, g_seed, g_segments);
  printf("FIXTURE case=0 inputs=%u c_ops=%u segments=%u sides=%u\n",
         (unsigned)in_n, (unsigned)n, (unsigned)g_segments, (unsigned)g_sides_n);
}

/* ── verify mode: the caller's store holds the same real RGB444 art ────── */

static void seed_tile(lk_core *c, uint32_t idx) {
  uint16_t w = 0u, h = 0u, fmt = 0u;
  uint32_t row;
  const char *why;
  int32_t rc = lk_pack_art(c, (int32_t)idx, LK_PACK_ART_TILE, g_tile,
                           (uint32_t)sizeof(g_tile), &w, &h, &fmt);
  CHECK(rc == LK_PACK_OK && w > 0u && h > 0u,
        "the replay streams release %u's tile", (unsigned)idx);
  if (rc != LK_PACK_OK || w == 0u || h == 0u) return;
  gfx_res_evict(&g_res_store, TILE_RES_ID);
  why = gfx_res_declare(&g_res_store, TILE_RES_ID, GFX_RES_KIND_IMAGE, 0,
                        w, h, GFX_RES_FMT_RGB444, (uint32_t)w * h * 2u);
  CHECK(why == 0, "the tile declares: %s", why ? why : "ok");
  for (row = 0u; row < h; row++) {
    why = gfx_res_chunk(&g_res_store, TILE_RES_ID, row * (uint32_t)w * 2u,
                        g_tile + (size_t)row * w * 2u, (uint16_t)(w * 2u));
    if (why != 0) break;
  }
  CHECK(why == 0, "the tile streams: %s", why ? why : "ok");
  why = gfx_res_commit(&g_res_store, TILE_RES_ID, 0u);
  CHECK(why == 0, "the tile commits: %s", why ? why : "ok");
}

static void seed_snapshot(lk_core *c) {
  const uint16_t id = (uint16_t)MED_RES_ID;
  const uint16_t side = (uint16_t)(2u * LK_MEDALLION_R);
  const uint8_t *snap = lk_med_small(c);
  uint32_t row;
  const char *why;
  gfx_res_evict(&g_res_store, id);
  why = gfx_res_declare(&g_res_store, id, GFX_RES_KIND_IMAGE, 0,
                        side, side, GFX_RES_FMT_RGB444, (uint32_t)side * side * 2u);
  CHECK(why == 0, "the snapshot declares: %s", why ? why : "ok");
  for (row = 0u; row < side; row++) {
    why = gfx_res_chunk(&g_res_store, id, row * (uint32_t)side * 2u,
                        snap + (size_t)row * LK_MEDALLION_D * 2u,
                        (uint16_t)((uint32_t)side * 2u));
    if (why != 0) break;
  }
  CHECK(why == 0, "the snapshot streams: %s", why ? why : "ok");
  why = gfx_res_commit(&g_res_store, id, 0u);
  CHECK(why == 0, "the snapshot commits: %s", why ? why : "ok");
}

static uint64_t replay(const uint8_t *stream, size_t len, const uint8_t *seeds) {
  uint8_t *arena = (uint8_t *)malloc(LK_CORE_ARENA_BYTES);
  lk_core *c;
  size_t off = 0u;
  int segments = 0;
  if (arena == 0) { CHECK(0, "replay arena allocation"); return 0u; }
  memset(arena, 0, (size_t)LK_CORE_ARENA_BYTES);
  c = lk_init(arena, (size_t)LK_CORE_ARENA_BYTES, &LK_PROFILE_KIN_BASE);
  if (c == 0) { CHECK(0, "replay core init"); free(arena); return 0u; }
  set_core(c);
  memset(c->work, 0, (size_t)LK_COLOR_WORK_BYTES);
  memset(c->fb, 0, (size_t)LK_COLOR_FB_BYTES);
  c_init(&c->cc, c->work, c->fb, LK_COLOR_W, LK_COLOR_H);
  gfx_res_init(&g_res_store);
  while (off + 2u <= len) {
    size_t n = (size_t)stream[off] | ((size_t)stream[off + 1u] << 8);
    gfx_exec_result r;
    if (n == 0u || off + 2u + n > len || segments >= (int)MAX_SEED) {
      CHECK(0, "malformed capture stream at %u", (unsigned)off);
      break;
    }
    if (seeds[segments] == 254u) seed_snapshot(c);
    else if (seeds[segments] < 255u) seed_tile(c, seeds[segments]);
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
  char c_path[1024], as_path[1024], seed_path[1024], stamp[32];
  uint8_t seeds[MAX_SEED];
  size_t nc, na, ns, i;
  int identical;
  uint64_t hc, ha;
  if (!load_pack() || !load_atlas()) return;
  snprintf(stamp, sizeof(stamp), "c_ops%u.bin", (unsigned)case_no);
  path(c_path, sizeof(c_path), dir, stamp);
  snprintf(stamp, sizeof(stamp), "as_ops%u.bin", (unsigned)case_no);
  path(as_path, sizeof(as_path), dir, stamp);
  snprintf(stamp, sizeof(stamp), "seeds%u.bin", (unsigned)case_no);
  path(seed_path, sizeof(seed_path), dir, stamp);
  nc = read_file(c_path, g_stream_c, sizeof(g_stream_c));
  na = read_file(as_path, g_stream_as, sizeof(g_stream_as));
  ns = read_file(seed_path, seeds, sizeof(seeds));
  identical = (nc == na);
  if (identical) {
    for (i = 0u; i < nc; i++) {
      if (g_stream_c[i] != g_stream_as[i]) { identical = 0; break; }
    }
  }
  if (!identical)
    CHECK(0, "op bytes differ in case %u (c=%u as=%u)", (unsigned)case_no,
          (unsigned)nc, (unsigned)na);
  CHECK(ns > 0u && ns <= MAX_SEED, "the replay has one seed per segment: %u B",
        (unsigned)ns);
  hc = replay(g_stream_c, nc, seeds);
  ha = replay(g_stream_as, na, seeds);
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
    if (argc < 4) { printf("usage: test_as_browse verify <dir> <case>\n"); return 2; }
    verify(argv[2], (uint32_t)strtoul(argv[3], 0, 10));
    return g_failures == 0 ? 0 : 1;
  }
  if (argc >= 2 && strcmp(argv[1], "dump") == 0) {
    if (argc < 4) { printf("usage: test_as_browse dump <dir> <case>\n"); return 2; }
    dump(argv[2], (uint32_t)strtoul(argv[3], 0, 10));
    return 0;
  }
  if (argc < 2) { printf("usage: test_as_browse <dir>\n"); return 2; }
  make_case(argv[1]);
  return g_failures == 0 ? 0 : 1;
}
