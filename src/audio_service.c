/* SPDX-License-Identifier: BSD-3-Clause */
#include "audio_service.h"

#include <string.h>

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

bool audio_service_hardware_ready(const audio_service_t *service) {
    if (service == NULL) {
        return false;
    }
    /* Ready when at least one codec backend is bound. */
    return service->codec.init != NULL || service->legacy_codec.init != NULL;
}
