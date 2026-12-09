/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * JPEG encode → decode roundtrip test.
 *
 * Encodes a synthetic RGB565 image to JPEG at every quality Q1..Q100,
 * decodes it back, and verifies:
 *   - the encode and decode both succeed (bitstream is valid),
 *   - dimensions are reported correctly,
 *   - the decoded image is recognisable (non-zero pixels),
 *   - average per-component colour error stays within a tight bound.
 *
 * This catches bitstream corruption (silently-dropped coefficients, wrong
 * zigzag ordering, broken DCT scaling) that a mere non-zero check misses.
 * The error is dominated by the inherent YCbCr↔RGB565 roundtrip loss, not
 * by JPEG quantization, so the bound is uniform across the quality range.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kdp_jpeg_decode.h"
#include "kdp_jpeg_encode.h"

#define IMG_W 64U
#define IMG_H 64U

/* Encode buffer: generous allocation. */
static uint8_t jpeg_buf[IMG_W * IMG_H * 4U + 1024U];

/* Decode output buffer. */
static uint16_t decoded[IMG_W * IMG_H];

/* Generate a synthetic RGB565 image: horizontal gradient with a coloured bar
 * in the middle. Deterministic, no randomness. */
static void make_test_image(uint16_t *pixels, uint16_t w, uint16_t h) {
    uint16_t y, x;
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            uint8_t r = (uint8_t)((x * 255U) / (w - 1U));
            uint8_t g = (uint8_t)((y * 255U) / (h - 1U));
            uint8_t b = 128U;
            /* Draw a red horizontal bar at y == h/2. */
            if (y >= h / 2U - 2U && y <= h / 2U + 2U) {
                r = 255U;
                g = 0U;
                b = 0U;
            }
            pixels[(size_t)y * w + x] =
                (uint16_t)(((uint16_t)(r & 0xF8) << 8) | ((uint16_t)(g & 0xFC) << 3) |
                           (uint16_t)(b >> 3));
        }
    }
}

static void test_roundtrip_quality(uint8_t quality, double max_avg_err) {
    uint16_t original[IMG_W * IMG_H];
    size_t jpeg_size = 0;
    jpeg_info_t info;
    uint32_t nonzero = 0;
    bool ok;

    make_test_image(original, IMG_W, IMG_H);
    memset(decoded, 0, sizeof(decoded));

    ok = kdp_jpeg_encode(original, IMG_W, IMG_H, quality, jpeg_buf, sizeof(jpeg_buf), &jpeg_size);
    assert(ok);
    assert(jpeg_size > 100U);
    assert(jpeg_size < sizeof(jpeg_buf));

    printf("  quality %u: encoded %zu bytes\n", (unsigned)quality, jpeg_size);

    /* First verify we can read the JPEG info. */
    ok = kdp_jpeg_info(jpeg_buf, jpeg_size, &info);
    assert(ok);
    printf("    info: %ux%u, %u components, subsampling %u\n", info.width, info.height,
           info.components, info.subsampling);

    /* Decode back. */
    ok = kdp_jpeg_decode(jpeg_buf, jpeg_size, decoded, (uint16_t)IMG_W, (uint16_t)IMG_W,
                         (uint16_t)IMG_H, NULL);
    assert(ok);

    /* Count non-zero pixels (the encoded image should not decode to blank). */
    for (uint32_t i = 0; i < IMG_W * IMG_H; i++) {
        if (decoded[i] != 0U)
            nonzero++;
    }
    printf("    non-zero pixels: %u / %u\n", (unsigned)nonzero, (unsigned)(IMG_W * IMG_H));
    assert(nonzero > (IMG_W * IMG_H * 3U) / 4U);

    /* Measure average per-component error. JPEG is lossy, but the codec must
     * produce recognisable images: average absolute error across all pixels
     * (5-bit R + 6-bit G + 5-bit B components) must stay small. */
    uint64_t err_sum = 0;
    uint64_t err_count = 0;
    for (uint32_t i = 0; i < IMG_W * IMG_H; i++) {
        uint16_t o = original[i];
        uint16_t d = decoded[i];
        int or5 = (o >> 11) & 0x1F, og6 = (o >> 5) & 0x3F, ob5 = o & 0x1F;
        int dr5 = (d >> 11) & 0x1F, dg6 = (d >> 5) & 0x3F, db5 = d & 0x1F;
        err_sum += (uint64_t)(abs(or5 - dr5) + abs(og6 - dg6) + abs(ob5 - db5));
        err_count += 3U;
    }
    double avg_err = (double)err_sum / (double)err_count;
    printf("    avg per-component error: %.2f (bound %.2f)\n", avg_err, max_avg_err);
    /* Tight bound: lossy JPEG on this gradient stays well under 8 across the
     * whole quality range; the error is YCbCr↔RGB565 roundtrip loss, not
     * quantisation. Catches scrambles (colors wrong) that non-zero counting
     * misses. */
    assert(avg_err < max_avg_err);
}

/* First occurrence of a marker in a JPEG stream (the header markers are
 * always before the entropy-coded scan). 0 = not found. */
static size_t find_marker(const uint8_t *jpeg, size_t size, uint8_t marker) {
    for (size_t i = 0U; i + 1U < size; i++) {
        if (jpeg[i] == 0xFFU && jpeg[i + 1U] == marker)
            return i;
    }
    return 0U;
}

/* Malformed-header inputs must be rejected at parse time, before any table
 * or MCU buffer is indexed: qt_id and Huffman selectors select arrays [4],
 * and sampling factors are block counts in 1..4. */
static void test_malformed_headers_rejected(void) {
    uint16_t original[IMG_W * IMG_H];
    size_t jpeg_size = 0U;
    uint8_t good[IMG_W * IMG_H * 4U + 1024U];
    uint8_t bad[sizeof(good)];
    jpeg_info_t info;

    make_test_image(original, IMG_W, IMG_H);
    assert(kdp_jpeg_encode(original, IMG_W, IMG_H, 50U, good, sizeof(good), &jpeg_size));
    assert(kdp_jpeg_decode(good, jpeg_size, decoded, IMG_W, IMG_W, IMG_H, NULL));

    const size_t sof = find_marker(good, jpeg_size, 0xC0U);
    const size_t sos = find_marker(good, jpeg_size, 0xDAU);
    assert(sof != 0U && sos != 0U && good[sof + 9U] >= 1U);

    /* mask keeps the untouched nibble of packed byte fields; 0 means
     * overwrite the whole byte (the quantizer id is a standalone byte). */
    struct {
        const char *name;
        size_t offset;
        uint8_t mask;
        uint8_t value;
        bool check_info;
    } cases[] = {
        {"qt_id=4", sof + 12U, 0x00U, 4U, true},    {"hsamp=0", sof + 11U, 0x0FU, 0x00U, true},
        {"vsamp=5", sof + 11U, 0xF0U, 5U, true},    {"dc_ht=4", sos + 6U, 0x0FU, 0x40U, false},
        {"ac_ht=4", sos + 6U, 0xF0U, 0x04U, false},
    };

    for (size_t i = 0U; i < sizeof(cases) / sizeof(cases[0]); i++) {
        memcpy(bad, good, jpeg_size);
        bad[cases[i].offset] = (uint8_t)((good[cases[i].offset] & cases[i].mask) | cases[i].value);
        printf("  malformed %s: ", cases[i].name);
        assert(!kdp_jpeg_decode(bad, jpeg_size, decoded, IMG_W, IMG_W, IMG_H, NULL));
        if (cases[i].check_info)
            assert(!kdp_jpeg_info(bad, jpeg_size, &info));
        printf("rejected\n");
    }
}

int main(void) {
    uint8_t q;
    printf("=== JPEG roundtrip test (Q1..Q100) ===\n");

    /* Every quality must encode+decode successfully with tight colour error.
     * The error is flat across quality (YCbCr roundtrip dominated), so one
     * bound applies to the full range; low qualities get a little slack. */
    for (q = 1; q <= 100; q++) {
        test_roundtrip_quality(q, (q <= 10) ? 9.0 : 8.5);
    }

    test_malformed_headers_rejected();

    printf("=== PASS (100/100 qualities + malformed headers) ===\n");
    return 0;
}
