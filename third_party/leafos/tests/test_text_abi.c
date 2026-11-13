/* test_text_abi.c — the text-metrics ABI gate (docs/GLYPH_RUN.md §5).
 *
 * THE BUG THIS EXISTS FOR: the font compiler emitted a 14-byte glyph record
 * (`cp, adv_fu, bear_x_fu, bear_y_fu, atlas_index, w_px, h_px, flags`) while
 * layout assumed a 12-byte one (`codepoint, atlas_index, adv, bearing_x,
 * bearing_y, reserved`). Both are all-2-byte-aligned integers, so a generated
 * header dropped into leafos COMPILED and was read as a different table — a
 * silent-corruption bug with no compile error and no assertion.
 *
 * The gate now compiles an AUTHENTIC generated table (tests/fixtures/
 * sepia_demo.h, emitted by sepia/tools/fontbake/fontbake.py from PP Neue
 * Montreal Book, 24 codepoints) in the same translation unit as leafos's
 * `lk_text_metrics.h` mirror, and static-asserts EVERY field offset and both
 * sizes. Then it reads the table at run time through leafos's type and checks
 * values the compiler is known to have emitted, so a same-offsets-but-
 * different-meaning edit cannot pass either.
 *
 * How both definitions fit in one TU: both headers name the record
 * `sepia_glyph_t`, and a typedef may not be redefined. So the fixture's
 * typedefs are renamed to private spellings by macros around the include and
 * the co-existence opt-out (`SEPIA_METRICS_NO_TYPES`, which lk_text_metrics.h
 * defines) is lifted. The emitted initialisers are positional, so the data is
 * untouched — this file is comparing two DEFINITIONS, field for field, which
 * is exactly what can no longer be allowed to drift.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "leafos/lk_text_metrics.h" /* leafos's definition + NO_TYPES */

#undef SEPIA_METRICS_NO_TYPES /* let the fixture declare its own types ... */
#define sepia_glyph_t sepia_demo_glyph_t /* ... under private names */
#define sepia_kern_t sepia_demo_kern_t
#define sepia_font_t sepia_demo_font_t
#define SEPIA_METRICS_IMPLEMENT 1
#include "fixtures/sepia_demo.h"
#undef sepia_glyph_t
#undef sepia_kern_t
#undef sepia_font_t

/* ── the gate: every field, every offset, both sizes ─────────────────────── */

_Static_assert(sizeof(sepia_demo_glyph_t) == sizeof(sepia_glyph_t),
               "generated glyph record and lk_text_metrics.h disagree on size");
_Static_assert(sizeof(sepia_demo_glyph_t) == 16,
               "the authoritative glyph record is 16 bytes");
_Static_assert(offsetof(sepia_demo_glyph_t, codepoint) ==
                   offsetof(sepia_glyph_t, codepoint),
               "glyph.codepoint offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_glyph_t, adv_fu) ==
                   offsetof(sepia_glyph_t, adv_fu),
               "glyph.adv_fu offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_glyph_t, bear_x_fu) ==
                   offsetof(sepia_glyph_t, bear_x_fu),
               "glyph.bear_x_fu offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_glyph_t, bear_y_fu) ==
                   offsetof(sepia_glyph_t, bear_y_fu),
               "glyph.bear_y_fu offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_glyph_t, atlas_x) ==
                   offsetof(sepia_glyph_t, atlas_x),
               "glyph.atlas_x offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_glyph_t, atlas_y) ==
                   offsetof(sepia_glyph_t, atlas_y),
               "glyph.atlas_y offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_glyph_t, w_px) ==
                   offsetof(sepia_glyph_t, w_px),
               "glyph.w_px offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_glyph_t, h_px) ==
                   offsetof(sepia_glyph_t, h_px),
               "glyph.h_px offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_glyph_t, atlas_index) ==
                   offsetof(sepia_glyph_t, atlas_index),
               "glyph.atlas_index offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_glyph_t, flags) ==
                   offsetof(sepia_glyph_t, flags),
               "glyph.flags offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_glyph_t, reserved) ==
                   offsetof(sepia_glyph_t, reserved),
               "glyph.reserved offset differs between the two headers");

_Static_assert(sizeof(sepia_demo_kern_t) == sizeof(sepia_kern_t) &&
                   sizeof(sepia_demo_kern_t) == 6,
               "kern record: both headers must agree on 6 bytes");
_Static_assert(offsetof(sepia_demo_kern_t, left_cp) ==
                   offsetof(sepia_kern_t, left_cp),
               "kern.left_cp offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_kern_t, right_cp) ==
                   offsetof(sepia_kern_t, right_cp),
               "kern.right_cp offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_kern_t, kern_fu) ==
                   offsetof(sepia_kern_t, kern_fu),
               "kern.kern_fu offset differs between the two headers");

_Static_assert(sizeof(sepia_demo_font_t) == sizeof(sepia_font_t),
               "face record: both headers must agree on its size");
_Static_assert(offsetof(sepia_demo_font_t, glyphs) ==
                   offsetof(sepia_font_t, glyphs),
               "face.glyphs offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_font_t, kerns) ==
                   offsetof(sepia_font_t, kerns),
               "face.kerns offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_font_t, glyph_count) ==
                   offsetof(sepia_font_t, glyph_count),
               "face.glyph_count offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_font_t, kern_count) ==
                   offsetof(sepia_font_t, kern_count),
               "face.kern_count offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_font_t, upm) == offsetof(sepia_font_t, upm),
               "face.upm offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_font_t, ascender_fu) ==
                   offsetof(sepia_font_t, ascender_fu),
               "face.ascender_fu offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_font_t, descender_fu) ==
                   offsetof(sepia_font_t, descender_fu),
               "face.descender_fu offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_font_t, linegap_fu) ==
                   offsetof(sepia_font_t, linegap_fu),
               "face.linegap_fu offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_font_t, pxrange_q8) ==
                   offsetof(sepia_font_t, pxrange_q8),
               "face.pxrange_q8 offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_font_t, bake_px) ==
                   offsetof(sepia_font_t, bake_px),
               "face.bake_px offset differs between the two headers");
_Static_assert(offsetof(sepia_demo_font_t, reserved) ==
                   offsetof(sepia_font_t, reserved),
               "face.reserved offset differs between the two headers");

/* ── run-time: read the AUTHENTIC table through leafos's type ───────────── */

#define CHECK(cond, what)                                                      \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("FAIL %s (%s:%d)\n", (what), __FILE__, __LINE__);                 \
      failures += 1;                                                           \
    }                                                                          \
  } while (0)

int main(void) {
  int failures = 0;
  /* The same bytes, seen as leafos's type. If any offset differed, these
   * fields would be different numbers (or the static asserts above would have
   * failed the build). */
  const sepia_glyph_t *g =
      (const sepia_glyph_t *)(const void *)sepia_glyphs_ppneuemontreal_book;
  const sepia_kern_t *k =
      (const sepia_kern_t *)(const void *)sepia_kern_ppneuemontreal_book;
  const sepia_font_t *f =
      (const sepia_font_t *)(const void *)&sepia_font_ppneuemontreal_book;
  uint32_t i;
  int saw_kern = 0;
  int cells_ok = 1;
  int sorted = 1;

  printf("TEXTABI glyph_size=%d kern_size=%d face_size=%d "
         "glyph_off=%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n",
         (int)sizeof(sepia_glyph_t), (int)sizeof(sepia_kern_t),
         (int)sizeof(sepia_font_t), (int)offsetof(sepia_glyph_t, codepoint),
         (int)offsetof(sepia_glyph_t, adv_fu),
         (int)offsetof(sepia_glyph_t, bear_x_fu),
         (int)offsetof(sepia_glyph_t, bear_y_fu),
         (int)offsetof(sepia_glyph_t, atlas_x),
         (int)offsetof(sepia_glyph_t, atlas_y),
         (int)offsetof(sepia_glyph_t, w_px), (int)offsetof(sepia_glyph_t, h_px),
         (int)offsetof(sepia_glyph_t, atlas_index),
         (int)offsetof(sepia_glyph_t, flags),
         (int)offsetof(sepia_glyph_t, reserved));

  /* The fixture is authentic output, not a hand-typed table: 23 codepoints
   * and the face's real metrics. Pin the shape so a truncated or substituted
   * fixture is a red gate. */
  CHECK(f->glyph_count == 24u, "the demo fixture carries 24 glyphs");
  CHECK(f->kern_count == 200u, "the demo fixture carries 200 GPOS kern pairs");
  CHECK(f->upm == 1000, "the demo fixture's upm is the real design grid");
  CHECK(f->ascender_fu == 958 && f->descender_fu == -242,
        "the demo fixture carries the face's real vertical metrics");
  CHECK(f->bake_px == 32 && f->pxrange_q8 == 1024,
        "the demo fixture carries bake_px 32 / pxrange 4 px");

  for (i = 0; i < f->glyph_count; i++) {
    if (i > 0 && g[i].codepoint <= g[i - 1].codepoint)
      sorted = 0;
    if ((int)g[i].atlas_x + (int)g[i].w_px > 255 ||
        (int)g[i].atlas_y + (int)g[i].h_px > 255)
      cells_ok = 0;
    if (g[i].reserved != 0u)
      sorted = 0;
  }
  CHECK(sorted, "every glyph is ascending by codepoint, reserved == 0");
  CHECK(cells_ok, "no atlas cell corner leaves the uint8 range (no wrap)");

  /* Read one known glyph: '0' (U+0030) is the second record in the emitted
   * table, adv 615 fu, cell 21x28 at (34,59) — values read out of the REAL
   * bake, through leafos's struct. */
  CHECK(g[1].codepoint == 0x0030u && g[1].adv_fu == 615 && g[1].w_px == 21 &&
            g[1].h_px == 28,
        "U+0030 reads as the compiler emitted it (adv 615, cell 21x28)");
  for (i = 0; i < f->kern_count; i++)
    if (k[i].left_cp == 0x0041u && k[i].right_cp == 0x0056u && k[i].kern_fu != 0)
      saw_kern = 1;
  CHECK(saw_kern, "the A+V kern pair reads back from the emitted table");
  printf("TEXTABI glyphs=%u kerns=%u first_cp=%u zeroadv=%d av_kern=%d\n",
         (unsigned)f->glyph_count, (unsigned)f->kern_count,
         (unsigned)g[0].codepoint, (int)g[1].adv_fu, saw_kern);

  if (failures != 0) {
    printf("text-metrics-abi: FAIL (%d)\n", failures);
    return 1;
  }
  printf("text-metrics-abi: PASS — the generated record and the consumer's "
         "mirror agree on every field\n");
  return 0;
}
