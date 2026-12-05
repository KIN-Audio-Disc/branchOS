/* sepia.h — the public MSDF runtime API.
 *
 * Sepia turns a positioned glyph run plus an RGB MSDF atlas into 8-bit
 * coverage rows. It owns the metric ABI (sepia_metrics.h), slot lookup, atlas
 * validation, the Q16/Q8 box/rotation/sample math, both sampling passes (glyph
 * and drop shadow) and row production. It knows NOTHING about a palette, a
 * canvas, a panel driver, file I/O, allocation, floats or libm: the consumer
 * supplies the atlas pointer, a row buffer, a BAM16 trig callback and a row
 * sink, and remains the owner of every byte outside those rows.
 *
 * All arithmetic is int64_t intermediates, Q16.16 angles/positions and Q8
 * fractions. There is no rounding rule other than truncation toward zero,
 * the two explicit floor/ceil box edges, and the +128>>8 bilinear lerp. That
 * is what makes a frame byte-identical on host and wasm32.
 */
#ifndef SEPIA_H
#define SEPIA_H

#include <stddef.h>
#include <stdint.h>

#include "sepia/sepia_metrics.h"
#include "sepia/sepia_version.h"

/* The run is a 14 B wire record (leafOS's layout emits it). Sepia owns its
 * shape so there is no second ABI in the consumer. `color` is a CONSUMER token
 * slot: Sepia carries it through unchanged and never interprets it. */
typedef struct {
  uint16_t atlas_index;
  int16_t x, y;
  uint16_t angle_bam16;
  uint16_t em_q8;
  uint8_t color;
  uint8_t flags;
  uint8_t frac_x, frac_y;
} sepia_run_t;

/* Drop-shadow parameters, 12 B with no padding. An all-zero record is shadow
 * OFF and byte-identical to no shadow pass at all. `colour` is, again, a
 * consumer token slot; opacity only gates the pass here, the consumer scales
 * its own paint alpha. */
typedef struct {
  uint8_t enable;
  uint8_t colour;
  uint8_t opacity;
  uint8_t reserved;
  uint16_t angle_bam16;
  int16_t distance_q8;
  uint16_t blur_q8;
  int16_t grow_q8;
} sepia_shadow_t;

_Static_assert(sizeof(sepia_run_t) == 14, "a glyph run is 14 bytes");
_Static_assert(offsetof(sepia_run_t, atlas_index) == 0, "run: atlas_index");
_Static_assert(offsetof(sepia_run_t, x) == 2, "run: x");
_Static_assert(offsetof(sepia_run_t, y) == 4, "run: y");
_Static_assert(offsetof(sepia_run_t, angle_bam16) == 6, "run: angle_bam16");
_Static_assert(offsetof(sepia_run_t, em_q8) == 8, "run: em_q8");
_Static_assert(offsetof(sepia_run_t, color) == 10, "run: color");
_Static_assert(offsetof(sepia_run_t, flags) == 11, "run: flags");
_Static_assert(offsetof(sepia_run_t, frac_x) == 12, "run: frac_x");
_Static_assert(offsetof(sepia_run_t, frac_y) == 13, "run: frac_y");
_Static_assert(sizeof(sepia_shadow_t) == 12, "a text shadow is 12 bytes");
_Static_assert(offsetof(sepia_shadow_t, enable) == 0, "shadow: enable");
_Static_assert(offsetof(sepia_shadow_t, colour) == 1, "shadow: colour");
_Static_assert(offsetof(sepia_shadow_t, opacity) == 2, "shadow: opacity");
_Static_assert(offsetof(sepia_shadow_t, reserved) == 3, "shadow: reserved");
_Static_assert(offsetof(sepia_shadow_t, angle_bam16) == 4, "shadow: angle");
_Static_assert(offsetof(sepia_shadow_t, distance_q8) == 6, "shadow: distance");
_Static_assert(offsetof(sepia_shadow_t, blur_q8) == 8, "shadow: blur");
_Static_assert(offsetof(sepia_shadow_t, grow_q8) == 10, "shadow: grow");

/* Optical-weight constants (measured on the reference face; GLYPH_RUN §2.7).
 * A run with SEPIA_RUN_NO_OPTICAL set is sampled from the field verbatim. */
#define SEPIA_RUN_NO_OPTICAL 0x02u
#define SEPIA_OPTICAL_K_Q8 8192
#define SEPIA_OPTICAL_MAX_Q8 4096

/* Face bounds: a face outside them cannot be sampled safely. */
#define SEPIA_UPM_MIN 1
#define SEPIA_UPM_MAX 65536

/* Pass identifiers handed to the row sink. Shadow rows are emitted FIRST so
 * a glyph composites over its halo in call order. */
#define SEPIA_PASS_SHADOW 0
#define SEPIA_PASS_GLYPH 1

/* Draw-result bits: a zero result means the run covered no pixel. */
#define SEPIA_DREW_SHADOW 0x1u
#define SEPIA_DREW_GLYPH 0x2u

/* Q16.16 BAM16 sine/cosine, supplied by the consumer's one trig authority.
 * Angle 0 never reaches the callback: Sepia applies the exact identity.
 * Angles are y-down, 0 = +x, 16384 = +y. */
typedef void (*sepia_sincos_fn)(uint16_t angle_bam16, int32_t *sin_q16,
                                int32_t *cos_q16);

/* One coverage row per call; `w` <= ctx->row_bytes. `coverage` is caller-owned
 * row memory valid for the duration of the call. The consumer chooses paint,
 * clipping and compositing; Sepia only says where the ink is. */
typedef void (*sepia_row_fn)(void *user, int pass, int x, int y, int w,
                             const uint8_t *coverage);

typedef struct {
  sepia_sincos_fn sincos; /* must be non-NULL */
  const uint8_t *atlas;   /* RGB888, row-major, top-down, no header */
  int atlas_w, atlas_h;
  int panel_w, panel_h;   /* destination extent, in pixels */
  int row_bytes;          /* capacity of the caller's row buffer */
} sepia_ctx_t;

/* Refuse an atlas that cannot address every cell the face names, or one
 * smaller than a baked em. NULL rgb UNBINDS and returns 1 (a state change);
 * a NULL face with a non-NULL image is valid and binds. */
int sepia_atlas_validate(const sepia_font_t *face, const uint8_t *rgb, int w,
                         int h);

/* Linear scan by atlas slot. A miss is "this face has no such glyph". */
const sepia_glyph_t *sepia_glyph_by_slot(const sepia_font_t *face,
                                          uint16_t atlas_index);

/* Rasterise ONE run, shadow pass first then glyph pass. Returns the
 * SEPIA_DREW_* bits. `row` must hold at least ctx->row_bytes bytes; `emit`
 * must be non-NULL. No allocation, no retained state. */
int sepia_draw_run(const sepia_ctx_t *ctx, const sepia_font_t *face,
                   const sepia_run_t *run, const sepia_shadow_t *shadow,
                   uint8_t *row, sepia_row_fn emit, void *user);

#endif /* SEPIA_H */
