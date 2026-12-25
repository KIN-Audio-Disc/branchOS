/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Counting fakes around the REAL src/system_tasks.c accessors.
 *
 * system_tasks_start() is not called here; the stubs below only resolve the
 * symbols its object file references, so the two accessors under test are the
 * ones the image links, not copies in this file. The three transport calls
 * they make are counted fakes; the CDC drain itself runs through the real
 * src/usb_cdc.c with a fake one-device-page TinyUSB RX FIFO.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "audio_board_bindings.h"
#include "audio_player.h"
#include "audio_service.h"
#include "ble_mini_host.h"
#include "cdc_firmware_adapter.h"
#include "display_service.h"
#include "library_manager.h"
#include "miniBLE.h"
#include "native_mailbox.h"
#include "rtic_bridge.h"
#include "segger_rtt.h"
#include "system_task_poll_stubs.h"
#include "system_tasks.h"
#include "tusb.h"
#include "usb_cdc.h"
#include "usb_medium.h"

/* ---- dependencies of system_tasks_start(): resolved, not exercised ---- */

void native_mailbox_init(native_mailbox_t *mailbox) {
    (void)mailbox;
}
void library_manager_init(library_manager_t *library) {
    (void)library;
}
void audio_service_init(audio_service_t *service) {
    (void)service;
}
bool audio_board_bindings_boot(audio_service_t *service) {
    (void)service;
    return true;
}
bool display_service_init(void) {
    return true;
}
bool display_service_gpu_enabled(void) {
    return false;
}
int usb_medium_start(void) {
    return 0;
}
void cdc_firmware_adapter_init(void) {
}
bool audio_board_bindings_player_codec(audio_service_t *service, aic3204_backend_t *out) {
    (void)service;
    (void)out;
    return true;
}
void audio_player_bind_codec(const void *backend) {
    (void)backend;
}
void audio_player_task(void) {
}
bool ap510_rtic_start(void) {
    return true;
}

/* ---- the three calls the accessors make, counted ---- */

static uint32_t s_mini_ble_polls;
static uint32_t s_ble_host_polls;
static uint32_t s_usb_cdc_tasks;

void mini_ble_poll(void) {
    ++s_mini_ble_polls;
}
void ble_mini_host_poll(void) {
    ++s_ble_host_polls;
}
void rtt_console_poll(void) {
}

/* src/usb_cdc.c is compiled into this target with usb_cdc_task renamed to
 * real_usb_cdc_task (see tests/host/CMakeLists.txt). The accessor still calls
 * usb_cdc_task, so this wrapper counts the accessor's call before entering the
 * real bounded drain. */
void real_usb_cdc_task(void);
void usb_cdc_task(void) {
    ++s_usb_cdc_tasks;
    real_usb_cdc_task();
}

uint32_t test_mini_ble_poll_calls(void) {
    return s_mini_ble_polls;
}
uint32_t test_ble_mini_host_poll_calls(void) {
    return s_ble_host_polls;
}
uint32_t test_usb_cdc_task_calls(void) {
    return s_usb_cdc_tasks;
}

/* ---- fake TinyUSB RX FIFO, one completion's worth of bytes ---- */

static uint8_t s_fifo[HOST_CDC_FIFO_BYTES];
static uint32_t s_fifo_length;
static uint32_t s_fifo_pos;
static uint32_t s_available_calls;
static uint32_t s_read_calls;
static uint32_t s_bytes_read;
static uint32_t s_max_read;

void test_cdc_fifo_fill(uint32_t bytes) {
    uint32_t i;
    memset(s_fifo, 0, sizeof(s_fifo));
    for (i = 0; i < HOST_CDC_FIFO_BYTES; ++i) {
        s_fifo[i] = (uint8_t)(i & 0xFFU);
    }
    s_fifo_length = (bytes <= HOST_CDC_FIFO_BYTES) ? bytes : HOST_CDC_FIFO_BYTES;
    s_fifo_pos = 0;
    s_available_calls = 0;
    s_read_calls = 0;
    s_bytes_read = 0;
    s_max_read = 0;
}

bool tud_cdc_connected(void) {
    return true;
}

uint32_t tud_cdc_available(void) {
    ++s_available_calls;
    return s_fifo_length - s_fifo_pos;
}

uint32_t tud_cdc_read(void *buffer, uint32_t bufsize) {
    uint32_t left = s_fifo_length - s_fifo_pos;
    uint32_t n = (bufsize < left) ? bufsize : left;
    if (n != 0U && buffer != NULL) {
        memcpy(buffer, &s_fifo[s_fifo_pos], n);
    }
    s_fifo_pos += n;
    ++s_read_calls;
    s_bytes_read += n;
    if (n > s_max_read) {
        s_max_read = n;
    }
    return n;
}

uint32_t tud_cdc_write(const void *buffer, uint32_t bufsize) {
    (void)buffer;
    return bufsize;
}

uint32_t tud_cdc_write_flush(void) {
    return 0;
}

uint32_t test_cdc_available_calls(void) {
    return s_available_calls;
}
uint32_t test_cdc_read_calls(void) {
    return s_read_calls;
}
uint32_t test_cdc_bytes_read(void) {
    return s_bytes_read;
}
uint32_t test_cdc_max_read(void) {
    return s_max_read;
}

void test_poll_fakes_reset(void) {
    s_mini_ble_polls = 0;
    s_ble_host_polls = 0;
    s_usb_cdc_tasks = 0;
    test_cdc_fifo_fill(0);
}
