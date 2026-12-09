/* test_image.c — image-gate: lk_image is a HANDLE, and its draw is the pack's
 * own single pass (docs/API.md build order item 1).
 *
 * Claims, one binary, one CTest row, each named in its CHECK text:
 *
 *   (a) EXPANSION. lk_image_at over an RGB444 image returns the exact channel
 *       expansion — nibble * 255 / 15, computed HERE from the nibble, not read
 *       back from src/image.c — for all sixteen nibble values on all three
 *       channels, plus a second independent form (bit replication, n*16 + n)
 *       that must agree. The pack's own MEDALLION bytes are checked the same
 *       way, byte by byte, at four corners and the centre.
 *   (b) ROUND TRIP AND THE COMMIT. lk_image_put then lk_image_at round-trips in
 *       all three formats (the nearest representable value, computed here); and
 *       a put alone marks NO gate line dirty, so the panel flush would not carry
 *       it — lk_image_touch is what puts the rectangle into the frame the device
 *       receives, and the frame writer's byte at that pixel is the quantisation
 *       this test computes itself.
 *   (c) THE RECTANGLE. lk_image_region copies an exact rectangle out of a
 *       PADDED source (stride 22 for an 8-pixel-wide RGB444 row, pad bytes
 *       poisoned with 0xFF) into a tight destination, byte for byte, with no
 *       bleed from the neighbouring row; a padded DESTINATION keeps its pad
 *       bytes untouched; a cross-format copy converts exactly; and the refusals
 *       are named.
 *   (d) THE MEDALLION, BYTE FOR BYTE. The pinned fixture pack is mounted, its
 *       176x176 RGB444 MEDALLION read out, and lk_image_draw of those bytes into
 *       the medallion is compared with what the pack's own sampler
 *       (lk_pack_draw_medallion) draws from the same bytes at the same tick.
 *       Every pixel of the medallion the image's own 176x176 square reaches is
 *       identical in work AND in the packed panel frame. Pixels OUTSIDE that
 *       square are not asserted: the sampler's clamped rim is a different
 *       drawing path, not the image's shape accuracy.
 *   (e) THE COVER PATH IS UNCHANGED. A 240x240 RGB222 cover bound through
 *       lk_image's own px/stride/h draws exactly the frame it draws when the
 *       same bytes are bound by raw pointer — the handle is not the pixels.
 *   (f) THE REFLECTION. lk_image_draw_reflect flips the raster, fades it
 *       linearly to 0, and — for the CoverFlow centre rect — clips to the
 *       mirrored disc: all three claims measured on the work buffer.
 *
 * Nothing here re-baselines a golden: every expectation is computed in this run.
 *
 * Usage: leafos-image-tests
 * Exit non-zero on any failure. Host code: libc is fine (never linked into the
 * module).
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gyrfalcon.h"       /* gfx_hash_frame — the way a frame is reported */
#include "gyrfalcon_color.h" /* lk_ccanvas, c_quantize_frame, c_get */
#include "gyrfalcon_res.h"   /* gfx_res_store: the two medallion engines */
#include "leafos_core.h"
#include "leafos_coverflow.h" /* LK_COVERFLOW_CENTER_*: the centre reflection's
                              * rect (the clip test's cast) */
#include "leafos_image.h"
#include "leafos_pack.h"
#include "leafos_sketch.h" /* lk_sketch_res_store */

#include "radial.h" /* LK_RADIAL_CX / LK_RADIAL_CY */
#include "harness.h"

#ifndef LEAFOS_KIN_ENGINES_DIR_BUILD
#define LEAFOS_KIN_ENGINES_DIR_BUILD "third_party/kin-engines"
#endif
#define PACK_PATH LEAFOS_KIN_ENGINES_DIR_BUILD "/pica/fixtures/catalog.seed.pack"
#define PACK_BYTES_MAX 704096u /* the fixture is 676,888 B; the ceiling is a gate */

#define WORK_BYTES ((size_t)LK_COLOR_W * LK_COLOR_H * 3u)
#define FB_BYTES ((size_t)LK_COLOR_W * LK_COLOR_H)



/* Two arenas, reused gate by gate: lk_init zeroes the arena it is handed, so a
 * second init is a fresh core and no gate can see the previous one's frame. */
static uint8_t g_arena_a[LK_CORE_ARENA_BYTES];
static uint8_t g_arena_b[LK_CORE_ARENA_BYTES];

/* The pinned fixture, read once (no network: it is committed in the submodule). */
static uint8_t g_pack[PACK_BYTES_MAX];
static uint32_t g_pack_len;

/* ── The layout: 8 header bytes + one borrowed pointer ───────────────────
 *
 * docs/API.md asks for `sizeof(lk_image) == 12`; that is the 32-bit-target
 * width (w 0, h 2, format 4, stride 6, px 8..11). On this 64-bit host the
 * pointer is 8 bytes, so the size is 16 — and the ONLY difference is the
 * pointer, which is what this gate pins. The header's _Static_asserts hold the
 * same claim at compile time; this prints the numbers a reader wants. */
static void gate_layout(void) {
  lk_image r;
  lk_image_mut w;
  printf("image-gate: (0) layout: sizeof(lk_image)=%lu sizeof(void*)=%lu "
         "sizeof(lk_image_mut)=%lu (12 B on a 32-bit target)\n",
         (unsigned long)sizeof(lk_image), (unsigned long)sizeof(void *),
         (unsigned long)sizeof(lk_image_mut));
  CHECK(sizeof(lk_image) == 8u + sizeof(void *),
        "(0) the handle is 8 header bytes + one pointer, no hidden byte");
  CHECK(sizeof(lk_image_mut) == sizeof(lk_image),
        "(0) the writable handle is the same size as the readable one");
  CHECK(lk_image_bpp(LK_FMT_RGB444) == 2 && lk_image_bpp(LK_FMT_RGB222) == 1 &&
            lk_image_bpp(LK_FMT_RGB888) == 3 && lk_image_bpp(0u) == 0 &&
            lk_image_bpp(9u) == 0,
        "(0) bytes per pixel: 2/1/3, and 0 for a format that is not one");

  /* Refusals are values, and a refused handle names nothing. */
  r = lk_image_new(0, 4, 4, LK_FMT_RGB444, 0);
  CHECK(r.px == 0 && r.w == 0 && r.h == 0, "(0) a NULL buffer is a refusal");
  r = lk_image_new(g_pack, 0, 4, LK_FMT_RGB444, 0);
  CHECK(r.px == 0, "(0) a zero width is a refusal");
  r = lk_image_new(g_pack, 4, 4, 7u, 0);
  CHECK(r.px == 0, "(0) an unknown format is a refusal");
  r = lk_image_new(g_pack, 4, 4, LK_FMT_RGB888, 11);
  CHECK(r.px == 0, "(0) a stride narrower than one row is a refusal");
  w = lk_image_mut_new(g_pack, 4, 4, LK_FMT_RGB888, 12);
  CHECK(w.px != 0 && w.stride == 12, "(0) a tight stride is accepted when asked");
  r = lk_image_mut_view(&w);
  CHECK(r.px == g_pack && r.stride == 12 && r.format == LK_FMT_RGB888,
        "(0) a writable handle views as a readable one");
}

/* ── (a) the RGB444 expansion ────────────────────────────────────────────
 *
 * 16x16 RGB444, tight stride 32. Pixel (x, y) carries r4 = x, g4 = y,
 * b4 = (5x + 3y) & 15, so EVERY one of the sixteen nibble values is exercised
 * on EVERY channel (a mask or a shift that loses a bit anywhere shows up). The
 * expectation is computed here from the nibble twice, by two different
 * formulas:
 *
 *   full scale    nib * 255 / 15     (the definition of an n-bit expansion)
 *   bit replic.   nib * 16 + nib     (nibble repeated into both nibbles)
 *
 * They must agree, and lk_image_at must agree with them. Nothing is read back
 * from src/image.c. */
#define A_W 16
#define A_H 16
static uint8_t g_a444[2u * A_W * A_H];

static void fill_a444(void) {
  int x, y;
  for (y = 0; y < A_H; y++) {
    for (x = 0; x < A_W; x++) {
      const uint32_t r4 = (uint32_t)x;
      const uint32_t g4 = (uint32_t)y;
      const uint32_t b4 = (uint32_t)((5 * x + 3 * y) & 15);
      const size_t at = 2u * (size_t)(y * A_W + x);
      /* The WIRE's byte order: byte 0 = ggggbbbb, byte 1 = 0000rrrr. */
      g_a444[at] = (uint8_t)((g4 << 4) | b4);
      g_a444[at + 1u] = (uint8_t)r4;
    }
  }
}

static void gate_expand_rgb444(void) {
  lk_image img;
  int x, y, bad = 0;
  uint8_t seen_r[16], seen_g[16], seen_b[16];

  fill_a444();
  memset(seen_r, 0, sizeof(seen_r));
  memset(seen_g, 0, sizeof(seen_g));
  memset(seen_b, 0, sizeof(seen_b));
  img = lk_image_new(g_a444, A_W, A_H, LK_FMT_RGB444, 0);
  CHECK(img.px == g_a444 && img.w == A_W && img.h == A_H && img.stride == 2u * A_W,
        "(a) a tight RGB444 handle is w*2 bytes per row");

  for (y = 0; y < A_H; y++) {
    for (x = 0; x < A_W; x++) {
      const uint32_t r4 = (uint32_t)x;
      const uint32_t g4 = (uint32_t)y;
      const uint32_t b4 = (uint32_t)((5 * x + 3 * y) & 15);
      /* Two independent expansions, computed in the test. */
      const uint8_t full_r = (uint8_t)(r4 * 255u / 15u);
      const uint8_t full_g = (uint8_t)(g4 * 255u / 15u);
      const uint8_t full_b = (uint8_t)(b4 * 255u / 15u);
      const uint8_t rep_r = (uint8_t)(r4 * 16u + r4);
      const uint8_t rep_g = (uint8_t)(g4 * 16u + g4);
      const uint8_t rep_b = (uint8_t)(b4 * 16u + b4);
      const lk_rgba got = lk_image_at(img, x, y);
      CHECK(full_r == rep_r && full_g == rep_g && full_b == rep_b,
            "(a) the two expansions agree at (%d,%d): %u/%u %u/%u %u/%u", x, y,
            (unsigned)full_r, (unsigned)rep_r, (unsigned)full_g,
            (unsigned)rep_g, (unsigned)full_b, (unsigned)rep_b);
      if (got.r != full_r || got.g != full_g || got.b != full_b ||
          got.a != 255u) {
        bad++;
        if (bad <= 4)
          printf("  (a) (%d,%d): got %u,%u,%u,%u want %u,%u,%u,255\n", x, y,
                 (unsigned)got.r, (unsigned)got.g, (unsigned)got.b,
                 (unsigned)got.a, (unsigned)full_r, (unsigned)full_g,
                 (unsigned)full_b);
      }
      seen_r[r4] = 1u;
      seen_g[g4] = 1u;
      seen_b[b4] = 1u;
    }
  }
  CHECK(bad == 0, "(a) lk_image_at expands every RGB444 pixel exactly (%d wrong)",
        bad);
  for (x = 0; x < 16; x++) {
    CHECK(seen_r[x] == 1u, "(a) red nibble %d is exercised", x);
    CHECK(seen_g[x] == 1u, "(a) green nibble %d is exercised", x);
    CHECK(seen_b[x] == 1u, "(a) blue nibble %d is exercised", x);
  }

  /* Monotone by 17 across the whole nibble range: the expansion is a full-scale
   * map, not a truncation or a shift. */
  for (x = 1; x < 16; x++)
    CHECK((unsigned)lk_image_at(img, x, 0).r -
                  (unsigned)lk_image_at(img, x - 1, 0).r ==
              17u,
          "(a) each red nibble step is exactly 17 (at %d)", x);
  for (x = 1; x < 16; x++)
    CHECK((unsigned)lk_image_at(img, 0, x).g -
                  (unsigned)lk_image_at(img, 0, x - 1).g ==
              17u,
          "(a) each green nibble step is exactly 17 (at %d)", x);

  /* Out of range reads answer transparent black, the value c_get answers
   * off-canvas: a reader has no error channel and a sentinel colour would lie. */
  {
    const lk_rgba o = lk_image_at(img, -1, 0);
    CHECK(o.r == 0u && o.g == 0u && o.b == 0u && o.a == 0u,
          "(a) an out-of-range read is transparent black");
  }

  /* THE PACK'S OWN BYTES, decoded here by hand at four corners and the centre.
   * This is the buffer the medallion gate draws from, so the expansion claim is
   * made against the real wire art and not only against a synthetic one. */
  if (load_pack(PACK_PATH, g_pack, sizeof(g_pack), &g_pack_len, 0, 1)) {
    lk_core *c = lk_init(g_arena_a, sizeof(g_arena_a), 0);
    static uint8_t art[2u * LK_MEDALLION_D * LK_MEDALLION_D];
    uint16_t aw = 0, ah = 0, afmt = 0;
    CHECK(c != 0, "(a) init for the pack's medallion bytes");
    if (c != 0) {
      const int32_t cur = lk_pack_current(c);
      const int32_t st = lk_pack_mount(c, g_pack, g_pack_len);
      const int32_t as = lk_pack_art(c, lk_pack_current(c), LK_PACK_ART_MEDALLION,
                                     art, (uint32_t)sizeof(art), &aw, &ah, &afmt);
      lk_image med;
      static const int pts[5][2] = {{0, 0},
                                    {LK_MEDALLION_D - 1, 0},
                                    {0, LK_MEDALLION_D - 1},
                                    {LK_MEDALLION_D - 1, LK_MEDALLION_D - 1},
                                    {LK_MEDALLION_D / 2, LK_MEDALLION_D / 2}};
      int k, wrong = 0;
      (void)cur;
      CHECK(st == LK_PACK_OK, "(a) the fixture pack mounts (status %d)", (int)st);
      CHECK(as == LK_PACK_OK && aw == (uint16_t)LK_MEDALLION_D &&
                ah == (uint16_t)LK_MEDALLION_D && afmt == 1u,
            "(a) the MEDALLION artefact is 176x176 RGB444 (got %ux%u fmt %u)",
            (unsigned)aw, (unsigned)ah, (unsigned)afmt);
      med = lk_image_new(art, LK_MEDALLION_D, LK_MEDALLION_D, LK_FMT_RGB444, 0);
      for (k = 0; k < 5; k++) {
        const int px = pts[k][0];
        const int py = pts[k][1];
        const size_t at = 2u * (size_t)(py * LK_MEDALLION_D + px);
        const uint32_t r4 = (uint32_t)(art[at + 1u] & 15u);
        const uint32_t g4 = (uint32_t)(art[at] >> 4);
        const uint32_t b4 = (uint32_t)(art[at] & 15u);
        const lk_rgba got = lk_image_at(med, px, py);
        if (got.r != (uint8_t)(r4 * 255u / 15u) ||
            got.g != (uint8_t)(g4 * 255u / 15u) ||
            got.b != (uint8_t)(b4 * 255u / 15u)) {
          wrong++;
          printf("  (a) pack medallion (%d,%d): got %u,%u,%u want %u,%u,%u\n", px,
                 py, (unsigned)got.r, (unsigned)got.g, (unsigned)got.b,
                 (unsigned)(r4 * 255u / 15u), (unsigned)(g4 * 255u / 15u),
                 (unsigned)(b4 * 255u / 15u));
        }
      }
      CHECK(wrong == 0,
            "(a) the pack's own medallion bytes expand exactly (%d wrong)", wrong);
    }
  }
}

/* ── (b) put / at round-trip, and touch is the commit ────────────────────
 *
 * The handle borrows the core's own RGB888 working buffer, which is the case
 * the cover path uses. Three claims:
 *
 *   1. put then at round-trips: RGB888 verbatim, RGB444 to the nearest nibble,
 *      RGB222 to the nearest panel level — each expectation computed here
 *      ((ch + 42) / 85 is rounding to the nearest multiple of 85, the same
 *      answer as ch * 3 / 255 rounded, derived independently).
 *   2. A put alone marks NO gate line dirty. The panel flush ships CHANGED
 *      LINES (gyrfalcon_color.h), so the mutation is invisible to the device.
 *   3. lk_image_touch marks exactly the rectangle's lines, commits the image's
 *      own bytes into the working buffer, and the frame writer's byte at that
 *      pixel is the quantisation computed here. */
static void gate_put_touch(void) {
  lk_core *c = lk_init(g_arena_a, sizeof(g_arena_a), 0);
  lk_image_mut img;
  lk_image view;
  static const lk_rgba cols[4] = {{200u, 40u, 7u, 255u},
                                  {0u, 0u, 0u, 255u},
                                  {255u, 255u, 255u, 255u},
                                  {17u, 119u, 238u, 128u}};
  int k, i, j;

  CHECK(c != 0, "(b) init");
  if (c == 0)
    return;
  CHECK(c->cc.work == c->work && c->cc.fb == c->fb,
        "(b) the core's canvas is the core's own work and frame buffers");
  CHECK(lk_tokens_dither_get(c) == 1,
        "(b) the default dither token is ON (retired for rendering: the "
        "frame writer hardcodes dither 0, art hardcodes 1; the token is "
        "host storage, read back but not read by any render path)");

  img = lk_image_mut_new(c->work, LK_COLOR_W, LK_COLOR_H, LK_FMT_RGB888, 0);
  CHECK(img.px == c->work && img.w == LK_COLOR_W && img.h == LK_COLOR_H &&
            img.stride == (uint16_t)(LK_COLOR_W * 3),
        "(b) the panel's working buffer binds as a 240x240 RGB888 image");
  view = lk_image_mut_view(&img);
  CHECK(view.px == (const uint8_t *)c->work && view.stride == img.stride,
        "(b) the readable view addresses the same bytes");

  /* 1. RGB888 round-trips verbatim. */
  for (k = 0; k < 4; k++) {
    const int px = 37 + k;
    const int py = 101;
    lk_rgba back;
    CHECK(lk_image_put(&img, px, py, cols[k]) == LK_IMAGE_OK,
          "(b) put (%d,%d) is accepted", px, py);
    back = lk_image_at(view, px, py);
    CHECK(back.r == cols[k].r && back.g == cols[k].g && back.b == cols[k].b &&
              back.a == 255u,
          "(b) RGB888 round-trips exactly at (%d,%d): %u,%u,%u", px, py,
          (unsigned)back.r, (unsigned)back.g, (unsigned)back.b);
  }

  /* RGB444 and RGB222 round-trip to the NEAREST representable value. */
  {
    static uint8_t b444[2u * 4u * 4u];
    static uint8_t b222[4u * 4u];
    lk_image_mut m444 = lk_image_mut_new(b444, 4, 4, LK_FMT_RGB444, 0);
    lk_image_mut m222 = lk_image_mut_new(b222, 4, 4, LK_FMT_RGB222, 0);
    for (k = 0; k < 4; k++) {
      const uint32_t want4[3] = {
          (uint32_t)((cols[k].r + 8u) / 17u) * 255u / 15u,
          (uint32_t)((cols[k].g + 8u) / 17u) * 255u / 15u,
          (uint32_t)((cols[k].b + 8u) / 17u) * 255u / 15u};
      const uint32_t want2[3] = {(uint32_t)((cols[k].r + 42u) / 85u) * 85u,
                                 (uint32_t)((cols[k].g + 42u) / 85u) * 85u,
                                 (uint32_t)((cols[k].b + 42u) / 85u) * 85u};
      lk_rgba a4, a2;
      CHECK(lk_image_put(&m444, k, 0, cols[k]) == LK_IMAGE_OK,
            "(b) put into RGB444 is accepted");
      CHECK(lk_image_put(&m222, k, 0, cols[k]) == LK_IMAGE_OK,
            "(b) put into RGB222 is accepted");
      a4 = lk_image_at(lk_image_mut_view(&m444), k, 0);
      a2 = lk_image_at(lk_image_mut_view(&m222), k, 0);
      CHECK(a4.r == want4[0] && a4.g == want4[1] && a4.b == want4[2],
            "(b) RGB444 stores the nearest nibble: got %u,%u,%u want %u,%u,%u",
            (unsigned)a4.r, (unsigned)a4.g, (unsigned)a4.b, (unsigned)want4[0],
            (unsigned)want4[1], (unsigned)want4[2]);
      CHECK(a2.r == want2[0] && a2.g == want2[1] && a2.b == want2[2],
            "(b) RGB222 stores the nearest level: got %u,%u,%u want %u,%u,%u",
            (unsigned)a2.r, (unsigned)a2.g, (unsigned)a2.b, (unsigned)want2[0],
            (unsigned)want2[1], (unsigned)want2[2]);
      /* put(at(v)) is idempotent: a value the format can hold is not moved. */
      CHECK(lk_image_put(&m444, k, 1, a4) == LK_IMAGE_OK &&
                lk_image_at(lk_image_mut_view(&m444), k, 1).r == a4.r &&
                lk_image_put(&m222, k, 1, a2) == LK_IMAGE_OK &&
                lk_image_at(lk_image_mut_view(&m222), k, 1).r == a2.r,
            "(b) put(at(v)) == v in both packed formats");
    }
    /* Refusals: a pixel outside the image, and a NULL handle. */
    CHECK(lk_image_put(&m444, 4, 0, cols[0]) == LK_IMAGE_ERR_BOUNDS,
          "(b) put outside the image is a named bounds refusal");
    CHECK(lk_image_put(0, 0, 0, cols[0]) == LK_IMAGE_ERR_ARG,
          "(b) put through a NULL handle is a named argument refusal");
  }

  /* THE IDENTITY, OVER EVERY VALUE THE FORMAT CAN HOLD. put(at(v)) == v is the
   * invariant that lets a byte copy stand in for an expand-and-store pass
   * anywhere the destination is the same RGB444 the source is — pack.c
   * snapshot_load writes the wire's medallion into the snapshot that way, so
   * this is that claim measured, not a comment beside it. All 4,096 words the
   * wire can carry (`(r4 << 8) | (g4 << 4) | b4`, each nibble 0..15) are stored
   * as their two little-endian bytes, read back through at(), written again
   * through put(), and the bytes must come back identical. */
  {
    enum { ID_W = 64, ID_H = 64 };
    static uint8_t src[2u * ID_W * ID_H];
    static uint8_t back[2u * ID_W * ID_H];
    lk_image idr;
    lk_image_mut idw;
    uint32_t v;
    int bad = 0;

    memset(src, 0, sizeof(src));
    memset(back, 0, sizeof(back));
    for (v = 0; v < 4096u; v++) {
      const int px = (int)(v % ID_W);
      const int py = (int)(v / ID_W);
      uint8_t *p = src + ((size_t)py * (size_t)ID_W + (size_t)px) * 2u;
      p[0] = (uint8_t)(v & 0xFFu); /* ggggbbbb */
      p[1] = (uint8_t)((v >> 8) & 15u); /* 0000rrrr */
    }
    idr = lk_image_new(src, ID_W, ID_H, LK_FMT_RGB444, 0);
    idw = lk_image_mut_new(back, ID_W, ID_H, LK_FMT_RGB444, 0);
    for (v = 0; v < 4096u; v++) {
      const int px = (int)(v % ID_W);
      const int py = (int)(v / ID_W);
      if (lk_image_put(&idw, px, py, lk_image_at(idr, px, py)) != LK_IMAGE_OK)
        bad++;
    }
    CHECK(lk_image_mut_view(&idw).px == back && idr.px == src,
          "(b) the identity's two 64x64 RGB444 surfaces bind");
    CHECK(bad == 0, "(b) put(at(v)) is accepted for all 4,096 values (%d "
                    "refused)",
          bad);
    CHECK(memcmp(src, back, sizeof(src)) == 0,
          "(b) put(at(v)) == v BYTE FOR BYTE for every RGB444 value the wire "
          "can carry: no pixel is re-encoded, which is why the medallion's "
          "byte copy is lossless");
  }

  /* 2 + 3. The commit. Frame line 101 is what the panel flush ships or not. */
  c_dirty_reset(&c->cc);
  CHECK(c_dirty_lines(&c->cc) == 0, "(b) the canvas starts with no dirty line");
  {
    const lk_rgba ink = {255u, 85u, 0u, 255u};
    const int px = 37;
    const int py = 101;
    const int dither = lk_tokens_dither_get(c);
    const uint8_t want = lk_color_quant_px(ink.r, ink.g, ink.b, px, py, dither);
    uint8_t fb_before;

    c_quantize_frame(&c->cc, dither);
    fb_before = c->fb[(size_t)py * LK_COLOR_W + (size_t)px];

    CHECK(lk_image_put(&img, px, py, ink) == LK_IMAGE_OK, "(b) the commit's put");
    CHECK(lk_image_at(view, px, py).r == ink.r &&
              lk_image_at(view, px, py).g == ink.g,
          "(b) the put reached the working buffer");
    CHECK(c_dirty_lines(&c->cc) == 0,
          "(b) a put alone marks NO line dirty: the panel flush would not ship "
          "it (dirty_lines == %d)",
          c_dirty_lines(&c->cc));

    CHECK(lk_image_touch(c, view, px, py, 1, 1) == LK_IMAGE_OK,
          "(b) touch commits the rectangle");
    CHECK(c_dirty_lines(&c->cc) == 1,
          "(b) touch marks exactly the rectangle's line (dirty_lines == %d)",
          c_dirty_lines(&c->cc));
    CHECK(c_get(&c->cc, px, py).r == ink.r && c_get(&c->cc, px, py).g == ink.g &&
              c_get(&c->cc, px, py).b == ink.b,
          "(b) the commit put the image's own bytes on the canvas");

    c_quantize_frame(&c->cc, dither);
    CHECK(c->fb[(size_t)py * LK_COLOR_W + (size_t)px] == want,
          "(b) the frame writer's byte is the quantisation computed here "
          "(got 0x%02X want 0x%02X)",
          (unsigned)c->fb[(size_t)py * LK_COLOR_W + (size_t)px], (unsigned)want);
    CHECK(c->fb[(size_t)py * LK_COLOR_W + (size_t)px] != fb_before,
          "(b) and it MOVED: the frame carries the change (was 0x%02X)",
          (unsigned)fb_before);
  }

  /* A rectangle marks its own lines and no others. The rect sits well inside
   * the panel's round aperture: a plot the aperture rejects marks no line at
   * all, which is the canvas' rule and not this verb's. */
  c_dirty_reset(&c->cc);
  for (j = 0; j < 2; j++)
    for (i = 0; i < 3; i++)
      CHECK(lk_image_put(&img, 100 + i, 20 + j, cols[1]) == LK_IMAGE_OK,
            "(b) the rectangle's put");
  CHECK(lk_image_touch(c, view, 100, 20, 3, 2) == LK_IMAGE_OK,
        "(b) touch of a 3x2 rectangle");
  CHECK(c_dirty_lines(&c->cc) == 2,
        "(b) a 3x2 touch marks exactly two lines (dirty_lines == %d)",
        c_dirty_lines(&c->cc));

  /* Named refusals. */
  CHECK(lk_image_touch(0, view, 0, 0, 1, 1) == LK_IMAGE_ERR_ARG,
        "(b) touch with no core is an argument refusal");
  CHECK(lk_image_touch(c, view, 239, 239, 2, 1) == LK_IMAGE_ERR_BOUNDS,
        "(b) a rectangle that leaves the image is a bounds refusal");
  CHECK(lk_image_touch(c, view, 0, 0, 0, 1) == LK_IMAGE_ERR_ARG,
        "(b) an empty rectangle is an argument refusal");
}

/* ── (c) the rectangle, out of a padded source ───────────────────────────
 *
 * 8x6 RGB444 at stride 22 (2 * 8 = 16 used, 6 pad bytes per row). Every pad
 * byte is poisoned with 0xFF, so a copy that reads the wrong row — or that
 * treats the buffer as tight — writes 0xFF and is caught by the byte compare.
 * The destination is 4x4 tight, prefilled 0xEE so an unwritten byte is caught
 * too. Pixel (x, y) carries r4 = x, g4 = y, b4 = (3x + 5y) & 15, so rows differ
 * from each other on both the green channel and blue. */
#define C_SW 8
#define C_SH 6
#define C_STRIDE 22
#define C_DW 4
#define C_DH 4
static uint8_t g_csrc[(size_t)C_SH * C_STRIDE];
static uint8_t g_cdst[(size_t)C_DH * C_DW * 2u];
static uint8_t g_cdst_pad[(size_t)C_DH * 12u]; /* 4 px used, 2 px of pad per row */
static uint8_t g_cdst888[(size_t)C_DH * C_DW * 3u];

static uint32_t c_b4(int x, int y) { return (uint32_t)((3 * x + 5 * y) & 15); }

static void fill_csrc(void) {
  int x, y;
  memset(g_csrc, 0xFF, sizeof(g_csrc)); /* the pad is poison, and so is the tail */
  for (y = 0; y < C_SH; y++) {
    for (x = 0; x < C_SW; x++) {
      const size_t at = (size_t)y * C_STRIDE + 2u * (size_t)x;
      g_csrc[at] = (uint8_t)(((uint32_t)y << 4) | c_b4(x, y));
      g_csrc[at + 1u] = (uint8_t)x;
    }
  }
}

static void gate_region(void) {
  lk_image src;
  lk_image_mut dst, dstpad, dst888;
  int i, j, bad = 0, poison = 0, pad_touched = 0;

  fill_csrc();
  memset(g_cdst, 0xEE, sizeof(g_cdst));
  memset(g_cdst_pad, 0xEE, sizeof(g_cdst_pad));
  memset(g_cdst888, 0xEE, sizeof(g_cdst888));

  src = lk_image_new(g_csrc, C_SW, C_SH, LK_FMT_RGB444, C_STRIDE);
  dst = lk_image_mut_new(g_cdst, C_DW, C_DH, LK_FMT_RGB444, 0);
  CHECK(src.stride == C_STRIDE && dst.stride == 2u * C_DW,
        "(c) the source is padded (stride %u) and the destination is tight "
        "(stride %u)",
        (unsigned)src.stride, (unsigned)dst.stride);
  CHECK(lk_image_region(&dst, src, 2, 1, C_DW, C_DH) == LK_IMAGE_OK,
        "(c) the region copy is accepted");

  /* The expectation, computed here from the source's own nibbles. */
  for (j = 0; j < C_DH; j++) {
    for (i = 0; i < C_DW; i++) {
      const int sx = 2 + i;
      const int sy = 1 + j;
      const uint32_t r4 = (uint32_t)sx;
      const uint32_t g4 = (uint32_t)sy;
      const uint32_t b4 = c_b4(sx, sy);
      const size_t at = 2u * (size_t)(j * C_DW + i);
      if (g_cdst[at] != (uint8_t)((g4 << 4) | b4) ||
          g_cdst[at + 1u] != (uint8_t)r4) {
        bad++;
        if (bad <= 4)
          printf("  (c) dst(%d,%d) = %02X %02X want %02X %02X\n", i, j,
                 (unsigned)g_cdst[at], (unsigned)g_cdst[at + 1u],
                 (unsigned)(uint8_t)((g4 << 4) | b4), (unsigned)r4);
      }
    }
  }
  CHECK(bad == 0, "(c) the rectangle copies byte for byte (%d wrong)", bad);

  /* No byte of the destination is still poison: the copy covered it, and no
   * byte came from the padded tail (0xFF would have been one). */
  for (i = 0; i < (int)sizeof(g_cdst); i++)
    if (g_cdst[i] == 0xEE || g_cdst[i] == 0xFF)
      poison++;
  CHECK(poison == 0,
        "(c) every destination byte was written and none carries pad poison "
        "(%d bad)", poison);

  /* Teeth, stated: the row below the source rectangle differs from the row
   * inside it, so a copy one row off cannot pass this gate by accident. */
  CHECK(lk_image_at(src, 2, 1).g != lk_image_at(src, 2, 2).g,
        "(c) source row 1 and row 2 differ (a row-off copy is detectable)");
  CHECK(g_cdst[0] != 0xFF && g_cdst[0] == ((1u << 4) | c_b4(2, 1)),
        "(c) dst(0,0) is source(2,1), not source(2,2)");

  /* A PADDED destination keeps its pad bytes: the stride is honoured on the
   * write side too, not only the read side. */
  dstpad = lk_image_mut_new(g_cdst_pad, C_DW, C_DH, LK_FMT_RGB444, 12);
  CHECK(lk_image_region(&dstpad, src, 2, 1, C_DW, C_DH) == LK_IMAGE_OK,
        "(c) the copy into a padded destination is accepted");
  for (j = 0; j < C_DH; j++) {
    const size_t row = (size_t)j * 12u;
    for (i = 0; i < C_DW; i++) {
      const size_t at = row + 2u * (size_t)i;
      const int sx = 2 + i;
      const int sy = 1 + j;
      if (g_cdst_pad[at] != (uint8_t)(((uint32_t)sy << 4) | c_b4(sx, sy)) ||
          g_cdst_pad[at + 1u] != (uint8_t)sx)
        pad_touched++;
    }
    if (g_cdst_pad[row + 8u] != 0xEE || g_cdst_pad[row + 9u] != 0xEE ||
        g_cdst_pad[row + 10u] != 0xEE || g_cdst_pad[row + 11u] != 0xEE)
      pad_touched++;
  }
  CHECK(pad_touched == 0,
        "(c) a padded destination is written row by row, pad untouched (%d bad)",
        pad_touched);

  /* Cross-format: RGB444 -> RGB888 converts through the same expansion (a). */
  dst888 = lk_image_mut_new(g_cdst888, C_DW, C_DH, LK_FMT_RGB888, 0);
  CHECK(lk_image_region(&dst888, src, 2, 1, C_DW, C_DH) == LK_IMAGE_OK,
        "(c) the cross-format copy is accepted");
  {
    int wrong = 0;
    lk_image view888 = lk_image_mut_view(&dst888);
    for (j = 0; j < C_DH; j++) {
      for (i = 0; i < C_DW; i++) {
        const lk_rgba want = lk_image_at(src, 2 + i, 1 + j);
        const lk_rgba got = lk_image_at(view888, i, j);
        if (got.r != want.r || got.g != want.g || got.b != want.b)
          wrong++;
      }
    }
    CHECK(wrong == 0, "(c) RGB444 -> RGB888 converts exactly (%d wrong)", wrong);
  }

  /* Named refusals: the source rectangle leaves src, the rectangle does not fit
   * dst, a NULL destination, an empty rectangle. */
  CHECK(lk_image_region(&dst, src, 5, 1, 4, 4) == LK_IMAGE_ERR_BOUNDS,
        "(c) a source rectangle that leaves src is a bounds refusal");
  CHECK(lk_image_region(&dst, src, 0, 0, 5, 4) == LK_IMAGE_ERR_BOUNDS,
        "(c) a rectangle wider than dst is a bounds refusal");
  CHECK(lk_image_region(0, src, 0, 0, 4, 4) == LK_IMAGE_ERR_ARG,
        "(c) a NULL destination is an argument refusal");
  CHECK(lk_image_region(&dst, src, 0, 0, 0, 4) == LK_IMAGE_ERR_ARG,
        "(c) an empty rectangle is an argument refusal");
}

/* ── (d) the medallion, byte for byte against the pack's own sampler ─────
 *
 * Both frames start from the SAME freshly initialised core (lk_init draws the
 * same frame for both), so the comparison is of the two draws and nothing else:
 *
 *   core A: mount the pinned fixture, then lk_pack_draw_medallion at tick 0.
 *           The mount has already COPIED the 176x176 RGB444 artefact into the
 *           medallion snapshot (same format, UNDITHERED); the draw rotates
 *           (angle 0 at tick 0, so the inverse map is the identity), clips to
 *           radius 88 and quantises at the DESTINATION pixel.
 *   core B: lk_image_draw of the SAME bytes into the medallion's own square.
 *
 * The destination square is (CX - r, CY - r, 176, 176): 176 = 2r = the snapshot's
 * width, so the nearest-neighbour map is the identity, and both painters hand
 * the same RGB444 texel to the same quantiser at the same PANEL pixel — which
 * is the whole of the dither move, stated as an equality the gate can check.
 *
 * The sampler walks dx, dy in [-r, +r] and clamps its snapshot coordinate, so
 * its rim column and row fall outside the image's 176-wide square. Those are
 * the sampler's edge path, not the image's shape; only the square is compared. */
static int diff_inside(const uint8_t *a, const uint8_t *b, int x0, int y0, int w,
                       int h) {
  int i, j, n = 0;
  for (j = 0; j < h; j++) {
    for (i = 0; i < w; i++) {
      const size_t at = ((size_t)(y0 + j) * LK_COLOR_W + (size_t)(x0 + i)) * 3u;
      if (a[at] != b[at] || a[at + 1u] != b[at + 1u] || a[at + 2u] != b[at + 2u])
        n++;
    }
  }
  return n;
}

static void gate_medallion(void) {
  static uint8_t art[2u * LK_MEDALLION_D * LK_MEDALLION_D];
  lk_core *ca, *cb;
  lk_image med;
  uint16_t aw = 0, ah = 0, afmt = 0;
  const int x0 = LK_RADIAL_CX - LK_MEDALLION_R;
  const int y0 = LK_RADIAL_CY - LK_MEDALLION_R;
  int rows, painted, inside;

  if (!load_pack(PACK_PATH, g_pack, sizeof(g_pack), &g_pack_len, 0, 1))
    return;

  ca = lk_init(g_arena_a, sizeof(g_arena_a), 0);
  cb = lk_init(g_arena_b, sizeof(g_arena_b), 0);
  CHECK(ca != 0 && cb != 0, "(d) two cores");
  if (ca == 0 || cb == 0)
    return;

  CHECK(lk_pack_mount(ca, g_pack, g_pack_len) == LK_PACK_OK,
        "(d) the fixture pack mounts");
  CHECK(lk_pack_medallion_ready(ca) == 1,
        "(d) the mount armed the medallion snapshot");
  CHECK(lk_pack_art(ca, lk_pack_current(ca), LK_PACK_ART_MEDALLION, art,
                    (uint32_t)sizeof(art), &aw, &ah, &afmt) == LK_PACK_OK &&
            aw == (uint16_t)LK_MEDALLION_D && ah == (uint16_t)LK_MEDALLION_D &&
            afmt == 1u,
        "(d) the pack's MEDALLION is 176x176 RGB444 (got %ux%u fmt %u)",
        (unsigned)aw, (unsigned)ah, (unsigned)afmt);
  /* Same starting frame: the two draws are the only difference from here on. */
  CHECK(memcmp(ca->work, cb->work, WORK_BYTES) == 0,
        "(d) both cores start from the same frame (mounting draws nothing)");

  med = lk_image_new(art, LK_MEDALLION_D, LK_MEDALLION_D, LK_FMT_RGB444, 0);
  CHECK(med.px == art && med.stride == 2u * LK_MEDALLION_D,
        "(d) the artefact binds as a 176x176 RGB444 image (stride %u)",
        (unsigned)med.stride);

  /* The reference: the pack's own sampler, at tick 0 (angle 0). */
  CHECK(lk_medallion_angle(ca) == 0, "(d) the reference frame is at angle 0");
  rows = lk_pack_draw_medallion(ca, LK_RADIAL_CX, LK_RADIAL_CY, LK_MEDALLION_R);
  CHECK(rows == LK_MEDALLION_D + 1,
        "(d) the sampler paints its 2r+1 rows (got %d, want %d)", rows,
        LK_MEDALLION_D + 1);

  /* The class: the same bytes into the medallion's own square. */
  painted = lk_image_draw(cb, med, x0, y0, LK_MEDALLION_D, LK_MEDALLION_D, 255);
  CHECK(painted > 20000,
        "(d) lk_image_draw painted the medallion's interior (%d pixels)",
        painted);

  inside = diff_inside(ca->work, cb->work, x0, y0, LK_MEDALLION_D,
                       LK_MEDALLION_D);
  printf("image-gate: (d) work diff inside the image's square = %d\n", inside);
  CHECK(inside == 0,
        "(d) BYTE FOR BYTE: every pixel of the medallion the image's own square "
        "reaches is identical to the sampler's (%d differ)",
        inside);

  /* And the same claim on the packed panel frame, which is what ships. */
  c_quantize_frame(&ca->cc, lk_tokens_dither_get(ca));
  c_quantize_frame(&cb->cc, lk_tokens_dither_get(cb));
  {
    int fb_inside = 0, x, y;
    for (y = 0; y < LK_COLOR_H; y++) {
      for (x = 0; x < LK_COLOR_W; x++) {
        const size_t at = (size_t)y * LK_COLOR_W + (size_t)x;
        if (ca->fb[at] == cb->fb[at])
          continue;
        if (x >= x0 && x < x0 + LK_MEDALLION_D && y >= y0 &&
            y < y0 + LK_MEDALLION_D)
          fb_inside++;
      }
    }
    printf("image-gate: (d) panel frame diff: inside = %d; "
           "sampler hash %016llx, image hash %016llx\n", fb_inside,
           (unsigned long long)gfx_hash_frame(ca->fb, FB_BYTES),
           (unsigned long long)gfx_hash_frame(cb->fb, FB_BYTES));
    CHECK(fb_inside == 0,
          "(d) the RGB222 panel frame agrees inside the image's square too "
          "(%d differ)", fb_inside);
  }

  /* The clip is real: nothing inside the destination square but outside the
   * circle was painted at all. Compared against the same core's frame before
   * the draw, which is the sampler's own untouched pixels. */
  {
    int leak = 0, i, j;
    for (j = 0; j < LK_MEDALLION_D; j++) {
      for (i = 0; i < LK_MEDALLION_D; i++) {
        const int dx = x0 + i - LK_RADIAL_CX;
        const int dy = y0 + j - LK_RADIAL_CY;
        const size_t at = ((size_t)(y0 + j) * LK_COLOR_W + (size_t)(x0 + i)) * 3u;
        if (lk_medallion_inside(dx, dy))
          continue;
        if (cb->work[at] != ca->work[at] || cb->work[at + 1u] != ca->work[at + 1u] ||
            cb->work[at + 2u] != ca->work[at + 2u])
          leak++;
      }
    }
    CHECK(leak == 0,
          "(d) the draw leaks no pixel past radius 88 (%d leaked)", leak);
  }
}

/* ── (e) the cover path is unchanged ─────────────────────────────────────
 *
 * A 240x240 RGB222 cover (the panel work buffer's own packing) bound twice: once
 * by raw pointer, exactly as a host binds it today, and once through lk_image's
 * own px/stride/h. lk_cover_resample + lk_cover_blit_medallion must produce the
 * SAME frame both ways — the handle is not the pixels, so wrapping them cannot
 * move one. The expansion claim is checked here on the packed cover as well. */
static uint8_t g_cover[(size_t)LK_COLOR_W * LK_COLOR_H];

static void fill_cover(void) {
  int x, y;
  for (y = 0; y < LK_COLOR_H; y++)
    for (x = 0; x < LK_COLOR_W; x++)
      g_cover[(size_t)y * LK_COLOR_W + (size_t)x] =
          (uint8_t)(((x * 7 + y * 13 + ((x * y) >> 3)) & 0x3C) |
                    ((x >> 2) & 3));
}

static void gate_cover_rgb222(void) {
  lk_core *ca = lk_init(g_arena_a, sizeof(g_arena_a), 0);
  lk_core *cb = lk_init(g_arena_b, sizeof(g_arena_b), 0);
  lk_image cover;
  int ra, rb, i, wrong = 0;

  CHECK(ca != 0 && cb != 0, "(e) two cores");
  if (ca == 0 || cb == 0)
    return;
  fill_cover();
  cover = lk_image_new(g_cover, LK_COLOR_W, LK_COLOR_H, LK_FMT_RGB222, 0);
  CHECK(cover.px == g_cover && cover.w == LK_COLOR_W && cover.h == LK_COLOR_H &&
            cover.stride == LK_COLOR_W,
        "(e) a 240x240 RGB222 cover binds as one byte per pixel (stride %u)",
        (unsigned)cover.stride);

  /* The expansion, computed here: level * 255 / 3, i.e. level * 85. */
  for (i = 0; i < 4; i++) {
    static const int pts[4][2] = {{0, 0},
                                  {LK_COLOR_W - 1, 0},
                                  {0, LK_COLOR_H - 1},
                                  {LK_COLOR_W / 2, LK_COLOR_H / 2}};
    const int x = pts[i][0];
    const int y = pts[i][1];
    const uint8_t v = g_cover[(size_t)y * LK_COLOR_W + (size_t)x];
    const uint32_t lv[3] = {(uint32_t)((v >> 4) & 3u), (uint32_t)((v >> 2) & 3u),
                            (uint32_t)(v & 3u)};
    const lk_rgba got = lk_image_at(cover, x, y);
    if (got.r != (uint8_t)(lv[0] * 255u / 3u) ||
        got.g != (uint8_t)(lv[1] * 255u / 3u) ||
        got.b != (uint8_t)(lv[2] * 255u / 3u) || got.a != 255u)
      wrong++;
  }
  CHECK(wrong == 0, "(e) RGB222 expands as level * 85 (%d wrong)", wrong);

  /* Same bytes, two ways of naming them. */
  lk_cover_bind(ca, g_cover, LK_COLOR_W, LK_COLOR_H);
  lk_cover_bind(cb, cover.px, (int)cover.stride, (int)cover.h);
  CHECK(ca->cover_src == cb->cover_src && ca->cover_stride == cb->cover_stride &&
            ca->cover_h == cb->cover_h,
        "(e) both bindings name the same bytes, stride and height");

  ra = lk_cover_blit_medallion(ca, LK_RADIAL_CX, LK_RADIAL_CY, LK_MEDALLION_R);
  rb = lk_cover_blit_medallion(cb, LK_RADIAL_CX, LK_RADIAL_CY, LK_MEDALLION_R);
  CHECK(ra == rb && ra == LK_MEDALLION_D + 1,
        "(e) the cover medallion draws the same rows both ways (%d vs %d)", ra,
        rb);
  CHECK(memcmp(ca->work, cb->work, WORK_BYTES) == 0,
        "(e) the working buffer is byte-identical: the handle moved nothing");

  c_quantize_frame(&ca->cc, lk_tokens_dither_get(ca));
  c_quantize_frame(&cb->cc, lk_tokens_dither_get(cb));
  CHECK(memcmp(ca->fb, cb->fb, FB_BYTES) == 0,
        "(e) the packed panel frame is byte-identical");
  {
    int inked = 0;
    for (i = 0; i < (int)FB_BYTES; i++)
      if (ca->fb[i] != 0u)
        inked++;
    CHECK(inked > 1000,
          "(e) and the frame is not blank, so the comparison means something "
          "(%d inked bytes)", inked);
    printf("image-gate: (e) cover frame hash %016llx (%d inked panel bytes)\n",
           (unsigned long long)gfx_hash_frame(ca->fb, FB_BYTES), inked);
  }
}

/* (f) THE REFLECTION: lk_image_draw_reflect is the cover, flipped and
 * faded. A 4x4 RGB888 art (rows black/green/blue/white, top to bottom)
 * reflected into (110,100,4,4) at base 255 must read: j=0 white (the
 * source's LAST row — unflipped would be black), j=3 unchanged (alpha
 * faded to 0), and the middle rows strictly dimmer as j grows. A second
 * pass at the CoverFlow centre rect (56,184,128,16) proves the mirrored
 * disc clip: the axis pixel (120,184) paints, the square corners
 * (56,184)/(183,199) stay black. Expectations are in-run geometry, not
 * a re-pin: flip, fade and clip are the claims. */
static void gate_reflect(void) {
  static uint8_t art[4u * 4u * 3u];
  lk_core *c = lk_init(g_arena_a, sizeof(g_arena_a), 0);
  lk_image img;
  lk_image_mut wdst;
  lk_image work;
  int painted;
  int py;

  CHECK(c != 0, "(f) init");
  if (c == 0)
    return;
  CHECK(lk_image_draw_reflect(0, lk_image_new(art, 4, 4, LK_FMT_RGB888, 0),
                              110, 100, 4, 4, 255) == LK_IMAGE_ERR_ARG,
        "(f) a NULL core is a named argument refusal");
  /* Rows by source row: 0 black, 1 green, 2 blue, 3 white. */
  for (py = 0; py < 4; py++) {
    int i;
    for (i = 0; i < 4; i++) {
      uint8_t *p = art + ((size_t)py * 4u + (size_t)i) * 3u;
      p[0] = py == 3 ? 255u : 0u;
      p[1] = py == 1 || py == 3 ? 255u : 0u;
      p[2] = py == 2 || py == 3 ? 255u : 0u;
    }
  }
  img = lk_image_new(art, 4, 4, LK_FMT_RGB888, 0);
  CHECK(img.px == art && img.w == 4u && img.h == 4u, "(f) the 4x4 art binds");
  memset(c->work, 0, WORK_BYTES);
  painted = lk_image_draw_reflect(c, img, 110, 100, 4, 4, 255);
  /* 12, not 16: row j=3 has alpha 0 and is skipped, not handed to c_point. */
  CHECK(painted == 12, "(f) a 4x4 reflection hands 12 pixels to c_point (%d)",
        painted);
  wdst = lk_image_mut_new(c->work, LK_COLOR_W, LK_COLOR_H, LK_FMT_RGB888, 0);
  work = lk_image_mut_view(&wdst);
  {
    const lk_rgba j0 = lk_image_at(work, 110, 100);
    const lk_rgba j3 = lk_image_at(work, 110, 103);
    const lk_rgba j1 = lk_image_at(work, 110, 101);
    const lk_rgba j2 = lk_image_at(work, 110, 102);
    /* j=0 shows the source's BOTTOM row (white at alpha 255): flip. */
    CHECK(j0.r == 255u && j0.g == 255u && j0.b == 255u,
          "(f) row 0 is the flipped bottom row (white), got %u,%u,%u",
          (unsigned)j0.r, (unsigned)j0.g, (unsigned)j0.b);
    /* j=3 (alpha 0) leaves black untouched. */
    CHECK(j3.r == 0u && j3.g == 0u && j3.b == 0u,
          "(f) row 3 fades to zero, got %u,%u,%u", (unsigned)j3.r,
          (unsigned)j3.g, (unsigned)j3.b);
    /* Middle rows: partial ink, strictly fainter toward the bottom. */
    CHECK(j1.b > 0u && j1.b < 255u && j2.g > 0u && j2.g < 255u,
          "(f) middle rows are partial (faded), got j1.b=%u j2.g=%u",
          (unsigned)j1.b, (unsigned)j2.g);
    CHECK((int)j1.b > (int)j2.g,
          "(f) the fade is monotone: row 1 (b=%u) out-inks row 2 (g=%u)",
          (unsigned)j1.b, (unsigned)j2.g);
  }
  /* The centre-reflection disc clip, at coverflow.c's own rect. */
  memset(c->work, 0, WORK_BYTES);
  painted = lk_image_draw_reflect(c, img, LK_COVERFLOW_CX - LK_COVERFLOW_CENTER_R,
                                  LK_COVERFLOW_CY + LK_COVERFLOW_CENTER_R,
                                  LK_COVERFLOW_CENTER_D, LK_COVERFLOW_REFLECT_H,
                                  LK_COVERFLOW_REFLECT_ALPHA);
  CHECK(painted > 0 && painted < LK_COVERFLOW_CENTER_D * LK_COVERFLOW_REFLECT_H,
        "(f) the clipped reflection paints a subset of the square (%d)",
        painted);
  {
    const lk_rgba axis = lk_image_at(work, LK_COVERFLOW_CX,
                                     LK_COVERFLOW_CY + LK_COVERFLOW_CENTER_R);
    const lk_rgba corner_tl =
        lk_image_at(work, LK_COVERFLOW_CX - LK_COVERFLOW_CENTER_R,
                    LK_COVERFLOW_CY + LK_COVERFLOW_CENTER_R);
    const lk_rgba corner_br = lk_image_at(
        work, LK_COVERFLOW_CX + LK_COVERFLOW_CENTER_R - 1,
        LK_COVERFLOW_CY + LK_COVERFLOW_CENTER_R + LK_COVERFLOW_REFLECT_H - 1);
    CHECK(axis.r > 0u || axis.g > 0u || axis.b > 0u,
          "(f) the reflection axis pixel paints (%u,%u,%u)", (unsigned)axis.r,
          (unsigned)axis.g, (unsigned)axis.b);
    CHECK(corner_tl.r == 0u && corner_tl.g == 0u && corner_tl.b == 0u,
          "(f) square corner (56,184) stays black");
    CHECK(corner_br.r == 0u && corner_br.g == 0u && corner_br.b == 0u,
          "(f) square corner (183,199) stays black");
  }
  CHECK(lk_image_draw_reflect(c, img, 110, 100, 4, 4, 0) == 0,
        "(f) base opacity 0 paints nothing");
}

/* ── (g) ONE angle/dither decision, two engines, one frame hash ────────
 *
 * The sprite engine is the normal path when a store is installed; the direct
 * loop is the fallback when the same store refuses the art. Both are driven
 * from one medallion_plan (angle, ordered dither), so at a NON-ZERO angle
 * the packed frame must be byte-identical. The hash is taken over the whole
 * panel, not a sampled rect: a one-pixel divergence in either engine fails. */
static void gate_medallion_engines(void) {
  static gfx_res_store blocked;
  static gfx_res_store ready;
  lk_core *direct, *sprite;
  uint64_t hd, hs;
  int i;

  if (!load_pack(PACK_PATH, g_pack, sizeof(g_pack), &g_pack_len, 0, 1))
    return;
  direct = lk_init(g_arena_a, sizeof(g_arena_a), 0);
  sprite = lk_init(g_arena_b, sizeof(g_arena_b), 0);
  CHECK(direct != 0 && sprite != 0, "(g) two cores for the two engines");
  if (direct == 0 || sprite == 0)
    return;
  CHECK(lk_pack_mount(direct, g_pack, g_pack_len) == LK_PACK_OK &&
            lk_pack_mount(sprite, g_pack, g_pack_len) == LK_PACK_OK,
        "(g) both cores mount the same fixture");

  /* The STORE DOOR inits what it is given, so fill the slots AFTER the bind:
   * every slot is occupied by another id, and the sprite declare/refuse path
   * falls through to the direct loop without changing the frame's state. */
  CHECK(lk_sketch_res_store(direct, &blocked) == GFX_OP_OK &&
            lk_sketch_res_store(sprite, &ready) == GFX_OP_OK,
        "(g) one store refuses the art, the other accepts it");
  for (i = 0; i < GFX_RES_SLOTS; i++) {
    blocked.slot[i].used = 1u;
    blocked.slot[i].id = (uint16_t)(111u + (uint16_t)i);
  }

  direct->tick = 180u; /* 3 whole seconds: a non-zero rotation */
  sprite->tick = 180u;
  CHECK(lk_medallion_angle(direct) == 3 * LK_MEDALLION_STEP_BAM &&
            lk_medallion_angle(sprite) == 3 * LK_MEDALLION_STEP_BAM,
        "(g) both engines read the same non-zero angle");
  CHECK(memcmp(direct->work, sprite->work, WORK_BYTES) == 0,
        "(g) both starts are the same frame");
  {
    int rd = lk_pack_draw_medallion(direct, LK_RADIAL_CX, LK_RADIAL_CY,
                                    LK_MEDALLION_R);
    int rs = lk_pack_draw_medallion(sprite, LK_RADIAL_CX, LK_RADIAL_CY,
                                    LK_MEDALLION_R);
    CHECK(rd > 0 && rs > 0,
          "(g) both engines actually painted (%d vs %d rows)", rd, rs);
    CHECK(rd == rs, "(g) both engines paint the same rows");
  }
  {
    int sprite_used = 0, direct_used = 0;
    for (i = 0; i < GFX_RES_SLOTS; i++) {
      if (ready.slot[i].used != 0u && ready.slot[i].id == 0xE000u)
        sprite_used = 1;
      if (blocked.slot[i].id == 0xE000u)
        direct_used = 1;
    }
    CHECK(sprite_used == 1 && direct_used == 0,
          "(g) the sprite engine got the art; the blocked store did not");
  }
  c_quantize_frame(&direct->cc, lk_tokens_dither_get(direct));
  c_quantize_frame(&sprite->cc, lk_tokens_dither_get(sprite));
  hd = gfx_hash_frame(direct->fb, FB_BYTES);
  hs = gfx_hash_frame(sprite->fb, FB_BYTES);
  printf("image-gate: (g) direct %016llx sprite %016llx\n",
         (unsigned long long)hd, (unsigned long long)hs);
  CHECK(hd == hs,
        "(g) ONE frame hash pins both engines (%016llx vs %016llx)",
        (unsigned long long)hd, (unsigned long long)hs);
}

int main(void) {
  printf("image-gate: lk_image (leafos_image.h) — the handle, the pixel, the "
         "rectangle, the draw\n");
  gate_layout();
  gate_expand_rgb444();
  gate_put_touch();
  gate_region();
  gate_medallion();
  gate_medallion_engines();
  gate_cover_rgb222();
  gate_reflect();
  if (lk_test_failures != 0) {
    printf("image-gate: %d failure(s)\n", lk_test_failures);
    return 1;
  }
  printf("image-gate: PASS\n");
  return 0;
}
