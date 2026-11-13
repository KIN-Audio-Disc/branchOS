/* lk_text_metrics.h — the metrics table layout consumes (docs/GLYPH_RUN.md).
 *
 * This header is the SHAPE a font compiler emits, narrowed to what the
 * engine needs. It is deliberately its own header (not leafos_core.h) so a
 * generated `sepia_metrics.h` can replace the fixture tables the tests build
 * WITHOUT touching the core's public surface: the generator writes
 * `sepia_glyph_t[]`, `sepia_kern_t[]` and one `sepia_font_t`, and
 * `lk_text_bind_metrics` takes a pointer to it.
 *
 * ── The one record, and why it is mouthful-ugly on purpose ────────────────
 *
 * `sepia_glyph_t` is 16 bytes, alignment 2, NO padding, NO pointer:
 *
 *   off  field        type     meaning
 *   0    codepoint    u16      the Unicode scalar this glyph is addressed by
 *   2    adv_fu       i16      advance width, font units
 *   4    bear_x_fu    i16      ink-box left edge from the pen, y-down X
 *   6    bear_y_fu    i16      ink-box TOP edge, font units DOWN from the
 *                              baseline (negative = above it, i.e. an
 *                              ascender; a descender's box hangs below)
 *   8    atlas_x      u8       MSDF cell top-left column, baked px
 *   9    atlas_y      u8       MSDF cell top-left row, baked px
 *   10   w_px         u8       cell width, baked px
 *   11   h_px         u8       cell height, baked px
 *   12   atlas_index  u16      position in the atlas' glyph array
 *   14   flags        u8       bit0 = has ink; 0 = no coverage at all
 *   15   reserved     u8       must be 0; keeps the record a round 16 B
 *
 * The atlas rect is the part that makes a PACKED (non-uniform) atlas
 * samplable at all: `atlas_index` names a slot in the descriptor's glyph
 * array, but only `(atlas_x, atlas_y, w_px, h_px)` says where those pixels
 * are. Without it a renderer can find the cell's SIZE and never its origin.
 * `atlas_x/w` fit in a byte because a baked atlas is small (the reference
 * face's is 232x232); the emitter REFUSES a cell whose corner would leave
 * 0..255 rather than wrapping it, so a wider atlas is a format change and
 * never a silent misread.
 *
 * This exact layout was the bug this header now exists to prevent: the
 * compiler emitted 14 B with `cp` first and the consumer assumed 12 B with
 * `atlas_index` first. Every field was a 2-byte-aligned integer, so a
 * generated header dropped in compiled and was read WRONG — silently. The
 * numbers above are therefore asserted here and in the emitter, and
 * tests/test_text_abi.c compiles a real generated table (`sepia_demo.h`)
 * beside this header and static-asserts field offsets one by one.
 *
 * ── The other two records ────────────────────────────────────────────────
 *
 * `sepia_kern_t`: 6 bytes, alignment 2. `left_cp`/`right_cp` are adjacent
 * codepoints in draw order, `kern_fu` the SIGNED adjustment added to the pen
 * advance between them (negative pulls a pair together; A+V is the classic).
 * A pair the table does not name kerns by 0 — a miss is never an error and
 * never a fallback guess.
 *
 * `sepia_font_t`: the face. It holds two POINTERS to the arrays above (a
 * generated table declares them `static const` and points at them) plus the
 * authoring numbers. Pointers first, then 32-bit metrics, so no consumer
 * widens a field: on the host the record is 48 B, on wasm32 40 B, and it
 * never crosses the wasm ABI (the bridge assembles it from scalars —
 * GLYPH_RUN §4). The core never copies, allocates or owns the table:
 * `lk_text_bind_metrics` stores the pointer and validates the arithmetic it
 * is about to do.
 *
 *   upm          units per em (the ONE divisor; validated at bind)
 *   ascender_fu  above the baseline (positive), descender_fu below it
 *                (negative). Authoring numbers: layout reads neither.
 *   pxrange_q8   MSDF distance range in pixels x 256, and
 *   bake_px      the atlas' em size in pixels. These two are the SAMPLER's
 *                (src/text_raster.c): scale_q16 = (em_px << 16) / bake_px and
 *                screen_px_range_q8 = pxrange_q8 * em_px / bake_px. Layout
 *                reads neither — but they belong in this record because the
 *                sampler must never be told a scale the font compiler did not
 *                bake.
 *
 * All lengths are FONT UNITS. Converting them to panel pixels happens in Q16
 * fixed point, truncating toward zero (src/text.c / GLYPH_RUN.md §3).
 *
 * Sorted-order contract, both required for the binary searches in src/text.c:
 *   glyphs[]  strictly ascending by `codepoint` (and, by the atlas_index rule,
 *             the atlas descriptor's glyph array is in the same order);
 *   kerns[]   ascending by (left_cp << 16 | right_cp).
 * A table that violates either is simply searched badly (misses, never a
 * crash or a guess) — layout does not sort or validate order at run time.
 *
 * A face with NO kern-format table is a real case, not an error: `kerns` NULL
 * with `kern_count` 0 is legal and every pair then advances by the plain sum.
 * (The compiler's face is one of these: its kerning lives in GPOS, 2691
 * pairs, which the compiler BAKES into this record shape — layout reads one
 * sorted pair table and no other source.)
 *
 * ── Two headers, one layout, no `#include` between them ──────────────────
 *
 * leafos must not include sepia (the pin is one-way) and sepia must not name
 * leafos, so this file RESTATES the layout instead of borrowing it. The
 * restatement is not trusted: the numbers are `_Static_assert`ed below, and
 * the emitter asserts the same numbers in the file it writes. A program that
 * wants BOTH (leafos_core.h + a generated sepia_metrics.h) must include
 * leafos's header first: this file defines `SEPIA_METRICS_NO_TYPES`, which
 * the generated header honours by emitting only its data — so the two cannot
 * fight over the type names, and the data is compiled against THIS
 * definition. That is the whole co-existence rule.
 */
#ifndef LEAFOS_TEXT_METRICS_H
#define LEAFOS_TEXT_METRICS_H

#include <stddef.h>
#include <stdint.h>

/* Tell a generated sepia_metrics.h included LATER that the types it would
 * declare already exist here (see the co-existence rule above). */
#ifndef SEPIA_METRICS_NO_TYPES
#define SEPIA_METRICS_NO_TYPES 1
#endif

typedef struct {
  uint16_t codepoint;   /* Unicode scalar                        */
  int16_t  adv_fu;      /* advance width, font units             */
  int16_t  bear_x_fu;   /* ink left edge from the pen, y-down X   */
  int16_t  bear_y_fu;   /* ink TOP edge, font units DOWN from the
                         * baseline (negative = ascender)         */
  uint8_t  atlas_x;     /* MSDF cell top-left column, baked px   */
  uint8_t  atlas_y;     /* MSDF cell top-left row, baked px      */
  uint8_t  w_px;        /* cell width, baked px                  */
  uint8_t  h_px;        /* cell height, baked px                 */
  uint16_t atlas_index; /* position in the atlas' glyph array    */
  uint8_t  flags;       /* bit0 = has ink; 0 = no coverage       */
  uint8_t  reserved;    /* must be 0                             */
} sepia_glyph_t;

typedef struct {
  uint16_t left_cp, right_cp; /* sorted by (left_cp, right_cp) */
  int16_t  kern_fu;           /* SIGNED advance adjustment     */
} sepia_kern_t;

typedef struct {
  const sepia_glyph_t *glyphs;
  const sepia_kern_t  *kerns;
  uint32_t glyph_count;
  uint32_t kern_count;
  int32_t  upm;
  int32_t  ascender_fu;
  int32_t  descender_fu;
  int32_t  linegap_fu;
  int32_t  pxrange_q8;  /* MSDF distance range, pixels x 256 */
  uint8_t  bake_px;     /* MSDF em size in the atlas, pixels */
  uint8_t  reserved[3]; /* must be 0                         */
} sepia_font_t;

/* The ABI as literals — the same numbers the emitter writes into every
 * generated header. A field added, dropped or moved on either side is a build
 * error here instead of a table the core reads as a different table. */
_Static_assert(sizeof(sepia_glyph_t) == 16, "glyph record is 16 bytes");
_Static_assert(offsetof(sepia_glyph_t, codepoint) == 0, "glyph: codepoint");
_Static_assert(offsetof(sepia_glyph_t, adv_fu) == 2, "glyph: adv_fu");
_Static_assert(offsetof(sepia_glyph_t, bear_x_fu) == 4, "glyph: bear_x_fu");
_Static_assert(offsetof(sepia_glyph_t, bear_y_fu) == 6, "glyph: bear_y_fu");
_Static_assert(offsetof(sepia_glyph_t, atlas_x) == 8, "glyph: atlas_x");
_Static_assert(offsetof(sepia_glyph_t, atlas_y) == 9, "glyph: atlas_y");
_Static_assert(offsetof(sepia_glyph_t, w_px) == 10, "glyph: w_px");
_Static_assert(offsetof(sepia_glyph_t, h_px) == 11, "glyph: h_px");
_Static_assert(offsetof(sepia_glyph_t, atlas_index) == 12, "glyph: atlas_index");
_Static_assert(offsetof(sepia_glyph_t, flags) == 14, "glyph: flags");
_Static_assert(offsetof(sepia_glyph_t, reserved) == 15, "glyph: reserved");
_Static_assert(sizeof(sepia_kern_t) == 6, "kern record is 6 bytes");
_Static_assert(offsetof(sepia_kern_t, right_cp) == 2, "kern: right_cp");
_Static_assert(offsetof(sepia_kern_t, kern_fu) == 4, "kern: kern_fu");

#endif /* LEAFOS_TEXT_METRICS_H */
