/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * The application runtime.
 *
 * One FreeRTOS application containing everything the device does: audio
 * services, the WASM sketch, the display, and BLE with the KDP mirror. There
 * used to be three mutually exclusive runtimes - BLE-only, the FreeRTOS
 * creative runtime, and a bare-metal KIN superloop - which could not be built
 * together and each carried their own copy of the frame loop. This replaces
 * all three.
 *
 * Task layout
 * -----------
 *   native   prio 6   drains the ISR mailbox into the audio service
 *   ble      prio 4   Cordio dispatch, and the frame tick
 *   library  prio 1   background storage/index work
 *
 * Rendering deliberately runs on the BLE task, driven by a WSF timer, rather
 * than in a task of its own. display_service records every primitive into the
 * KDP stream and the BLE notify callback drains that same stream; putting both
 * on one task keeps the stream single-threaded, so it needs no locking and
 * cannot race. It also leaves exactly one frame loop in the codebase instead
 * of one per runtime.
 *
 * The trade-off is that a heavy sketch delays BLE dispatch instead of being
 * preempted by it. That is a tuning problem you can see (frame time) rather
 * than a correctness problem you cannot (a torn display list), which is the
 * right way round. If a sketch ever does need isolating, give rendering its own
 * task and add a lock around kdp_stream - but do that deliberately.
 */
#ifndef AP510_APP_RUNTIME_H
#define AP510_APP_RUNTIME_H

#include <stdbool.h>
#include <stdint.h>

#include "native_mailbox.h"

/*
 * Create the tasks and start the scheduler. Does not return on success.
 *
 * Returns false only if bring-up failed before the scheduler started. BLE is
 * initialised inside the BLE task, once the kernel is running, so a BLE
 * failure leaves the display and sketch working and reports itself on SWO
 * rather than taking the whole device down.
 */
bool app_runtime_start(void);

/* Mailbox that ISRs post into; owned by the runtime. */
native_mailbox_t *app_runtime_native_mailbox(void);

/* Frames rendered since start, for status reporting and HIL assertions. */
uint32_t app_runtime_frame_count(void);

/*
 * Start mixtape playback (Heaven). The sequencer is wired into player_state
 * via the mixtape audio-ops hooks; this is the entry point the CDC
 * MIXTAPE-PLAY command and the WASM UI playground use. Calling again with a
 * different id restarts from that mixtape.
 */
void app_runtime_play_mixtape(uint32_t mixtape_id);

/* Stop mixtape playback (used by MIXTAPE-STOP and the UI back gesture). */
void app_runtime_stop_mixtape(void);

#endif
