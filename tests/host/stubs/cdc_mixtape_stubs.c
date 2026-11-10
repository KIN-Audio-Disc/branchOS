/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host stubs for src/cdc_protocol.c.
 *
 * cdc_protocol.c routes its responses through usb_cdc_write and touches the
 * audio player, catalog, and mixtape playback entry points. This file
 * provides capture-based stubs for those surfaces so the CDC MIXTAPE-*
 * command layer is host-testable without USB or audio hardware.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "audio_player.h"
#include "kin_catalog.h"
#include "usb_cdc.h"

#include "app_runtime.h"

/* ---- usb_cdc capture ---- */

#define CDC_CAPTURE_MAX 4096
static uint8_t s_cdc_capture[CDC_CAPTURE_MAX];
static size_t s_cdc_capture_len;
static usb_cdc_rx_callback_t s_rx_callback;

size_t usb_cdc_write(const void *data, size_t length) {
    if (length > CDC_CAPTURE_MAX - s_cdc_capture_len) {
        length = CDC_CAPTURE_MAX - s_cdc_capture_len;
    }
    memcpy(s_cdc_capture + s_cdc_capture_len, data, length);
    s_cdc_capture_len += length;
    return length;
}

void usb_cdc_set_rx_callback(usb_cdc_rx_callback_t callback) {
    s_rx_callback = callback;
}

/* Test helpers (declared in the test file). */
void test_cdc_reset(void) {
    s_cdc_capture_len = 0;
}

void test_cdc_feed_line(const char *line) {
    if (s_rx_callback != NULL) {
        s_rx_callback((const uint8_t *)line, strlen(line));
        s_rx_callback((const uint8_t *)"\n", 1);
    }
}

const uint8_t *test_cdc_capture(size_t *len_out) {
    if (len_out != NULL) {
        *len_out = s_cdc_capture_len;
    }
    return s_cdc_capture;
}

bool usb_cdc_init(void) {
    return true;
}
void usb_cdc_task(void) {
}
bool usb_cdc_connected(void) {
    return true;
}
size_t usb_cdc_read(void *buffer, size_t max_length) {
    (void)buffer;
    (void)max_length;
    return 0;
}

/* ---- audio_player stubs ---- */

static audio_player_state_t s_audio_state = AUDIO_PLAYER_STOPPED;

void audio_player_init(void) {
    s_audio_state = AUDIO_PLAYER_STOPPED;
}
bool audio_player_load(const char *path) {
    (void)path;
    return true;
}
bool audio_player_play(void) {
    s_audio_state = AUDIO_PLAYER_PLAYING;
    return true;
}
void audio_player_stop(void) {
    s_audio_state = AUDIO_PLAYER_STOPPED;
}
void audio_player_pause(void) {
    s_audio_state = AUDIO_PLAYER_PAUSED;
}
void audio_player_resume(void) {
    s_audio_state = AUDIO_PLAYER_PLAYING;
}
bool audio_player_seek(uint32_t position_ms) {
    (void)position_ms;
    return true;
}
audio_player_state_t audio_player_state(void) {
    return s_audio_state;
}
bool audio_player_info(audio_player_info_t *info) {
    if (info == NULL) {
        return false;
    }
    info->duration_ms = 0;
    info->sample_rate = 48000;
    info->channels = 2;
    return true;
}
void audio_player_set_volume(int32_t db_q8) {
    (void)db_q8;
}
uint32_t audio_player_position_ms(void) {
    return 0;
}

/* ---- kin_catalog stubs: kin_catalog_count/get come from
 * kin_catalog_fake.c; add the remaining cdc_protocol-referenced entries. */

kin_catalog_status_t kin_catalog_put(const kin_catalog_record_t *record) {
    (void)record;
    return KIN_CATALOG_OK;
}
kin_catalog_status_t kin_catalog_remove(uint32_t id) {
    (void)id;
    return KIN_CATALOG_OK;
}
uint32_t kin_catalog_scan(void) {
    return 0;
}

/* ---- fs_storage stubs (existing handlers reference these) ---- */

#include "fs_storage.h"

uint64_t fs_storage_free_bytes(void) {
    return 0;
}
uint64_t fs_storage_total_bytes(void) {
    return 0;
}
bool fs_storage_ready(void) {
    return false;
}

/* ---- app_runtime stubs ---- */

static int s_mixtape_play_calls;
static int s_mixtape_stop_calls;
static uint32_t s_last_mixtape_id;

void app_runtime_play_mixtape(uint32_t mixtape_id) {
    s_mixtape_play_calls++;
    s_last_mixtape_id = mixtape_id;
}

void app_runtime_stop_mixtape(void) {
    s_mixtape_stop_calls++;
}

int test_mixtape_play_calls(void) {
    return s_mixtape_play_calls;
}
int test_mixtape_stop_calls(void) {
    return s_mixtape_stop_calls;
}
uint32_t test_last_mixtape_id(void) {
    return s_last_mixtape_id;
}
