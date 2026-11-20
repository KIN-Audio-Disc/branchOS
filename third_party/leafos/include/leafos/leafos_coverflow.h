/* leafos_coverflow.h — BROWSE's carousel: the iPod CoverFlow, integer-only.
 *
 * BROWSE no longer draws the 3x3 grid (52 px tiles at (42,42)); it draws a
 * horizontal carousel modelled on the iPod CoverFlow (CoverFlow.swift gist,
 * aheze/2244ba744ec486bc936c0dbc97da8edc): one cover centred and large, the
 * others flanking it behind it, smaller and horizontally foreshortened with
 * distance, all snapping so the cursor cover is the centred one.
 *
 * THE MAPPING. The model did not move (leafos_browse.h): the cursor is one
 * linear int, wheel detents wrap it modulo count (lk_browse_step). The
 * carousel is a VIEW over it:
 *
 *   centred index    = lk_coverflow_wrap(cursor, count) — the gist's
 *                      snappedToIndex: rawIndex % count. The cursor is
 *                      already in [0, count) on every wheel path, so the
 *                      wrap is the identity there; it exists for a cursor
 *                      parked past the end (an unmount under it) and for the
 *                      SIDE covers, whose indices wrap around the catalogue
 *                      exactly the way the gist's duplicated collection view
 *                      does (items[n % count] for n past the end).
 *   side cover at d  = lk_coverflow_wrap(cursor + d, count), d in -5..5.
 *
 * The wrap is a pure function, so "infinite" costs nothing: there is no
 * duplicated array and no scroll offset — offsets are computed from the
 * cursor at draw time and every index is reduced mod count.
 *
 * THE CENTRE. The centred cover is the 128x128 MEDALLION
 * (LK_COVERFLOW_CENTER_D, the r64 circle at (120,120)) painted by
 * lk_pack_draw_medallion — the rotated snapshot, circle-clipped, dithered
 * at the destination pixel. When there is no medallion (no pack mounted, or
 * the centred release carries none, so the snapshot is not ready) the
 * centre is the 52 px TILE instead: placeholder ink, the tile art over it
 * when the release has one, the SELECTION frame, the folded-title caption —
 * the grid tile, alone, in the middle.
 *
 * THE SIDES. Side covers are TILE art (peeked via lk_pack_art and drawn
 * scaled through lk_image_draw) at per-distance integer geometry:
 * (lk_coverflow_cover_geom, dist 1..5). Scale, tilt and the vertical rise
 * are one table, no float, no log: the gist's continuous tilt/scale/offset
 * curve is QUANTIZED into five rows, because the panel has room for five
 * peeks behind a 128 px centre and a step table is the same lie a float
 * curve tells at that size, only cheaper. Tilt is HORIZONTAL
 * foreshortening — a cover rotated about the vertical axis projects
 * narrower, not skewed (the iPod look) — so width shrinks faster than
 * height with distance; the x offset follows the gist's diminishing
 * curve (right edges 195 -> 240, so the visible sliver past the nearer
 * cover's edge stays 11-12 px a step) and the far covers rise toward the
 * horizon by 4 px a step. Alpha falls with distance. Draw order is
 * far -> near, centre last: nearer covers (and the centre) paint over
 * the ones behind them, the gist's zIndex rule.
 *
 * REFLECTION / SHADOW. Each cover casts a real floor reflection below it
 * (lk_image_draw_reflect, LK_COVERFLOW_REFLECT_H tall): the same raster
 * flipped top-to-bottom, alpha fading linearly to 0, drawn with the cover
 * so far -> near order applies to reflections too. The medallion's
 * reflection is its footprint mirrored (image.c's medallion-reflection
 * clip); the centre tile's is its own 52 px tile. Beneath the centre
 * stays the one shadow ellipse (c_ellipse, dim accent ink) — ground, not
 * a reflection — drawn before the centre so the centre covers its top.
 *
 * DITHER. The carousel is art: tile covers and reflections quantize with
 * the ordered dither at the blit (image.c), and the frame writer
 * (draw.c) quantizes the rest of the frame with dither 0 — so the
 * folded-title caption and crate handle (lk_text_draw_styled) land on
 * exact levels while the art keeps its Bayer pattern.
 *
 * Integer only, no heap, no float, no RNG, no clock. The only buffer is
 * BROWSE's page scratch (src/screens/browse/page.c) — a static 52x52 RGB444
 * buffer reused per cover, filled by lk_pack_art immediately before the draw
 * that reads it, exactly pack.c's tile scratch discipline: a buffer, not state.
 */
#ifndef LEAFOS_COVERFLOW_H
#define LEAFOS_COVERFLOW_H

#include <stdint.h>

#include "leafos_image.h" /* lk_image: the reflection blit's raster handle */

struct lk_core;

/* Panel geometry, in px. The panel is 240x240; the centre cover is the
 * medallion circle, diameter 128 (LK_COVERFLOW_CENTER_D, r64)
 * centred on the aperture centre (120,120). */
#define LK_COVERFLOW_CX 120
#define LK_COVERFLOW_CY 120
#define LK_COVERFLOW_CENTER_D 128
#define LK_COVERFLOW_CENTER_R 64
/* Side covers drawn each way: the table has five rows (one per distance). */
#define LK_COVERFLOW_SIDE_MAX 5

/* Reflection height in px (the floor strip under each cover): the flipped
 * art is faded linearly over this run, so a reflection taller than the
 * caption band would need a second fade budget. ~16 px reads as the iPod
 * floor while keeping the medallion reflection inside the aperture. */
#define LK_COVERFLOW_REFLECT_H 16
/* The medallion reflection's base opacity (the tile reflections take the
 * table's per-cover alpha instead): the floor is lit, not a second cover. */
#define LK_COVERFLOW_REFLECT_ALPHA 160

/* The gist's infinite wrap, reduced to one int: index mod count, always in
 * [0, count). count <= 0 means "no items": nothing to wrap into, so -1 (the
 * one value that is never a valid cover). A negative index wraps up, as
 * (cursor - 1) at cursor 0 must name the last cover, not -1. */
int32_t lk_coverflow_wrap(int32_t index, int32_t count);

/* The cover shown at `offset` from the cursor: wrap(cursor + offset).
 * offset 0 is the centred cover (the gist's snapped index). */
int32_t lk_coverflow_index_at(int32_t cursor, int32_t offset, int32_t count);

/* One side cover's integer geometry. `dist` is signed: -5..-1 the left
 * covers, +1..+5 the right ones (0 and |dist| > 5 are "no cover": the
 * function returns 0 and writes nothing). `w`/`h` are the drawn size in px
 * (the tilt is w < h, foreshortened), `xoff` the offset of the cover's
 * centre from the panel centre in px (signed: negative left, positive
 * right), `yoff` the vertical offset of the cover's centre from the panel
 * centre (<= 0: far covers rise), `alpha` the draw opacity (255 at the
 * centre, falling with distance). All out params are plain int so the
 * falloff table is one switch-free array read; NULL out params are
 * skipped. Integer only, no heap. */
int lk_coverflow_cover_geom(int32_t dist, int32_t *w, int32_t *h,
                            int32_t *xoff, int32_t *yoff, int32_t *alpha);

/* The cover slot under a panel pixel: *offset_out = 0 at the centre
 * medallion circle, +-1..+-5 on the side cover rects, and the function
 * returns 1. Off the carousel entirely (wash, shadow, bezel) it returns 0
 * and writes nothing. The returned offset is relative to the CENTRED
 * index: the caller adds it to the cursor (the page's lk_browse_cell_at).
 * Y is checked against the rects, so a pixel in the shadow ellipse below
 * the centre is not a cover. */
int lk_coverflow_offset_at(int px, int py, int32_t *offset_out);

/* A vertical reflection blit (image.c lk_image_draw_reflect): the same
 * raster as lk_image_draw, flipped top-to-bottom with a linear alpha fade
 * from base_opacity to 0 across the rect. Declared here (the coverflow
 * header) because the reflections are coverflow's consumer; defined once
 * in image.c beside the draw it mirrors. */
int lk_image_draw_reflect(struct lk_core *canvas, lk_image img,
                          int x, int y, int w, int h, int base_opacity);

/* The carousel paint (src/screens/browse/page.c): the whole BROWSE face —
 * sides far to near, shadow, centre — in the page's order (wash and scrim
 * are the layout's). Reads the crate / release list and the browse cursor;
 * writes no model state. lk_browse_draw delegates here, so the page and the
 * table keep naming lk_browse_draw. */
void lk_coverflow_draw(struct lk_core *c);

#endif /* LEAFOS_COVERFLOW_H */
