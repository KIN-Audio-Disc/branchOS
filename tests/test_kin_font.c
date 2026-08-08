/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * On-device glyph store tests.
 *
 * The load-bearing property is that the firmware rasterises TEXT with the
 * exact pixels the desktop mirror paints: same 5x7 font8x5 table, same scale
 * rule (max(1,(size+3)/7)), same 6*scale advance, same U+FFFD substitute for
 * bytes outside 0x20..0x7E. These tests assert against golden pixels computed
 * by hand from that table.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "kin_font.h"

#define TEST_W 32U
#define TEST_H 16U

/* A 5x7 'A' in the font8x5 convention: byte per column, bit 0 = top row. */
static const uint8_t k_glyph_a[5] = {0x7E, 0x11, 0x11, 0x11, 0x7E};

static void clear_target(uint16_t *pixels, uint16_t width, uint16_t height) {
    memset(pixels, 0xAA, (size_t)width * height * sizeof(uint16_t));
}

static uint16_t pixel_at(const uint16_t *pixels, uint16_t stride, int32_t x, int32_t y) {
    return pixels[(size_t)y * stride + (size_t)x];
}

static void test_scale_matches_the_mirror(void) {
    assert(kin_font_scale(0U) == 1U);
    assert(kin_font_scale(1U) == 1U);
    assert(kin_font_scale(7U) == 1U);
    assert(kin_font_scale(8U) == 1U);  /* (8+3)/7 = 1 */
    assert(kin_font_scale(14U) == 2U); /* (14+3)/7 = 2 */
    assert(kin_font_scale(21U) == 3U);
    assert(kin_font_scale(255U) == 36U);
}

static void test_glyph_lookup(void) {
    const uint8_t *glyph = kin_font_glyph('A');
    assert(glyph != NULL);
    assert(memcmp(glyph, k_glyph_a, sizeof(k_glyph_a)) == 0);
    assert(kin_font_glyph(' ') != NULL);
    assert(kin_font_glyph(0x7EU) != NULL);
    assert(kin_font_glyph(0x1FU) == NULL); /* below printable */
    assert(kin_font_glyph(0x7FU) == NULL); /* above printable */
}

static void test_text_width_matches_advance(void) {
    /* One byte at scale 1 advances 6px; scale 2 advances 12px. */
    assert(kin_font_text_width(7U, "A", 1U) == 6U);
    assert(kin_font_text_width(14U, "A", 1U) == 12U);
    /* Three bytes advance 3 * 6 * scale. */
    assert(kin_font_text_width(7U, "KIN", 3U) == 18U);
    assert(kin_font_text_width(21U, "KIN", 3U) == 54U);
    /* NULL text is an empty run. */
    assert(kin_font_text_width(7U, NULL, 3U) == 0U);
}

static void test_single_glyph_golden_pixels_at_scale_1(void) {
    uint16_t target[TEST_W * TEST_H];

    clear_target(target, TEST_W, TEST_H);
    /* Rasterise 'A' at (2,2) with the baked 5x7 face. */
    kin_font_rasterize(target, TEST_W, TEST_W, TEST_H, 2, 2, 0U, 7U, 0xF800U, "A", 1U);

    /* Every bit set in the 'A' columns must be a red pixel at the same
     * (col,row) offset; every cleared bit must remain background. */
    for (uint32_t col = 0U; col < 5U; ++col) {
        for (uint32_t row = 0U; row < 7U; ++row) {
            const uint16_t expected = ((k_glyph_a[col] >> row) & 1U) != 0U ? 0xF800U : 0xAAAAU;
            assert(pixel_at(target, TEST_W, 2 + (int32_t)col, 2 + (int32_t)row) == expected);
        }
    }
    /* The rest of the target is untouched. */
    assert(pixel_at(target, TEST_W, 8, 2) == 0xAAAAU);
    assert(pixel_at(target, TEST_W, 2, 10) == 0xAAAAU);
}

static void test_glyph_scale_2_paints_blocks(void) {
    uint16_t target[TEST_W * TEST_H];

    clear_target(target, TEST_W, TEST_H);
    /* size_px 14 -> scale 2. 'A' column 0 = 0x7E = bits 1..6; its first set
     * bit (bit 1, row 1) paints a 2x2 block at (2,4)..(3,5). Column 1 = 0x11
     * = bits 0 and 4; bit 0 (row 0) paints a block at (4,2)..(5,3). */
    kin_font_rasterize(target, TEST_W, TEST_W, TEST_H, 2, 2, 0U, 14U, 0xFFFFU, "A", 1U);

    for (int32_t dy = 0; dy < 2; ++dy) {
        for (int32_t dx = 0; dx < 2; ++dx) {
            /* Column 0, row 1: origin (2,2) + (0*2, 1*2). */
            assert(pixel_at(target, TEST_W, 2 + dx, 4 + dy) == 0xFFFFU);
            /* Column 1, row 0: origin (2,2) + (1*2, 0*2). */
            assert(pixel_at(target, TEST_W, 4 + dx, 2 + dy) == 0xFFFFU);
        }
    }
    /* Row 2 of column 0 (bit 2) is set too: block at (2,6)..(3,7). */
    assert(pixel_at(target, TEST_W, 2, 6) == 0xFFFFU);
    /* Column 1 has no bit at row 1, so (4..5, 4..5) is untouched. */
    assert(pixel_at(target, TEST_W, 4, 4) == 0xAAAAU);
    assert(pixel_at(target, TEST_W, 5, 5) == 0xAAAAU);
}

static void test_substitute_block_for_non_printable(void) {
    uint16_t target[TEST_W * TEST_H];

    clear_target(target, TEST_W, TEST_H);
    /* 0xE2 is the lead byte of a UTF-8 sequence; every byte outside 0x20..0x7E
     * paints the U+FFFD substitute: a solid 3x7 block, matching the mirror. */
    const char multi[3] = {(char)0xE2U, (char)0x82U, (char)0xACU};
    kin_font_rasterize(target, TEST_W, TEST_W, TEST_H, 1, 1, 0U, 7U, 0x07E0U, multi, 3U);

    /* First substitute block at (1,1) covers columns 1..3 and rows 1..7. */
    for (int32_t row = 0; row < 7; ++row) {
        for (int32_t col = 0; col < 3; ++col) {
            assert(pixel_at(target, TEST_W, 1 + col, 1 + row) == 0x07E0U);
        }
    }
    /* Column 4 is untouched (substitute is 3 wide), so the second byte's block
     * starts at 1 + 6 = 7. */
    assert(pixel_at(target, TEST_W, 4, 1) == 0xAAAAU);
    assert(pixel_at(target, TEST_W, 7, 1) == 0x07E0U);
}

static void test_advance_is_6_scale_per_byte(void) {
    uint16_t target[TEST_W * TEST_H];

    clear_target(target, TEST_W, TEST_H);
    /* Two '|' glyphs (column-major 0x7F in column 2) at scale 1: the second
     * starts 6px to the right of the first. */
    kin_font_rasterize(target, TEST_W, TEST_W, TEST_H, 0, 0, 0U, 7U, 0xFFFFU, "||", 2U);

    /* '|' paints column 2 for all 7 rows. */
    assert(pixel_at(target, TEST_W, 2, 0) == 0xFFFFU);
    assert(pixel_at(target, TEST_W, 2, 6) == 0xFFFFU);
    assert(pixel_at(target, TEST_W, 8, 0) == 0xFFFFU); /* 0 + 6 + 2 */
    /* Between the two glyphs, column 5 is empty. */
    assert(pixel_at(target, TEST_W, 5, 0) == 0xAAAAU);
}

static void test_clipping_keeps_offscreen_pixels_untouched(void) {
    uint16_t target[TEST_W * TEST_H];

    clear_target(target, TEST_W, TEST_H);
    /* A run that starts off the left edge must clip; nothing negative is
     * written. '!' paints a column at x=2 of its 5-col advance. */
    kin_font_rasterize(target, TEST_W, TEST_W, TEST_H, -3, 0, 0U, 7U, 0xFFFFU, "!", 1U);
    /* The '!' glyph's set column is at origin_x + 2 = -1, fully clipped. */
    assert(pixel_at(target, TEST_W, 0, 0) == 0xAAAAU);

    /* A run past the right edge: byte 1 origin is 18+6=24, its set column at
     * 26, rows 8..14 inside the 16-row target. */
    kin_font_rasterize(target, TEST_W, TEST_W, TEST_H, 18, 8, 0U, 7U, 0xFFFFU, "||", 2U);
    assert(pixel_at(target, TEST_W, 26, 8) == 0xFFFFU);
    assert(pixel_at(target, TEST_W, 26, 14) == 0xFFFFU);
    /* Column 0 of byte 1 (origin 24) is empty for '|'. */
    assert(pixel_at(target, TEST_W, 24, 8) == 0xAAAAU);
    /* Row 16 is outside height 16, nothing painted there. */
    assert(pixel_at(target, TEST_W, 26, 15) == 0xAAAAU);
}

int main(void) {
    test_scale_matches_the_mirror();
    test_glyph_lookup();
    test_text_width_matches_advance();
    test_single_glyph_golden_pixels_at_scale_1();
    test_glyph_scale_2_paints_blocks();
    test_substitute_block_for_non_printable();
    test_advance_is_6_scale_per_byte();
    test_clipping_keeps_offscreen_pixels_untouched();
    printf("kin_font: all tests passed\n");
    return 0;
}
