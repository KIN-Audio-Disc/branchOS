/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN on-device glyph store.
 *
 * A baked ASCII bitmap face, checked in at build time so the device, desktop
 * mirror and (via the same table) every future client render identically
 * without a runtime font file or a host font library. The table is the
 * public-domain "font8x5" 5x7 face that desktop/kin_mirror.c already renders
 * with, and the layout rules below are copied from that renderer so, for the
 * wire's single drawable size (kin_font_scale(1) = 1), the panel paints exactly
 * the pixels the mirror does. A sketch asking for larger pixels (size_px) moves
 * the PANEL only: the wire carries the pin's one drawable ordinal 1, so that
 * enlargement is not a client-visible promise (decision D2). The layout rules,
 * applied at whatever scale the panel asks for:
 *
 *   scale = max(1, (size_px + 3) / 7)
 *   advance per byte = 6 * scale
 *   bytes outside 0x20..0x7E (including every byte of a multi-byte sequence)
 *   paint the U+FFFD substitute: a solid 3*scale x 7*scale block.
 *
 * The face is the device's "system font": per KDP §5 resolution order, a TEXT
 * op resolves to the baked face when no glyph atlas for its font_id is
 * committed. This store has exactly one face, so every font_id resolves to it.
 *
 * No malloc, no state, no dependencies beyond <stdint.h>/<stddef.h> - fully
 * host-testable.
 */
#ifndef AP510_KIN_FONT_H
#define AP510_KIN_FONT_H

#include <stddef.h>
#include <stdint.h>

/* The baked face metrics. Glyphs are 5 wide x 7 tall, column-major: each byte
 * is one column, bit 0 is the top row (font8x5 convention). */
#define KIN_FONT_GLYPH_WIDTH 5U
#define KIN_FONT_GLYPH_HEIGHT 7U
/* Horizontal advance from one byte to the next at scale 1. */
#define KIN_FONT_GLYPH_ADVANCE 6U
/* Printable range covered by the table, inclusive. */
#define KIN_FONT_ASCII_FIRST 0x20U
#define KIN_FONT_ASCII_LAST 0x7EU

/*
 * Scale factor for a requested pixel size, matching the client renderer: the
 * 7-pixel face is scaled up by whole integers so a glyph stays crisp. Returns 1
 * for any size below 7 (including 0), which is the wire's one drawable size.
 * The scale is a PANEL raster decision only - it never reaches the wire, which
 * carries the ordinal 1 (kdp_encoder.h KDP_TEXT_SIZE_DRAWABLE, D2).
 */
uint8_t kin_font_scale(uint8_t size_px);

/*
 * Look up the 5-column bitmap for a printable ASCII byte (0x20..0x7E).
 * Returns NULL for anything else (the caller paints the substitute block).
 */
const uint8_t *kin_font_glyph(uint8_t byte);

/*
 * Pixel width of a byte run at the given size, i.e. bytes * 6 * scale.
 * Matches the advance the mirror uses when it walks the run.
 */
uint32_t kin_font_text_width(uint8_t size_px, const char *utf8, size_t bytes);

/*
 * Rasterise a UTF-8 byte string into an RGB565 target.
 *
 * `pixels` is a row-major RGB565 buffer, `stride` is the distance in pixels
 * between rows (normally == width), `width`/`height` bound the writable area.
 * The run's top-left is (x, y); bytes 0x20..0x7E paint their glyph, anything
 * else paints the U+FFFD substitute block, all clipped to the target.
 *
 * `font_id` is accepted for API symmetry with the TEXT op but this store has
 * one face, so it is ignored (documented in KDP §5 terms above).
 */
void kin_font_rasterize(uint16_t *pixels, uint16_t stride, uint16_t width, uint16_t height,
                        int32_t x, int32_t y, uint8_t font_id, uint8_t size_px, uint16_t colour,
                        const char *utf8, size_t bytes);

#endif
