/* SPDX-License-Identifier: BSD-3-Clause */
/* Consolidated debug output for the J-Link HIL harness.
 *
 * Everything goes to SEGGER RTT channel 0: RTT writes to a circular buffer
 * in SRAM that the J-Link reads directly — no ITM, TPIU, SWO pin, or debug
 * power domain needed. This is the single debug transport for this board.
 *
 * printf() → newlib _write() → SEGGER_RTT_Write(0, ...)
 * am_util_stdio_printf() → debug_stdio_callback() → SEGGER_RTT_Write(0, ...)
 */
#ifndef DEBUG_H
#define DEBUG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize debug output. Call once at boot before any printf().
 * Idempotent. */
void debug_init(void);

/* Dump a hex dump of memory to RTT channel 0. */
void debug_hexdump(const char *label, const void *data, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* DEBUG_H */
