/* leafos_image.h — lk_image: a HANDLE over bytes somebody else owns.
 *
 * docs/API.md is the contract this file implements, and it says why: p5.Image
 * is worth stealing for three properties, and only three.
 *
 *   1. THE HANDLE IS NOT THE PIXELS. w/h/format/stride describe a buffer the
 *      object BORROWS. Copying the handle is cheap; the bytes never move. In C
 *      that is a struct with a `const uint8_t *px` and no destructor: this file
 *      has no lk_image_free, no lk_image_copy, no ownership, no refcount, and
 *      nothing here can ever allocate. The CALLER owns every buffer.
 *   2. MUTATION IS IN PLACE, and the mutator is the object. lk_image_put writes
 *      one pixel through the handle. There is no "build a new image to change
 *      one" shape here, because a new image would need a new buffer.
 *   3. REGION DISCIPLINE IS EXPLICIT. p5's updatePixels(x, y, w, h) exists
 *      because committing a RECTANGLE is the difference between fast and
 *      unusable; lk_image_touch is that verb, and lk_image_region is p5's
 *      get(x, y, w, h) with the destination supplied instead of allocated.
 *
 * WHAT IS REFUSED, and it is refused by name rather than silently missing
 * (docs/API.md "The C guarantees we do not spend"):
 *
 *   lk_image_new ALLOCATING     refused — the caller owns the buffer; the
 *                               constructor is a handle over `px`, nothing more.
 *   img.filter(F)               refused — a per-pixel pass over a buffer we do
 *                               not own; if a screen ever wants one it is
 *                               lk_image_filter(dst, src, F) with an explicit
 *                               destination (API.md build order item 3).
 *   img.resize(w, h)            refused — resizing a handle would need a second
 *                               buffer. The DRAW scales: lk_image_draw takes a
 *                               destination rect.
 *   img.get(x,y,w,h) -> Image   refused — it allocates. lk_image_region copies
 *                               into a handle YOU supply.
 *   chaining (v.add(w).mult(2)) refused — C has no return-by-reference idiom;
 *                               lk_vec2 already settled this (pure by-value
 *                               form plus an explicit *_to mutator).
 *   img.rev                     cannot exist: see THE SIZE below.
 *
 * THE SIZE, and the one place docs/API.md is wrong. API.md asks for
 * `_Static_assert(sizeof(lk_image) == 12)`. That is true only where a pointer
 * is 4 bytes: w(2) + h(2) + format(1) + stride(2) + px(4) = 12, with `stride`
 * at offset 6 and no padding. On the 64-bit host this gate runs on the pointer
 * is 8 bytes, so sizeof is 16 — the pointer's width is the whole difference and
 * no hidden byte exists in either. The assert below therefore pins the LAYOUT
 * (8 header bytes + one borrowed pointer, field offsets fixed), which is the
 * claim API.md is actually making. `img.rev` in API.md's table cannot exist for
 * the same reason: a revision counter is a 13th byte. The dirty-line discipline
 * is the canvas' (lk_image_touch marks ITS lines), which is what that table row
 * says one clause earlier.
 *
 * THE FORMATS. Three, and each one is a real buffer in this tree:
 *
 *   LK_FMT_RGB444  2 B/px. The pica wire's art: `(r << 8) | (g << 4) | b` as a
 *                  u16 LE, i.e. byte 0 = `ggggbbbb`, byte 1 = `0000rrrr`. The
 *                  pack's MEDALLION is 176x176 of these (61,952 B). Expansion
 *                  is nibble * 17 (nibble * 255 / 15), and the wire itself is
 *                  UNDITHERED — the dither is the blit's single pass
 *                  (leafos_pack.h, pica docs/ART.md).
 *   LK_FMT_RGB222  1 B/px, `00rrggbb` (red 5..4, green 3..2, blue 1..0), the
 *                  panel's own packing (gyrfalcon_color.h "Packings"). Expansion
 *                  is level * 85.
 *   LK_FMT_RGB888  3 B/px, R, G, B in memory: the 240x240 working buffer every
 *                  draw writes and the frame writer reads (LK_COLOR_WORK_BYTES).
 *
 * THE OPERATIONS, and why the split is where it is:
 *
 *   lk_image_at      reads one pixel BY VALUE (lk_rgba). It takes the handle by
 *                    value, because reading a handle is reading two ints and a
 *                    pointer — there is nothing to mutate.
 *   lk_image_put     writes one pixel IN PLACE. It takes a lk_image_mut, a
 *                    SEPARATE type with a `uint8_t *px`: the read handle's
 *                    pointer is const, so the compiler refuses a write through
 *                    it, and that refusal is the point (API.md: "a read-only
 *                    handle cannot be written through: the compiler refuses").
 *                    The conversion is one-way and explicit — lk_image_mut_view
 *                    turns a writable handle into a readable one; there is no
 *                    function that takes the const away.
 *   lk_image_region  copies a rectangle into a CALLER-SUPPLIED handle. Never
 *                    allocates; stride is respected, so a padded source copies
 *                    a rectangle and not a smear.
 *   lk_image_touch   p5's updatePixels(x, y, w, h): commits that rectangle to
 *                    the canvas through the canvas' ONE plot (c_point), which
 *                    is what marks the gate lines dirty. A put alone marks
 *                    nothing, so the panel flush would not carry it.
 *   lk_image_draw    p5's image(): the destination rect, nearest-neighbour, one
 *                    quantise at the destination pixel, clipped to the panel
 *                    aperture and — when the rect IS the medallion's square —
 *                    to the medallion circle.
 *
 * WHY touch AND draw TAKE THE CORE, not the raw buffer. A dirty LINE belongs to
 * the canvas (gyrfalcon_color.h "Partial-flush accessors"), and the ordered
 * dither belongs to the frame writer, whose flag is leafos state
 * (lk_core.reg.tokens.dither). The 12-byte handle cannot hold either without
 * becoming a 13th byte, so the canvas is passed at the call site — and the core
 * is the canvas' one owner (leafos_core.h: c->cc, and API.md's "the pen object
 * is obtained from the core — one owner, so a page cannot invent a second pen").
 * A page that receives a `lk_core *` therefore has everything these two verbs
 * need and no second way to name a canvas.
 *
 * NO SECOND RESAMPLER, NO SECOND DITHER, NO SECOND QUANTISER. lk_image_draw is
 * the same single pass the pack's own art blit performs (src/pack.c
 * lk_pack_draw_tile): read the source pixel, expand it, quantise ONCE at the
 * destination pixel with lk_color_quant_px and the frame writer's own Bayer
 * matrix, and hand the exact level to c_point. The scaling rule is
 * lk_cover_blit_hub's (src/components/medallion.c): sx = u * (w - 1) /
 * (dst_w - 1), floor, edge to
 * edge. The gate proves the medallion case is byte-identical to what the
 * mounted pack's sampler draws from the same bytes (tests/test_image.c gate d).
 *
 * INTEGER ONLY, no heap, no float, no clock, no state of its own.
 */
#ifndef LEAFOS_IMAGE_H
#define LEAFOS_IMAGE_H

#include <stddef.h>
#include <stdint.h>

#include "gyrfalcon_color.h" /* lk_rgba: the pixel type, borrowed not copied */

struct lk_core;

/* ── Formats ─────────────────────────────────────────────────────────────
 *
 * Values are fixed by this header, not by a compiler: a format byte is a wire
 * fact the moment a host writes one into a buffer. LK_FMT_NONE (0) is "no
 * format", which is what a refused constructor leaves behind. */
#define LK_FMT_RGB444 1u /* 2 B/px, `(r << 8) | (g << 4) | b` as u16 LE */
#define LK_FMT_RGB222 2u /* 1 B/px, `00rrggbb`                            */
#define LK_FMT_RGB888 3u /* 3 B/px, R, G, B                                */

/* ── The handle ─────────────────────────────────────────────────────────
 *
 * BORROWED, never owned: `px` points at memory this type never frees, never
 * copies and never assumes it may grow. `stride` is BYTES per row and may be
 * wider than one row's pixels (the source may be padded); it is never narrower
 * (a stride that cannot address a row is refused at construction). A zeroed
 * handle (px == 0, w == h == 0) is the refusal value, and every entry point
 * treats it as one rather than dereferencing it. */
typedef struct {
  uint16_t w, h;
  uint8_t format;      /* LK_FMT_RGB444 | LK_FMT_RGB222 | LK_FMT_RGB888 */
  uint16_t stride;     /* bytes per row — the source may be padded       */
  const uint8_t *px;   /* BORROWED. never owned, never freed, never copied */
} lk_image;

/* The WRITABLE handle: same six fields, `px` not const. A separate type rather
 * than a cast because the const-correctness API.md promises only holds if the
 * write path has a different type — `lk_image` cannot be written through, and
 * no function here takes its const away. The two layouts are asserted
 * field-for-field identical below, so a writable handle can always be VIEWED as
 * a readable one (lk_image_mut_view) and never the reverse. */
typedef struct {
  uint16_t w, h;
  uint8_t format;
  uint16_t stride;
  uint8_t *px; /* BORROWED from the caller; never freed here */
} lk_image_mut;

/* THE LAYOUT, pinned. 8 header bytes plus ONE borrowed pointer, and the field
 * offsets fix every one of them — so "no hidden byte" is a compile-time fact on
 * both widths, not a coincidence of this host's ABI. 12 on the device (a 4-byte
 * pointer: w 0, h 2, format 4, stride 6, px 8..11); 16 on a 64-bit host, and the
 * pointer's width is the entire difference. See THE SIZE at the top of this
 * file for why docs/API.md's literal `== 12` cannot hold here. */
_Static_assert(sizeof(lk_image) == 8u + sizeof(const uint8_t *),
               "lk_image is 8 header bytes + one borrowed pointer (12 B with a "
               "4-byte pointer, 16 B on a 64-bit host)");
_Static_assert(offsetof(lk_image, w) == 0 && offsetof(lk_image, h) == 2 &&
                   offsetof(lk_image, format) == 4 &&
                   offsetof(lk_image, stride) == 6 &&
                   offsetof(lk_image, px) == 8,
               "the handle's layout is fixed: no padding, no hidden field");
_Static_assert(sizeof(lk_image_mut) == sizeof(lk_image) &&
                   offsetof(lk_image_mut, w) == offsetof(lk_image, w) &&
                   offsetof(lk_image_mut, h) == offsetof(lk_image, h) &&
                   offsetof(lk_image_mut, format) == offsetof(lk_image, format) &&
                   offsetof(lk_image_mut, stride) == offsetof(lk_image, stride) &&
                   offsetof(lk_image_mut, px) == offsetof(lk_image, px),
               "the writable handle is the readable one with px un-consted");

/* ── Refusals: errors are values (docs/API.md) ───────────────────────────
 *
 * 0 is ok; anything else is one of these, and it is named rather than implied.
 * A reader (lk_image_at) has no refusal channel — an out-of-range read answers
 * transparent black, the same value c_get answers off-canvas. */
#define LK_IMAGE_OK 0
#define LK_IMAGE_ERR_ARG (-1)    /* NULL handle/buffer, or not a format    */
#define LK_IMAGE_ERR_BOUNDS (-2) /* the rectangle leaves src or dst        */

/* ── Construction: a handle, never an allocation ─────────────────────────
 *
 * `stride` is BYTES per row; pass 0 (or any value <= 0) for TIGHT, i.e.
 * w * bytes-per-pixel, which is what the pack's art and the panel's working
 * buffer both are. A refusal (w/h out of 1..65535, an unknown format, or a
 * stride narrower than one row of pixels) returns a ZEROED handle: px == 0,
 * w == h == 0. There is no other failure mode and nothing to free.
 *
 * WHY THE STRIDE IS AN ARGUMENT, and not `lk_image_new(buf, w, h, fmt)` as
 * API.md's table abbreviates it: `stride` is a FIELD of the type ("the source
 * may be padded") and a constructor that cannot express a field of the type it
 * builds is a constructor with a second form. One function, five arguments. */
lk_image lk_image_new(const uint8_t *px, int w, int h, uint8_t format,
                      int stride);
lk_image_mut lk_image_mut_new(uint8_t *px, int w, int h, uint8_t format,
                              int stride);

/* A writable handle, viewed read-only. The one conversion that exists; there is
 * deliberately no lk_image_mut_view' inverse. A NULL argument answers a zeroed
 * handle. */
lk_image lk_image_mut_view(const lk_image_mut *img);

/* Bytes per pixel for a format: 2, 1, 3, or 0 for a format that is not one.
 * Exposed because a caller sizing a buffer needs the same answer this file
 * uses, and a second copy of `switch (format)` is how two answers start. */
int lk_image_bpp(uint8_t format);

/* ── One pixel, by value (p5's get(x, y)) ───────────────────────────────
 *
 * Expands the stored pixel to 8-bit channels with alpha 255 (the formats carry
 * no alpha). RGB444 nibbles expand to nibble * 17; RGB222 levels to level * 85;
 * RGB888 is stored as-is. An out-of-range pixel or an unusable handle answers
 * transparent black — a reader cannot return an error code and a sentinel
 * colour would be a lie about the buffer. */
lk_rgba lk_image_at(lk_image img, int x, int y);

/* ── One pixel, in place (p5's set(x, y, c)) ────────────────────────────
 *
 * Stores the NEAREST REPRESENTABLE value for the handle's format — RGB444 keeps
 * 4 bits per channel, RGB222 keeps the panel's 2 bits through the canonical
 * packer (lk_color_quant_px with dither 0), RGB888 stores the bytes verbatim.
 * It does NOT dither: a raw store has no destination coordinates, and the
 * dither in this tree is the blit's single pass. Alpha is dropped (no format
 * here has an alpha plane). Returns LK_IMAGE_ERR_ARG for a NULL/degenerate
 * handle and LK_IMAGE_ERR_BOUNDS for a pixel outside it; a refusal writes
 * nothing. */
int lk_image_put(lk_image_mut *img, int x, int y, lk_rgba c);

/* ── A rectangle, into YOUR handle (p5's get(x, y, w, h), without the new
 *    Image it would allocate) ───────────────────────────────────────────
 *
 * Copies src[sx..sx+w) x [sy..sy+h) to dst's (0, 0). Per-pixel through at/put,
 * so the two handles may carry DIFFERENT formats (the copy converts, narrowing
 * through the destination's representable values) and either may be padded.
 * Stride is honoured per row, which is the whole point: a padded source copies a
 * rectangle, never a smear from the neighbouring row. Overlapping the same
 * buffer is handled the way memmove is — the iteration direction is chosen so a
 * source pixel is never read after it was written.
 *
 * Returns LK_IMAGE_ERR_ARG for a NULL or unusable handle, LK_IMAGE_ERR_BOUNDS
 * when the source rectangle leaves src or the rectangle does not fit in dst. A
 * refusal writes nothing. */
int lk_image_region(lk_image_mut *dst, lk_image src, int sx, int sy, int w,
                    int h);

/* ── Commit a rectangle to the canvas (p5's updatePixels(x, y, w, h)) ────
 *
 * Walks the rectangle and hands each pixel to the canvas' ONE plot
 * (gyrfalcon's c_point), which is where the clip stack, the round aperture, the
 * compositor and the DIRTY-LINE bit live. So the change becomes part of the
 * frame the panel flush carries — and it becomes it exactly once per line,
 * because the canvas already tracks dirty lines (leafos_core.h) and this verb
 * does not keep a second bitmap.
 *
 * The rectangle is in the IMAGE's own coordinates. When the image borrows the
 * canvas' working buffer — the case the cover path uses — image coordinates ARE
 * canvas coordinates and this is purely the commit. When it borrows some other
 * buffer, the same verb copies that rectangle onto the canvas at the same
 * coordinates, which is p5's semantics: updatePixels commits the image's pixels
 * to the canvas.
 *
 * `canvas` is the core: it owns the one lk_ccanvas (c->cc). Returns
 * LK_IMAGE_OK, or ARG for a NULL core/degenerate handle/non-positive rect, or
 * BOUNDS when the rectangle leaves the image. */
int lk_image_touch(struct lk_core *canvas, lk_image img, int x, int y, int w,
                   int h);

/* ── Draw it (p5's image()) ─────────────────────────────────────────────
 *
 * Draws `img` into the destination rect (x, y, w, h) on the core's canvas,
 * scaled by the tree's ONE nearest-neighbour rule (components/medallion.c
 * lk_cover_blit_hub):
 *
 *   sx = i * (img.w - 1) / (w - 1)      floor, edge to edge
 *   sy = j * (img.h - 1) / (h - 1)      (0 when the destination is 1 px wide)
 *
 * so i == 0 reads the source's first column and i == w-1 its last one, and no
 * destination pixel can address outside the source. Then ONE quantise at the
 * destination pixel — lk_color_quant_px with the core's dither token, the same
 * call src/pack.c's tile blit makes — and c_point with the exact level, so the
 * frame writer's own pass then snaps it through unchanged. One dither, one
 * quantiser, one rasteriser: this verb adds a mapping, not an engine.
 *
 * `opacity` is p5's tint alpha, 0..255, clamped; 255 is opaque and is the value
 * the medallion equivalence is proved at.
 *
 * THE CLIP. Every pixel goes through c_point, so the panel's round aperture and
 * any pushed clip rect apply for free. In addition, a draw whose destination
 * rect IS the medallion's own square (LK_RADIAL_CX - LK_MEDALLION_R,
 * LK_RADIAL_CY - LK_MEDALLION_R, LK_MEDALLION_D x LK_MEDALLION_D) is clipped by
 * lk_medallion_inside — the product's ONE circle predicate — because the
 * medallion is the one circular destination in this tree and every other centre
 * pixel already goes through it (leafos_core.h "The medallion"). Any other rect
 * is a plain rectangle. The alternative, a `round` flag on the call, would be a
 * second description of the medallion's geometry; this tree has one.
 *
 * Returns the number of destination pixels handed to c_point (>= 0) — the
 * aperture and the clip decide which of them reach `work` — or
 * LK_IMAGE_ERR_ARG for a NULL core, a degenerate handle or a non-positive rect.
 */
int lk_image_draw(struct lk_core *canvas, lk_image img, int x, int y, int w,
                  int h, int opacity);

#endif /* LEAFOS_IMAGE_H */
