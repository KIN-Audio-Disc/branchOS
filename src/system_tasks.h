/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * system_tasks.h — the runtime layer that is NOT the UI.
 *
 * THREE LAYERS, ONE SEAM EACH. This header is the middle of the three:
 *
 *   1. SERVICES + SERVICE TASKS (this file). The native mailbox, the library
 *      index, the audio service and the display service are constructed here,
 *      and the two tasks that serve them run here: `native` (priority 6, the
 *      AUDA1777 / PDM / USB completion hand-off) and `library` (priority 1,
 *      storage scanning). None of this knows what a frame is.
 *
 *   2. THE UI SOURCE (ui_source.h). Exactly one question — "produce this
 *      frame" — and two implementations: the pure-WAMR host
 *      (src/ui_source_as.c, the default: pinned leafOS core wasm + creative
 *      guest wasm in WAMR) and the legacy WASM sketch runtime
 *      (src/ui_source_legacy.c, AP510_UI_SOURCE=legacy).
 *
 *   3. THE BOOT ENTRY (creative_runtime.h). Still the single call from main(),
 *      unchanged for every caller: it starts layer 1, initialises layer 2,
 *      creates the UI task that drives layer 2 and starts the scheduler.
 *
 * WHY IT IS SPLIT THIS WAY. AP510_UI_SOURCE=as replaces the UI without
 * touching the services, the audio hand-off or the boot order — and
 * AP510_UI_SOURCE=legacy keeps the legacy sketch behaviour byte for byte. A layer change that could
 * reorder the services would be a different change, so nothing here moved order: the four inits run
 * in the sequence creative_runtime_start() ran them.
 */
#ifndef AP510_SYSTEM_TASKS_H
#define AP510_SYSTEM_TASKS_H

#include <stdbool.h>

#include "native_mailbox.h"

/*
 * Construct the services and install the RTIC hardware-task bridge:
 *
 *   native_mailbox_init, library_manager_init, audio_service_init,
 *   display_service_init, ap510_rtic_start()
 *
 * The four final RTIC hardware tasks are bound in rust/rtic/src/tasks.rs:
 *   native (priority 6, am_software0_isr / IRQ 92),
 *   ui (priority 5, SysTick exception),
 *   library (priority 2, am_stimer_cmpr0_isr / IRQ 100),
 *   usb (priority 4, am_software3_isr / IRQ 95).
 *
 * Returns false — after printing the same [ERROR] line this layer printed
 * before the split — when the display service cannot be constructed or the
 * bridge cannot start. No task is created and no scheduler is started here.
 *
 * The GPU/software selection is printed here, straight after the display
 * service exists, because it is a property of the service rather than of
 * whichever UI source later draws through it.
 */
bool system_tasks_start(void);

/*
 * The one native mailbox.
 *
 * It lives here because the ISRs enqueue into it and the `native` task drains
 * it — both sides of the service layer. creative_runtime_native_mailbox()
 * remains the public name for it (creative_runtime.h), so keeping this
 * accessor is what let the state move without changing that header.
 */
native_mailbox_t *system_tasks_native_mailbox(void);

#endif
