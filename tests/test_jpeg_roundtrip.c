/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * JPEG encode → decode roundtrip test through the owned lib-jpeg C ABI.
 *
 * Encodes a synthetic RGB565 image to JPEG at every quality Q1..Q100,
 * decodes it back, and verifies:
 *   - the encode and decode both succeed (bitstream is valid),
 *   - dimensions/subsampling are reported correctly,
 *   - the decoded image is recognisable (non-zero pixels),
 *   - average per-component colour error stays within a tight bound.
 *
 * lib-jpeg's encoder is baseline 4:2:0 (SOF0) and its decoder is
 * libjpeg-exact (islow IDCT, fancy upsampling, fixed-point YCbCr). The error
 * is dominated by the inherent 4:2:0 chroma + YCbCr↔RGB565 roundtrip loss,
 * not by the quality knob, so one bound applies across the range (low
 * qualities get a little slack).
 *
 * Also proves the rest of the owned ABI the device/ingest callers use:
 * lib_jpeg_encode_max_size, lib_jpeg_rgb8_len, lib_jpeg_decode_rgb8,
 * lib_jpeg_scratch_len and both scratch decode entry points, including a
 * real 600x600 4:4:4 progressive cover from the pinned kin-audio fixtures
 * that the two-argument bounded fallback refuses.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lib_jpeg.h"

#define IMG_W 64U
#define IMG_H 64U

/* Encode buffer: generous allocation (capacity checked against
 * lib_jpeg_encode_max_size per quality). */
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
    lib_jpeg_info_t info;
    uint32_t nonzero = 0;
    bool ok;

    make_test_image(original, IMG_W, IMG_H);
    memset(decoded, 0, sizeof(decoded));

    /* The capacity query must be a real upper bound on the encoder output. */
    const size_t max_size = lib_jpeg_encode_max_size(IMG_W, IMG_H, quality);
    assert(max_size > 0U);
    assert(max_size <= sizeof(jpeg_buf));

    ok = lib_jpeg_encode(original, IMG_W, IMG_H, quality, jpeg_buf, sizeof(jpeg_buf), &jpeg_size);
    assert(ok);
    assert(jpeg_size > 100U);
    assert(jpeg_size <= sizeof(jpeg_buf));
    assert(jpeg_size <= max_size);

    printf("  quality %u: encoded %zu bytes\n", (unsigned)quality, jpeg_size);

    /* First verify we can read the JPEG info. */
    ok = lib_jpeg_info(jpeg_buf, jpeg_size, &info);
    assert(ok);
    printf("    info: %ux%u, %u components, subsampling %u\n", info.width, info.height,
           info.components, info.subsampling);
    assert(info.width == IMG_W);
    assert(info.height == IMG_H);
    assert(info.components == 3U);
    assert(info.subsampling == LIB_JPEG_SUBSAMPLING_420);

    /* Decode back. */
    ok = lib_jpeg_decode(jpeg_buf, jpeg_size, decoded, (uint16_t)IMG_W, (uint16_t)IMG_W,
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
    /* Catches scrambles (colors wrong) that non-zero counting misses. */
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
    lib_jpeg_info_t info;

    make_test_image(original, IMG_W, IMG_H);
    assert(lib_jpeg_encode(original, IMG_W, IMG_H, 50U, good, sizeof(good), &jpeg_size));
    assert(lib_jpeg_decode(good, jpeg_size, decoded, IMG_W, IMG_W, IMG_H, NULL));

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
        assert(!lib_jpeg_decode(bad, jpeg_size, decoded, IMG_W, IMG_W, IMG_H, NULL));
        if (cases[i].check_info)
            assert(!lib_jpeg_info(bad, jpeg_size, &info));
        printf("rejected\n");
    }
}

/* RGB8 decode, its length query, and both caller-owned scratch entry points
 * on a baseline image: the scratch paths must agree bit-for-bit with the
 * non-scratch paths. */
static void test_rgb8_and_scratch_paths(void) {
    uint16_t original[IMG_W * IMG_H];
    uint16_t scratch_decoded[IMG_W * IMG_H];
    size_t jpeg_size = 0U;
    lib_jpeg_info_t info;

    make_test_image(original, IMG_W, IMG_H);
    assert(lib_jpeg_encode(original, IMG_W, IMG_H, 90U, jpeg_buf, sizeof(jpeg_buf), &jpeg_size));
    assert(lib_jpeg_info(jpeg_buf, jpeg_size, &info));
    assert(lib_jpeg_decode(jpeg_buf, jpeg_size, decoded, IMG_W, IMG_W, IMG_H, NULL));

    const size_t rgb8_len = lib_jpeg_rgb8_len(info.width, info.height);
    assert(rgb8_len == (size_t)IMG_W * IMG_H * 3U);
    assert(lib_jpeg_rgb8_len(0U, 10U) == 0U);
    assert(lib_jpeg_rgb8_len(LIB_JPEG_MAX_DIMENSION + 1U, 10U) == 0U);

    uint8_t *rgb8 = malloc(rgb8_len);
    assert(rgb8 != NULL);
    assert(lib_jpeg_decode_rgb8(jpeg_buf, jpeg_size, rgb8, rgb8_len, &info));
    assert(info.width == IMG_W && info.height == IMG_H);
    /* A too-small RGB8 buffer is a refusal, not a partial decode. */
    assert(!lib_jpeg_decode_rgb8(jpeg_buf, jpeg_size, rgb8, rgb8_len - 1U, NULL));

    uint32_t rgb8_nonzero = 0U;
    for (size_t i = 0U; i < rgb8_len; i++) {
        if (rgb8[i] != 0U) {
            rgb8_nonzero++;
        }
    }
    assert(rgb8_nonzero > (uint32_t)(rgb8_len * 3U / 4U));

    const size_t scratch_len = lib_jpeg_scratch_len(jpeg_buf, jpeg_size);
    assert(scratch_len > 0U);
    uint8_t *scratch = malloc(scratch_len);
    uint8_t *rgb8_scratch = malloc(rgb8_len);
    assert(scratch != NULL && rgb8_scratch != NULL);

    assert(lib_jpeg_decode_scratch(jpeg_buf, jpeg_size, scratch_decoded, IMG_W, IMG_W, IMG_H,
                                   scratch, scratch_len, NULL));
    assert(memcmp(scratch_decoded, decoded, sizeof(decoded)) == 0);
    /* One byte short of scratch is refused. */
    assert(!lib_jpeg_decode_scratch(jpeg_buf, jpeg_size, scratch_decoded, IMG_W, IMG_W, IMG_H,
                                    scratch, scratch_len - 1U, NULL));

    assert(lib_jpeg_decode_rgb8_scratch(jpeg_buf, jpeg_size, rgb8_scratch, rgb8_len, scratch,
                                        scratch_len, NULL));
    assert(memcmp(rgb8_scratch, rgb8, rgb8_len) == 0);

    free(rgb8);
    free(rgb8_scratch);
    free(scratch);
}

/* The pinned ten-cover master set is 600x600 4:4:4 progressive. At 16,875
 * blocks it is above lib-jpeg's 4,096-block bounded fallback, so the
 * two-argument decode refuses it and the caller-owned scratch entry points
 * are the path that decodes it exactly. */
#ifndef JPEG_PROGRESSIVE_COVER
#define JPEG_PROGRESSIVE_COVER ""
#endif

static void test_large_progressive_cover_scratch(void) {
    FILE *file;
    long length;
    uint8_t *data;
    lib_jpeg_info_t info;
    uint16_t small[64U * 64U];
    uint32_t nonzero = 0U;

    assert(strlen(JPEG_PROGRESSIVE_COVER) > 0U);
    file = fopen(JPEG_PROGRESSIVE_COVER, "rb");
    assert(file != NULL);
    assert(fseek(file, 0L, SEEK_END) == 0);
    length = ftell(file);
    assert(length > 1000L);
    assert(fseek(file, 0L, SEEK_SET) == 0);
    data = malloc((size_t)length);
    assert(data != NULL);
    assert(fread(data, 1U, (size_t)length, file) == (size_t)length);
    assert(fclose(file) == 0);

    assert(lib_jpeg_info(data, (size_t)length, &info));
    printf("  progressive cover: %ux%u, %u components, subsampling %u\n", info.width, info.height,
           info.components, info.subsampling);
    assert(info.width == 600U);
    assert(info.height == 600U);
    assert(info.components == 3U);
    assert(info.subsampling == LIB_JPEG_SUBSAMPLING_444);

    /* The bounded fallback refuses it; that refusal is the reason the
     * scratch API exists, so it is asserted rather than worked around. */
    assert(!lib_jpeg_decode(data, (size_t)length, small, 64U, 64U, 64U, NULL));

    const size_t scratch_len = lib_jpeg_scratch_len(data, (size_t)length);
    assert(scratch_len > 0U);
    uint8_t *scratch = malloc(scratch_len);
    assert(scratch != NULL);
    assert(lib_jpeg_decode_scratch(data, (size_t)length, small, 64U, 64U, 64U, scratch, scratch_len,
                                   &info));
    for (uint32_t i = 0U; i < 64U * 64U; i++) {
        if (small[i] != 0U) {
            nonzero++;
        }
    }
    printf("  scratch 64x64 decode: %u / 4096 non-zero pixels\n", (unsigned)nonzero);
    assert(nonzero > (64U * 64U * 3U) / 4U);

    const size_t rgb8_len = lib_jpeg_rgb8_len(info.width, info.height);
    assert(rgb8_len == (size_t)600U * 600U * 3U);
    uint8_t *rgb8 = malloc(rgb8_len);
    assert(rgb8 != NULL);
    assert(lib_jpeg_decode_rgb8_scratch(data, (size_t)length, rgb8, rgb8_len, scratch, scratch_len,
                                        NULL));
    uint32_t rgb8_nonzero = 0U;
    for (size_t i = 0U; i < rgb8_len; i += 97U) {
        if (rgb8[i] != 0U) {
            rgb8_nonzero++;
        }
    }
    assert(rgb8_nonzero > 0U);

    free(rgb8);
    free(scratch);
    free(data);
}

int main(void) {
    uint8_t q;
    printf("=== JPEG roundtrip test (Q1..Q100, lib-jpeg C ABI) ===\n");

    for (q = 1; q <= 100; q++) {
        test_roundtrip_quality(q, (q <= 10) ? 9.0 : 8.5);
    }

    test_malformed_headers_rejected();
    test_rgb8_and_scratch_paths();
    test_large_progressive_cover_scratch();

    printf("=== PASS (100/100 qualities + malformed headers + rgb8/scratch + progressive cover) "
           "===\n");
    return 0;
}
