/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_AUDIO_SERVICE_H
#define AP510_AUDIO_SERVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aic3204_i2c.h"
#include "audio_dsp.h"
#include "i2s_out.h"
#include "native_mailbox.h"

/* The output path is 16-bit stereo at 48 kHz; see docs/AUDIO.md for the
 * arithmetic that makes that exact. */
#define AUDIO_SAMPLE_RATE_HZ I2S_OUT_FS_HZ
#define AUDIO_DMA_FRAMES ((uint32_t)I2S_OUT_HALF_FRAMES)
#define AUDIO_CHANNELS I2S_OUT_CHANNELS

typedef enum {
    AUDIO_SERVICE_OK = 0,
    AUDIO_SERVICE_UNAVAILABLE,
    AUDIO_SERVICE_BAD_ARGUMENT,
    AUDIO_SERVICE_BACKEND_ERROR,
} audio_service_status_t;

/* PCM block for inter-module audio data.
 *
 * `samples` points into a caller-owned static buffer (no malloc).  The pool
 * is sized by the consumer — typically AUDIO_DMA_FRAMES stereo frames = 512 B.
 */
typedef struct {
    int16_t *samples;
    size_t frames;
    uint8_t channels;
    uint32_t sample_rate_hz;
} pcm_block_t;

/* ── AIC3204 codec backend (target codec) ──────────────────────────────── */

typedef struct {
    audio_service_status_t (*init)(void *context);
    audio_service_status_t (*start)(void *context);
    audio_service_status_t (*stop)(void *context);
    audio_service_status_t (*set_volume_db_q8)(void *context, int32_t db_q8);
    /* Write interleaved stereo PCM frames to the codec's playback FIFO.
     * Returns the number of frames actually written (may be < count if the
     * FIFO is full; non-blocking). NULL = no backend wired (player skips). */
    size_t (*write)(void *context, const int16_t *pcm, size_t frames);
    void *context;
} aic3204_backend_t;

/* ── AUDA1777 codec backend (EVB soundkit module) ──────────────────────── */

typedef struct {
    audio_service_status_t (*init)(void *context);
    audio_service_status_t (*start)(void *context);
    audio_service_status_t (*stop)(void *context);
    audio_service_status_t (*set_volume_db_q8)(void *context, int32_t db_q8);
    size_t (*write)(void *context, const int16_t *pcm, size_t frames);
    void *context;
} auda1777_backend_t;

/* ── PDM microphone backend ────────────────────────────────────────────── */

typedef struct {
    audio_service_status_t (*init)(void *context);
    audio_service_status_t (*start)(void *context);
    audio_service_status_t (*stop)(void *context);
    void *context;
} pdm_backend_t;

typedef struct {
    int (*decode)(void *context, const uint8_t *input, size_t input_size, pcm_block_t *output);
    int (*encode)(void *context, const pcm_block_t *input, uint8_t *output, size_t output_capacity);
    void *context;
} mp3_backend_t;

/* ── Audio service state ───────────────────────────────────────────────── */

/* The AIC3204 + I2S0 output path. `init` runs the codec's I2C register
 * sequence and then brings the I2S ring up; `ready` reports both halves, so a
 * partially bound path can never claim to be ready. */
typedef struct {
    audio_service_status_t (*init)(void *context);
    audio_service_status_t (*start)(void *context);
    audio_service_status_t (*stop)(void *context);
    size_t (*write)(void *context, const int16_t *interleaved_stereo, size_t frames);
    bool (*ready)(void *context);
    void *context;
} aic3204_output_backend_t;

/* State behind the built-in output backend. Owned by audio_service_t so the
 * binder needs no allocation. */
typedef struct {
    i2s_out_t *ring;
    const aic3204_i2c_hal_t *codec_i2c;
    bool codec_initialised;
    bool started;
    /* Preset applied by output_init through aic3204_eq_apply_preset(). The
     * authority is src/audio_dsp.c; no register bytes are duplicated here. */
    audio_dsp_preset_id_t eq_preset;
} aic3204_output_ctx_t;

typedef struct {
    aic3204_backend_t codec;
    auda1777_backend_t legacy_codec;
    pdm_backend_t microphones;
    mp3_backend_t mp3;
    aic3204_output_backend_t output;
    aic3204_output_ctx_t output_ctx;
    uint32_t i2s_dma_events;
    uint32_t pdm_dma_events;
    uint32_t usb_events;
} audio_service_t;

/* ── API ───────────────────────────────────────────────────────────────── */

void audio_service_init(audio_service_t *service);

/* Bind the AIC3204 codec backend (target codec). */
void audio_service_bind_aic3204(audio_service_t *service, const aic3204_backend_t *backend);

/* Bind the AUDA1777 codec backend (EVB soundkit, legacy). */
void audio_service_bind_auda1777(audio_service_t *service, const auda1777_backend_t *backend);

void audio_service_bind_pdm(audio_service_t *service, const pdm_backend_t *backend);
void audio_service_bind_mp3(audio_service_t *service, const mp3_backend_t *backend);
void audio_service_bind_aic3204_output(audio_service_t *service,
                                       const aic3204_output_backend_t *backend);

/* Bind the built-in AIC3204/I2S0 backend over `ring` and the codec's I2C
 * vtable. `ring` must already have been initialised with its I2S vtable
 * (i2s_out_init). The service keeps only pointers; `ring` and `codec_i2c` must
 * outlive it. */
audio_service_status_t audio_service_attach_i2s_output(audio_service_t *service, i2s_out_t *ring,
                                                       const aic3204_i2c_hal_t *codec_i2c);

/* Choose the EQ preset the next output_init() writes to the codec. Flat is
 * the default; an invalid id is refused without changing the choice or
 * touching the bus. Applying the registers themselves happens in start. */
audio_service_status_t audio_service_set_output_eq_preset(audio_service_t *service,
                                                          audio_dsp_preset_id_t preset);

/* Bring the bound output path up (codec sequence, EQ frames, then the I2S
 * ring). */
audio_service_status_t audio_service_start_output(audio_service_t *service);

void audio_service_process_native_event(audio_service_t *service, const native_event_t *event);

/* Returns true when at least one codec backend is bound and ready. */
bool audio_service_hardware_ready(const audio_service_t *service);

#endif
