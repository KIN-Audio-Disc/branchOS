/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Minimal baseline JPEG decoder for KIN cover art.
 *
 * Decodes SOF0 baseline DCT JPEGs into RGB565. Handles 4:4:4, 4:2:2,
 * and 4:2:0 subsampling. Integer-only, no malloc, deterministic.
 *
 * Limitations: baseline only (SOF0), no progressive/arithmetic, no restart
 * markers, max 256×256. Designed for album cover art decoding on Cortex-M.
 */
#ifndef AP510_KDP_JPEG_DECODE_H
#define AP510_KDP_JPEG_DECODE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint16_t width;
    uint16_t height;
    uint8_t components;  /* 1 (grayscale) or 3 (YCbCr) */
    uint8_t subsampling; /* 0=4:4:4, 1=4:2:2, 2=4:2:0 */
} jpeg_info_t;

/*
 * Decode baseline JPEG to RGB565.
 * rgb565_buffer: caller-owned, row-major, target_w × target_h minimum.
 * buffer_stride: distance in uint16_t between rows (0 = target_w).
 * target_w/target_h: 0 means decode at native size.
 * Returns false on corrupt JPEG or buffer too small.
 */
bool kdp_jpeg_decode(const uint8_t *jpeg_data, size_t jpeg_size,
                     uint16_t *rgb565_buffer, uint16_t buffer_stride,
                     uint16_t target_w, uint16_t target_h,
                     jpeg_info_t *info);

/* Query JPEG dimensions without full decode. */
bool kdp_jpeg_info(const uint8_t *jpeg_data, size_t jpeg_size, jpeg_info_t *info);

#endif
