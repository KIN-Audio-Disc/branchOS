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

typedef struct {
    int16_t *samples;
    size_t frames;
    uint8_t channels;
    uint32_t sample_rate_hz;
} pcm_block_t;

typedef struct {
    audio_service_status_t (*init)(void *context);
    audio_service_status_t (*start)(void *context);
    audio_service_status_t (*stop)(void *context);
    audio_service_status_t (*set_volume_db_q8)(void *context, int32_t db_q8);
    void *context;
} auda1777_backend_t;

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

typedef struct {
    auda1777_backend_t codec;
    pdm_backend_t microphones;
    mp3_backend_t mp3;
    uint32_t i2s_dma_events;
    uint32_t pdm_dma_events;
    uint32_t usb_events;
} audio_service_t;

void audio_service_init(audio_service_t *service);
void audio_service_bind_auda1777(audio_service_t *service, const auda1777_backend_t *backend);
void audio_service_bind_pdm(audio_service_t *service, const pdm_backend_t *backend);
void audio_service_bind_mp3(audio_service_t *service, const mp3_backend_t *backend);
void audio_service_process_native_event(audio_service_t *service, const native_event_t *event);
bool audio_service_hardware_ready(const audio_service_t *service);

#endif
