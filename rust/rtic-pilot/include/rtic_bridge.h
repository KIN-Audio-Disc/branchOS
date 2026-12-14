/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * rtic_bridge.h — the C side of the RTIC pilot seam.
 *
 * The four ap510_rtic_* entries are implemented in Rust. The C-side accessors
 * are implemented in the existing C owners so the Rust hardware tasks can read
 * the ONE cadence authority per task and call the EXISTING services without
 * copying their state or algorithms. Nothing here starts a scheduler or owns a
 * heap.
 *
 * ap510_rtic_tick_1ms() is a TEMPORARY step 5a bridge: FreeRTOS's 1 ms tick
 * hook calls it; step 5b replaces it with SysTick + Ambiq CTimer + the USB
 * completion ISR before FreeRTOS is removed (docs/RTIC_PILOT_ADR.md).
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
void ap510_rtic_tick_1ms(uint32_t ticks);

/* C-side accessors for the Rust hardware tasks. They expose existing cadence
 * constants and existing service entry points; they own no new algorithm. */
audio_service_t *system_tasks_audio_service(void);
uint32_t creative_runtime_ui_frame_period_ms(void);
uint32_t system_tasks_library_period_ms(void);

#ifdef __cplusplus
}
#endif

#endif /* AP510_RTIC_BRIDGE_H */
