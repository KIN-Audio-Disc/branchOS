/* SPDX-License-Identifier: BSD-3-Clause */
/* Consolidated debug output — all printf() goes to SEGGER RTT channel 0. */
#include "debug.h"
#include "am_util_stdio.h"
#include "segger_rtt.h"

#include <string.h>

static bool s_initialized;

/* Ambiq stdio callback — routes am_util_stdio_printf() to RTT channel 0
 * so SDK driver messages (e.g. the BLE radio's "IPC Share Memory" boot
 * output) land on the same terminal as the app's printf(). */
static void debug_stdio_callback(char *pcString) {
    if (pcString != NULL) {
        SEGGER_RTT_Write(0, pcString, (uint32_t)strlen(pcString));
    }
}

void debug_init(void) {
    if (s_initialized) {
        return;
    }
    s_initialized = true;
    SEGGER_RTT_Init();
    /* Route Ambiq's formatter to RTT as well, so both printf() and
     * am_util_stdio_printf() reach the same channel. */
    am_util_stdio_printf_init(debug_stdio_callback);
}

void debug_hexdump(const char *label, const void *data, uint32_t len) {
    const uint8_t *p = (const uint8_t *)data;
    char line[16 + 1];
    if (label != NULL) {
        SEGGER_RTT_Write(0, label, (uint32_t)strlen(label));
        SEGGER_RTT_Write(0, "\n", 1);
    }
    for (uint32_t i = 0; i < len; i += 16) {
        uint32_t n = len - i;
        if (n > 16)
            n = 16;
        /* Render the ASCII row */
        for (uint32_t j = 0; j < n; j++) {
            uint8_t c = p[i + j];
            line[j] = (c >= 0x20 && c < 0x7F) ? (char)c : '.';
        }
        line[n] = '\0';
        SEGGER_RTT_Write(0, line, n);
        SEGGER_RTT_Write(0, "\n", 1);
    }
}

/*
 * Retarget newlib's _write() so printf() reaches RTT channel 0.
 * Pure SRAM — no power-domain, ITM, or TPIU concerns.
 */
// NOLINTNEXTLINE(bugprone-reserved-identifier) -- required newlib printf syscall hook
int _write(int file, char *ptr, int len) {
    (void)file;
    return (int)SEGGER_RTT_Write(0, ptr, (uint32_t)len);
}
