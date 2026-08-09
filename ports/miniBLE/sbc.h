/* SPDX-License-Identifier: BSD-3-Clause */
/* SBC codec decoder for miniBLE A2DP sink.
 * Minimal implementation for 44.1/48 kHz, stereo, 8 subbands. */
#ifndef SBC_H
#define SBC_H

#include <stdint.h>

#define SBC_MAX_FRAME_LEN   512
#define SBC_MAX_BLOCKS      16
#define SBC_MAX_SUBBANDS    8
#define SBC_MAX_CHANNELS    2
#define SBC_MAX_PCM_SAMPLES (SBC_MAX_BLOCKS * SBC_MAX_SUBBANDS * SBC_MAX_CHANNELS)

typedef struct {
    int blocks;
    int subbands;
    int channels;
    int alloc_method;   /* 0= Loudness, 1=SNR */
    int bitpool;
    int sampling_freq;  /* 16000, 32000, 44100, 48000 */
    /* Scale factors and subband samples from last frame */
    int sf[SBC_MAX_CHANNELS][SBC_MAX_SUBBANDS];
    int sb_sample[SBC_MAX_CHANNELS][SBC_MAX_BLOCKS][SBC_MAX_SUBBANDS];
    /* Synthesis filter state */
    int v_offset[SBC_MAX_CHANNELS];
    int v[SBC_MAX_CHANNELS][16 * SBC_MAX_SUBBANDS];
} sbc_state_t;

void sbc_decoder_init(sbc_state_t *sbc);

/* Decode one SBC frame.
 * frame: SBC compressed data
 * frame_len: length of frame in bytes
 * pcm: output buffer (interleaved stereo)
 * Returns number of samples per channel written, or -1 on error. */
int sbc_decode(sbc_state_t *sbc, const uint8_t *frame, int frame_len,
               int16_t *pcm, int max_pcm);

#endif
