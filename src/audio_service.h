/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_AUDIO_SERVICE_H
#define AP510_AUDIO_SERVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "native_mailbox.h"

#define AUDIO_SAMPLE_RATE_HZ 48000U
#define AUDIO_DMA_FRAMES 128U
#define AUDIO_CHANNELS 2U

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

/* ── Audio service state ───────────────────────────────────────────────── */

typedef struct {
    aic3204_backend_t codec;
    auda1777_backend_t legacy_codec;
    pdm_backend_t microphones;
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

void audio_service_process_native_event(audio_service_t *service, const native_event_t *event);

/* Returns true when at least one codec backend is bound and ready. */
bool audio_service_hardware_ready(const audio_service_t *service);

#endif
