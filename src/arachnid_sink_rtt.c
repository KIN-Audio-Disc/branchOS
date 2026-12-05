/* SPDX-License-Identifier: BSD-3-Clause */
/* Firmware binding: the only place that knows the RTT implementation. */
#include "arachnid_sink.h"

#include "segger_rtt.h"

static int arachnid_sink_rtt_write(void *ctx, unsigned channel, const void *bytes, size_t len) {
    (void)ctx;
    if (len > 0xffffffffu) {
        return -1;
    }
    return (int)SEGGER_RTT_Write((uint32_t)channel, bytes, (uint32_t)len);
}

void arachnid_sink_init_rtt(arachnid_sink_t *sink, arachnid_ring_t *ring) {
    arachnid_sink_init(sink, ring, arachnid_sink_rtt_write, NULL);
}
