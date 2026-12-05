/* SPDX-License-Identifier: BSD-3-Clause */
#include "arachnid_sink.h"

#include <stdio.h>
#include <string.h>

#define ARACHNID_SINK_LINE_CAP 128u

static size_t format_record(char *line, size_t cap, const arachnid_record_t *r, int boot) {
    int n = snprintf(line, cap,
                     "[ARACHNID]%s seq=%lu module=%lu level=%u code=%u "
                     "arg0=%lu arg1=%lu\r\n",
                     boot ? " boot" : "", (unsigned long)r->seq, (unsigned long)r->module,
                     (unsigned)r->level, (unsigned)r->code, (unsigned long)r->arg0,
                     (unsigned long)r->arg1);
    if (n < 0) {
        return 0u;
    }
    const size_t written = (size_t)n;
    return written < cap ? written : cap - 1u;
}

void arachnid_sink_init(arachnid_sink_t *sink, arachnid_ring_t *ring, arachnid_sink_write_fn write,
                        void *ctx) {
    if (sink == NULL || ring == NULL || write == NULL) {
        return;
    }
    memset(sink, 0, sizeof(*sink));
    sink->ring = ring;
    sink->write = write;
    sink->ctx = ctx;
    arachnid_ring_init(ring);
}

uint32_t arachnid_sink_drain(arachnid_sink_t *sink) {
    if (sink == NULL || sink->ring == NULL || sink->write == NULL) {
        return 0u;
    }
    arachnid_record_t record;
    char line[ARACHNID_SINK_LINE_CAP];
    uint32_t written = 0u;
    /* The ring stops at an unpublished gap; a bounded pass prevents a hot
     * producer from keeping a boot drain in this loop forever. */
    const uint32_t budget = (uint32_t)ARACHNID_LOG_CAPACITY;
    while (written < budget && arachnid_ring_drain(sink->ring, &record) != 0) {
        const size_t len = format_record(line, sizeof(line), &record, 0);
        if (len != 0u && sink->write(sink->ctx, ARACHNID_SINK_CHANNEL, line, len) < 0) {
            break;
        }
        written++;
    }
    sink->records += written;
    sink->drops = arachnid_ring_drops(sink->ring);
    return written;
}

void arachnid_sink_boot(arachnid_sink_t *sink) {
    if (sink == NULL || sink->ring == NULL || sink->write == NULL) {
        return;
    }
    arachnid_ring_log(sink->ring, (uint16_t)ARACHNID_SINK_MODULE_BOOT, 1u,
                      (uint8_t)ARACHNID_SINK_CODE_BOOT, 0u, 0u);

    arachnid_record_t record;
    if (arachnid_ring_drain(sink->ring, &record) == 0) {
        return;
    }
    char line[ARACHNID_SINK_LINE_CAP];
    const size_t len = format_record(line, sizeof(line), &record, 1);
    if (len != 0u && sink->write(sink->ctx, ARACHNID_SINK_CHANNEL, line, len) >= 0) {
        sink->records++;
    }
    sink->drops = arachnid_ring_drops(sink->ring);
}
