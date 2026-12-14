/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * rtic_bridge.h — the C side of the RTIC pilot seam.
 *
 * The four ap510_rtic_* entries are implemented in Rust. The two
 * system_tasks_* entries are C-side accessors implemented in src/system_tasks.c
 * so the Rust task can call the EXISTING audio service without copying its
 * state or its algorithm. Nothing here starts a scheduler or owns a heap.
 */
#ifndef AP510_RTIC_BRIDGE_H
#define AP510_RTIC_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

#include "audio_service.h"
#include "native_mailbox.h"

#ifdef __cplusplus
extern "C" {
#endif

bool ap510_rtic_start(void);
native_mailbox_t *ap510_rtic_native_mailbox(void);
bool ap510_rtic_post_event(const native_event_t *event);
void ap510_rtic_ui_tick(uint32_t ticks);

/* C-side accessors for the Rust hardware task (src/system_tasks.c). */
audio_service_t *system_tasks_audio_service(void);

#ifdef __cplusplus
}
#endif

#endif /* AP510_RTIC_BRIDGE_H */
