/* SPDX-License-Identifier: BSD-3-Clause
 *
 * Robust SWO/ITM debug-printf enable for the J-Link SWO harness.
 *
 * The Ambiq BSP's am_bsp_debug_printf_enable() falls into while(1) when the
 * Crypto block is not powered/idle at boot, hard-hanging the application.
 * This module re-implements the same SWO bring-up with bounded waits and
 * explicit status returns so main() can always continue booting.
 *
 * When successful, printf() output is routed to ITM stimulus port 0, which
 * the J-Link SWO viewer (and `make ble-hil-test`) reads as the
 * "CMSIS-NN smoke test: PASS" / "[HIL] ... BLE advertising started"
 * success markers.
 */
#ifndef SWO_DEBUG_H
#define SWO_DEBUG_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Enable SWO/ITM debug output. Returns true when SWO is up and printf()
 * output is flowing to ITM stimulus port 0; false if the underlying HAL
 * enable failed (bounded wait, never hangs). Safe to call at any point
 * after am_bsp_low_power_init(). */
bool swo_debug_enable(void);

#ifdef __cplusplus
}
#endif

#endif /* SWO_DEBUG_H */
