/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN runtime: the unified BLE + WASM + display path.
 *
 * This is the build where the device draws with WASM, shows the result on its
 * own panel, and mirrors the same primitives over BLE as KDP.
 *
 * Why a superloop and not FreeRTOS
 * --------------------------------
 * The creative runtime (creative_runtime.c) uses FreeRTOS tasks; the BLE stack
 * uses a bare-metal cooperative WSF port. Running both would mean two
 * schedulers, and Cordio's reentrancy rules would have to be re-established
 * against task preemption - a lot of subtle risk for no gain here, because
 * everything this build does is periodic and short.
 *
 * So this runtime is one loop on one stack:
 *
 *     for (;;) { ap510_ble_poll(); ap510_ble_idle(); }
 *
 * Frames are rendered from a WSF timer, exactly like the existing HIL
 * heartbeat, which means the frame tick, the BLE dispatcher and the WFI idle
 * logic all agree about when there is work to do. There is one call stack to
 * read in a debugger and no preemption to reason about.
 *
 * creative_runtime.c is left untouched and still serves the FreeRTOS-based
 * standalone creative build.
 */
#ifndef AP510_KIN_RUNTIME_H
#define AP510_KIN_RUNTIME_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    KIN_RUNTIME_OK = 0,
    KIN_RUNTIME_ERR_DISPLAY,
    KIN_RUNTIME_ERR_WASM,
    KIN_RUNTIME_ERR_BLE,
} kin_runtime_status_t;

/*
 * Bring up display, KDP stream, WASM and BLE, in that order.
 *
 * Display and WASM come first so that the very first mirrored frame is already
 * meaningful by the time a client can connect. A WASM failure is not fatal: the
 * runtime falls back to a built-in frame so the panel and the mirror still show
 * something, which makes "is the link working?" separable from "is my sketch
 * working?" when debugging.
 */
kin_runtime_status_t kin_runtime_init(void);

/* Enter the superloop. Does not return. */
void kin_runtime_run(void);

/* Frames rendered since init, for status reporting and HIL assertions. */
uint32_t kin_runtime_frame_count(void);

#endif
