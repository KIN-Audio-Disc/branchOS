/* SPDX-License-Identifier: BSD-3-Clause */
/* Codec interface for miniBLE LE Audio unicast.
 * vtable for Phase-3 LC3 encode/decode. Header-only for now. */
#ifndef ISO_CODEC_H
#define ISO_CODEC_H

#include <stdint.h>

typedef struct {
    void (*init)(void);
    int  (*feed_iso_frame)(uint16_t conn_handle, const uint8_t *sdu, uint16_t len);
    int  (*next_pcm_block)(int16_t *out, uint16_t max_samples);
    void (*reset)(void);
} iso_codec_ops_t;

/* Bind the codec at runtime. NULL means no codec loaded. */
void iso_codec_bind(const iso_codec_ops_t *ops);

/* Active codec (NULL until bound). */
extern const iso_codec_ops_t *g_iso_codec;

#endif
