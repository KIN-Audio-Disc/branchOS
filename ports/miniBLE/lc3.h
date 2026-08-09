/* SPDX-License-Identifier: BSD-3-Clause */
/* LC3 codec for miniBLE LE Audio.
 * Minimal decoder for 48 kHz / 10 ms / mono (the KIN sink configuration).
 * Implements the core of ETSI TS 103 634 (LC3 codec). */
#ifndef LC3_H
#define LC3_H

#include <stdint.h>

/* LC3 frame parameters for 48 kHz / 10 ms */
#define LC3_SAMPLE_RATE_48K    48000
#define LC3_FRAME_MS           10
#define LC3_FRAME_SAMPLES      480   /* 48000 * 10 / 1000 */
#define LC3_FRAME_BYTES        40    /* 40 bytes for 48 kHz / 10 ms */
#define LC3_BANDS              20    /* number of spectral bands */
#define LC3_SUBFRAMES          4     /* subframes per frame */
#define LC3_SUBFRAME_SAMPLES   120   /* LC3_FRAME_SAMPLES / LC3_SUBFRAMES */
#define LC3_MDCT_ORDER         240   /* LC3_FRAME_SAMPLES / 2 */

/* Decode one LC3 frame.
 * frame: LC3_FRAME_BYTES bytes of compressed data
 * pcm: output buffer, must hold LC3_FRAME_SAMPLES int16_t samples
 * Returns 0 on success, -1 on error. */
int lc3_decode(const uint8_t *frame, int16_t *pcm);

/* Initialize the LC3 decoder state (call once before first decode). */
void lc3_decoder_init(void);

#endif
