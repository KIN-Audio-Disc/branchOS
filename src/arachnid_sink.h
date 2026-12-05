/* SPDX-License-Identifier: BSD-3-Clause */
/* Consumer-side RTT sink for the arachnid record ring.
 *
 * The library owns the ring and the 16-byte record; the SINK owns the wire
 * syntax. Here channel 0 is the printf console, so records travel as one
 * printable line each rather than as binary frames. The write callback is
 * injected so the drain and the boot marker are host-testable without RTT. */
#ifndef ARACHNID_SINK_H
#define ARACHNID_SINK_H

#include <stddef.h>
#include <stdint.h>

#include "arachnid/arachnid.h"

#define ARACHNID_SINK_CHANNEL 0u
#define ARACHNID_SINK_MODULE_BOOT 1u
#define ARACHNID_SINK_CODE_BOOT 1u

typedef int (*arachnid_sink_write_fn)(void *ctx, unsigned channel, const void *bytes, size_t len);

typedef struct {
    arachnid_ring_t *ring;
    arachnid_sink_write_fn write;
    void *ctx;
    uint32_t records;
    uint32_t drops;
} arachnid_sink_t;

/* Reset the ring and bind a sink. `write` must not be NULL. */
void arachnid_sink_init(arachnid_sink_t *sink, arachnid_ring_t *ring, arachnid_sink_write_fn write,
                        void *ctx);

/* Bind the same sink to SEGGER_RTT_Write on channel 0 (firmware only). */
void arachnid_sink_init_rtt(arachnid_sink_t *sink, arachnid_ring_t *ring);

/* Drain every in-order published record to the sink. Returns the number of
 * records written; drops seen during the pass are accumulated in `sink`. */
uint32_t arachnid_sink_drain(arachnid_sink_t *sink);

/* Log and immediately drain one named boot record. This is the marker the
 * host test asserts and the line the owner sees beside the printf boot lines. */
void arachnid_sink_boot(arachnid_sink_t *sink);

#endif /* ARACHNID_SINK_H */
