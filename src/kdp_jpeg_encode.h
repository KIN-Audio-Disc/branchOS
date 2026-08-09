/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Minimal baseline JPEG encoder for KIN cover art.
 *
 * Encodes RGB565 pixels into baseline DCT JPEG. 4:2:0 subsampling,
 * Huffman coding, integer-only, no malloc, deterministic.
 */
#ifndef AP510_KDP_JPEG_ENCODE_H
#define AP510_KDP_JPEG_ENCODE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/*
 * Encode RGB565 to baseline JPEG.
 * quality: 1-100 (typically 80).
 * out_size: bytes written to jpeg_output.
 * Returns false if output buffer too small or input invalid.
 */
bool kdp_jpeg_encode(const uint16_t *rgb565, uint16_t w, uint16_t h,
                     uint8_t quality, uint8_t *jpeg_out, size_t jpeg_cap,
                     size_t *out_size);

/* Upper bound on JPEG output for given dimensions and quality. */
size_t kdp_jpeg_encode_max_size(uint16_t w, uint16_t h, uint8_t quality);

#endif
