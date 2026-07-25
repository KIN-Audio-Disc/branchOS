/* SPDX-License-Identifier: BSD-3-Clause */
#include "kdp_stream.h"

#include <string.h>

/*
 * ATT overhead for a notification: 1 byte opcode + 2 bytes attribute handle.
 * Payload per chunk is therefore MTU - 3 - KDP_CHUNK_HEADER_SIZE.
 */
#define ATT_NOTIFY_OVERHEAD 3U

/* Smallest ATT MTU any peer may negotiate; also our floor for chunk sizing. */
#define ATT_MTU_MINIMUM 23U

#define KDP_STREAM_ARENA_COUNT 2U

typedef struct {
    uint8_t bytes[KDP_STREAM_ARENA_BYTES];
    bool in_flight;
} kdp_stream_arena_t;

static struct {
    kdp_stream_arena_t arenas[KDP_STREAM_ARENA_COUNT];
    kdp_encoder_t encoder;
    kdp_transport_t transport;
    unsigned int recording_arena;
    unsigned int sending_arena;
    bool recording;
    uint32_t frames_overflowed;
} g_stream;

static uint16_t payload_capacity_for(uint16_t att_mtu) {
    uint16_t usable;

    if (att_mtu < ATT_MTU_MINIMUM) {
        att_mtu = ATT_MTU_MINIMUM;
    }
    usable = (uint16_t)(att_mtu - ATT_NOTIFY_OVERHEAD);
    if (usable <= (uint16_t)KDP_CHUNK_HEADER_SIZE) {
        return 1U;
    }
    return (uint16_t)(usable - (uint16_t)KDP_CHUNK_HEADER_SIZE);
}

/* Mark whichever arena the transport has finished with as reusable. */
static void release_finished_arena(void) {
    if (!kdp_transport_busy(&g_stream.transport)) {
        for (unsigned int i = 0U; i < KDP_STREAM_ARENA_COUNT; ++i) {
            g_stream.arenas[i].in_flight = false;
        }
    }
}

void kdp_stream_init(uint16_t att_mtu) {
    memset(&g_stream, 0, sizeof(g_stream));
    kdp_transport_init(&g_stream.transport, payload_capacity_for(att_mtu));
}

void kdp_stream_set_mtu(uint16_t att_mtu) {
    /* Re-initialising the transport drops the frame in flight, so free its
     * arena too or it would be leaked until the next successful send. */
    kdp_transport_init(&g_stream.transport, payload_capacity_for(att_mtu));
    for (unsigned int i = 0U; i < KDP_STREAM_ARENA_COUNT; ++i) {
        g_stream.arenas[i].in_flight = false;
    }
    g_stream.recording = false;
}

bool kdp_stream_begin_frame(uint16_t clear_colour) {
    unsigned int candidate;

    if (g_stream.recording) {
        return false;
    }

    release_finished_arena();

    /* Prefer the arena that is not currently being transmitted. */
    candidate = KDP_STREAM_ARENA_COUNT;
    for (unsigned int i = 0U; i < KDP_STREAM_ARENA_COUNT; ++i) {
        if (!g_stream.arenas[i].in_flight) {
            candidate = i;
            break;
        }
    }
    if (candidate == KDP_STREAM_ARENA_COUNT) {
        return false;
    }

    g_stream.recording_arena = candidate;
    kdp_encoder_init(&g_stream.encoder, g_stream.arenas[candidate].bytes,
                     sizeof(g_stream.arenas[candidate].bytes));
    g_stream.recording = true;

    (void)kdp_encode_clear(&g_stream.encoder, clear_colour);
    return true;
}

bool kdp_stream_recording(void) {
    return g_stream.recording;
}

kdp_encoder_t *kdp_stream_encoder(void) {
    return g_stream.recording ? &g_stream.encoder : NULL;
}

bool kdp_stream_end_frame(void) {
    bool submitted;

    if (!g_stream.recording) {
        return false;
    }
    g_stream.recording = false;

    (void)kdp_encode_end_frame(&g_stream.encoder);

    if (!kdp_encoder_ok(&g_stream.encoder)) {
        /* Too complex for the arena. Drop it whole - a truncated display list
         * would decode into garbage on the client. */
        g_stream.frames_overflowed++;
        return false;
    }

    submitted = kdp_transport_submit(&g_stream.transport,
                                     g_stream.arenas[g_stream.recording_arena].bytes,
                                     kdp_encoder_length(&g_stream.encoder));
    if (!submitted) {
        return false;
    }

    /* The previous sender's arena is implicitly released: submitting while busy
     * drops that frame, so only the newest arena is actually being read. */
    for (unsigned int i = 0U; i < KDP_STREAM_ARENA_COUNT; ++i) {
        g_stream.arenas[i].in_flight = false;
    }
    g_stream.arenas[g_stream.recording_arena].in_flight = true;
    g_stream.sending_arena = g_stream.recording_arena;
    return true;
}

bool kdp_stream_next_chunk(uint8_t *out, size_t capacity, size_t *length) {
    bool sent = kdp_transport_next_chunk(&g_stream.transport, out, capacity, length);
    if (sent) {
        release_finished_arena();
    }
    return sent;
}

bool kdp_stream_pending(void) {
    return kdp_transport_busy(&g_stream.transport);
}

const kdp_transport_t *kdp_stream_transport(void) {
    return &g_stream.transport;
}

uint32_t kdp_stream_frames_overflowed(void) {
    return g_stream.frames_overflowed;
}
