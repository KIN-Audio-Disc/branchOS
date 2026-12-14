/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * rtic_bridge.h — the C side of the RTIC pilot seam.
 *
 * The ap510_rtic_* entries are implemented in Rust. The C-side accessors are
 * implemented in the existing C owners so the Rust hardware tasks can read
 * the ONE cadence authority per task and call the EXISTING services without
 * copying their state or algorithms. Nothing here starts a scheduler or owns
 * a heap.
 *
 * Final timer sources (docs/RTIC_PILOT_ADR.md): the SysTick exception owns
 * the 30 Hz UI cadence, Ambiq STimer compare0 owns the 250 ms library cadence,
 * and the USB completion ISR is event-driven. Step 5a's tick-hook entry is
 * gone; there is no fourth cadence authority.
 */
#ifndef AP510_RTIC_BRIDGE_H
#define AP510_RTIC_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

#include "audio_service.h"
#include "native_mailbox.h"
#include "ui_source.h"
#include "usb_medium.h"

#ifdef __cplusplus
extern "C" {
#endif

bool ap510_rtic_start(void);
native_mailbox_t *ap510_rtic_native_mailbox(void);
bool ap510_rtic_post_event(const native_event_t *event);
/* Pended by __wrap_am_usb_isr after it has run the vendored DCD handler. */
void ap510_rtic_usb_event(void);

/* C-side accessors for the Rust hardware tasks. They expose existing cadence
 * constants and existing service entry points; they own no new algorithm. */
audio_service_t *system_tasks_audio_service(void);
uint32_t creative_runtime_ui_frame_period_ms(void);
uint32_t system_tasks_library_period_ms(void);

/* Integration 1: bounded transport poll accessors. The ONLY callers are the
 * existing STimer compare0 and USB-completion RTIC hardware tasks — no new
 * timer, pend or C loop exists. Each call drains one bounded hardware FIFO:
 * the BLE driver's 10-entry IPC queue plus at most 8 recovery actions and 4
 * KDP chunks; the CDC side one 512-byte TinyUSB RX FIFO.
 *   - system_tasks_ble_housekeeping(): mini_ble_poll() + ble_mini_host_poll()
 *   - system_tasks_usb_poll(): usb_cdc_task()
 */
void system_tasks_ble_housekeeping(void);
void system_tasks_usb_poll(void);

/* Integration 3: the native (I2S hand-off) hardware task's bounded decode.
 * src/system_tasks.c calls audio_player_task() exactly once: at most
 * AUDIO_PLAYER_BUFFER_FRAMES frames are decoded and at most one non-blocking
 * write is made to the live I2S ring. No timer, software task or extra pend
 * is added for audio; the only cadence is the existing native IRQ 92. */
void system_tasks_audio_decode(void);

#ifdef __cplusplus
}
#endif

#endif /* AP510_RTIC_BRIDGE_H */
