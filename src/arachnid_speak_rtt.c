/* SPDX-License-Identifier: BSD-3-Clause */
/* Firmware binding: the only place that knows the RTT implementation. */
#include "arachnid_speak.h"

#include "segger_rtt.h"

static int arachnid_speak_rtt_write(void *ctx, const void *bytes, size_t len) {
    (void)ctx;
    if (bytes == NULL || len == 0u || len > 0xffffffffu) {
        return -1;
    }
    const uint32_t written = SEGGER_RTT_Write(0u, bytes, (uint32_t)len);
    return written == (uint32_t)len ? (int)written : -1;
}

void arachnid_speak_init_rtt(arachnid_speak_t *speak) {
    arachnid_speak_init(speak, arachnid_speak_rtt_write, NULL);
}
