/* SPDX-License-Identifier: BSD-3-Clause */
#include "audio_service.h"

#include <string.h>

#include "audio_eq.h"

/* ─── built-in AIC3204 + I2S0 output backend ──────────────────────────────
 *
 * This is the backend that actually binds on this board: it owns no state of
 * its own (audio_service_t holds the context), runs the codec's register
 * sequence through the caller's I2C vtable, then brings the I2S ring up. The
 * readiness rule is deliberately conjunctive — a codec that initialised but a
 * ring that never started is not "ready".
 */

static audio_service_status_t output_init(void *context) {
    aic3204_output_ctx_t *ctx = (aic3204_output_ctx_t *)context;
    if (ctx == NULL || ctx->ring == NULL || ctx->codec_i2c == NULL) {
        return AUDIO_SERVICE_UNAVAILABLE;
    }

    ctx->codec_initialised = false;
    ctx->started = false;

    if (aic3204_i2c_init(ctx->codec_i2c, NULL) != AIC3204_OK) {
        return AUDIO_SERVICE_BACKEND_ERROR;
    }
    /* The live path applies the authority's preset after cold start and before
     * the ring moves. Both codec register phases must succeed before the path
     * can report itself ready. */
    if (aic3204_eq_apply_preset(ctx->codec_i2c, ctx->eq_preset, NULL) != AIC3204_OK) {
        return AUDIO_SERVICE_BACKEND_ERROR;
    }
    ctx->codec_initialised = true;

    if (i2s_out_start(ctx->ring, AUDIO_SAMPLE_RATE_HZ) != I2S_OUT_OK) {
        return AUDIO_SERVICE_BACKEND_ERROR;
    }
    ctx->started = true;
    return AUDIO_SERVICE_OK;
}

static audio_service_status_t output_start(void *context) {
    aic3204_output_ctx_t *ctx = (aic3204_output_ctx_t *)context;
    if (ctx == NULL || ctx->ring == NULL) {
        return AUDIO_SERVICE_UNAVAILABLE;
    }
    if (i2s_out_start(ctx->ring, AUDIO_SAMPLE_RATE_HZ) != I2S_OUT_OK) {
        ctx->started = false;
        return AUDIO_SERVICE_BACKEND_ERROR;
    }
    ctx->started = true;
    return AUDIO_SERVICE_OK;
}

static audio_service_status_t output_stop(void *context) {
    aic3204_output_ctx_t *ctx = (aic3204_output_ctx_t *)context;
    if (ctx == NULL || ctx->ring == NULL) {
        return AUDIO_SERVICE_UNAVAILABLE;
    }
    i2s_out_stop(ctx->ring);
    ctx->started = false;
    return AUDIO_SERVICE_OK;
}

static size_t output_write(void *context, const int16_t *interleaved_stereo, size_t frames) {
    aic3204_output_ctx_t *ctx = (aic3204_output_ctx_t *)context;
    if (ctx == NULL || ctx->ring == NULL) {
        return 0;
    }
    return i2s_out_write(ctx->ring, interleaved_stereo, frames);
}

static bool output_ready(void *context) {
    const aic3204_output_ctx_t *ctx = (const aic3204_output_ctx_t *)context;
    if (ctx == NULL || ctx->ring == NULL) {
        return false;
    }
    return ctx->codec_initialised && ctx->started && i2s_out_ready(ctx->ring);
}

/* ─── service ────────────────────────────────────────────────────────────*/

void audio_service_init(audio_service_t *service) {
    if (service != NULL) {
        memset(service, 0, sizeof(*service));
    }
}

void audio_service_bind_aic3204(audio_service_t *service, const aic3204_backend_t *backend) {
    if (service != NULL && backend != NULL) {
        service->codec = *backend;
    }
}

void audio_service_bind_auda1777(audio_service_t *service, const auda1777_backend_t *backend) {
    if (service != NULL && backend != NULL) {
        service->legacy_codec = *backend;
    }
}

void audio_service_bind_pdm(audio_service_t *service, const pdm_backend_t *backend) {
    if (service != NULL && backend != NULL) {
        service->microphones = *backend;
    }
}

void audio_service_bind_mp3(audio_service_t *service, const mp3_backend_t *backend) {
    if (service != NULL && backend != NULL) {
        service->mp3 = *backend;
    }
}

void audio_service_bind_aic3204_output(audio_service_t *service,
                                       const aic3204_output_backend_t *backend) {
    if (service != NULL && backend != NULL) {
        service->output = *backend;
    }
}

audio_service_status_t audio_service_attach_i2s_output(audio_service_t *service, i2s_out_t *ring,
                                                       const aic3204_i2c_hal_t *codec_i2c) {
    if (service == NULL || ring == NULL || codec_i2c == NULL) {
        return AUDIO_SERVICE_BAD_ARGUMENT;
    }

    service->output_ctx.ring = ring;
    service->output_ctx.codec_i2c = codec_i2c;
    service->output_ctx.codec_initialised = false;
    service->output_ctx.started = false;

    aic3204_output_backend_t backend;
    backend.init = output_init;
    backend.start = output_start;
    backend.stop = output_stop;
    backend.write = output_write;
    backend.ready = output_ready;
    backend.context = &service->output_ctx;
    audio_service_bind_aic3204_output(service, &backend);
    return AUDIO_SERVICE_OK;
}

audio_service_status_t audio_service_set_output_eq_preset(audio_service_t *service,
                                                          audio_dsp_preset_id_t preset) {
    if (service == NULL || preset >= AUDIO_DSP_PRESET_COUNT) {
        return AUDIO_SERVICE_BAD_ARGUMENT;
    }
    service->output_ctx.eq_preset = preset;
    return AUDIO_SERVICE_OK;
}

audio_service_status_t audio_service_start_output(audio_service_t *service) {
    if (service == NULL || service->output.init == NULL) {
        return AUDIO_SERVICE_UNAVAILABLE;
    }
    return service->output.init(service->output.context);
}

void audio_service_process_native_event(audio_service_t *service, const native_event_t *event) {
    if (service == NULL || event == NULL) {
        return;
    }
    switch (event->type) {
    case NATIVE_EVENT_I2S_HALF:
    case NATIVE_EVENT_I2S_FULL:
        ++service->i2s_dma_events;
        break;
    case NATIVE_EVENT_PDM_HALF:
    case NATIVE_EVENT_PDM_FULL:
        ++service->pdm_dma_events;
        break;
    case NATIVE_EVENT_USB_RX:
    case NATIVE_EVENT_USB_TX:
        ++service->usb_events;
        break;
    case NATIVE_EVENT_NONE:
    default:
        break;
    }
}

/* True only when an output backend is bound and that backend reports the codec
 * initialised *and* the I2S ring running. */
bool audio_service_hardware_ready(const audio_service_t *service) {
    return service != NULL && service->output.init != NULL && service->output.ready != NULL &&
           service->output.ready(service->output.context);
}
