/* SPDX-License-Identifier: BSD-3-Clause */
#include "kdp_stream.h"

#include <string.h>

#include "kdp_lock.h"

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

/*
 * The stream is shared between display_task (kdp_stream_begin_frame /
 * kdp_stream_end_frame, plus the encoder calls between them) and ble_task
 * (kdp_stream_next_chunk from the GATT notify path, and kdp_stream_set_mtu on
 * connection events).  Every transition that touches shared state - the
 * transport's frame/offset/chunk_index/active/frame_seq fields, the arena
 * in_flight flags, g_stream.recording, and the overflow counter - runs under
 * g_stream.lock.  The encoder buffer itself needs no lock: while recording is
 * true only the producer writes arena bytes, and the transport never references
 * a recording arena (submit happens in the same locked end_frame that flips
 * recording off).
 */
static struct {
    kdp_lock_t lock;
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

/* Mark whichever arena the transport has finished with as reusable.  Callers
 * must hold g_stream.lock: this reads transport->active and clears the same
 * in_flight flags that begin_frame selects from. */
static void release_finished_arena(void) {
    if (!kdp_transport_busy(&g_stream.transport)) {
        for (unsigned int i = 0U; i < KDP_STREAM_ARENA_COUNT; ++i) {
            g_stream.arenas[i].in_flight = false;
        }
    }
}

void kdp_stream_init(uint16_t att_mtu) {
    /* memset zeroes the lock storage; (re)initialise it before any use. */
    memset(&g_stream, 0, sizeof(g_stream));
    kdp_lock_init(&g_stream.lock);
    kdp_lock_acquire(&g_stream.lock);
    kdp_transport_init(&g_stream.transport, payload_capacity_for(att_mtu));
    kdp_lock_release(&g_stream.lock);
}

void kdp_stream_set_mtu(uint16_t att_mtu) {
    /* Runs on ble_task (connection events) and resets the transport while
     * display_task may be mid-frame: the whole reset is one locked section so
     * the producer cannot observe a half-rebuilt transport or arena set. */
    kdp_lock_acquire(&g_stream.lock);
    /* Re-initialising the transport drops the frame in flight, so free its
     * arena too or it would be leaked until the next successful send. */
    kdp_transport_init(&g_stream.transport, payload_capacity_for(att_mtu));
    for (unsigned int i = 0U; i < KDP_STREAM_ARENA_COUNT; ++i) {
        g_stream.arenas[i].in_flight = false;
    }
    g_stream.recording = false;
    kdp_lock_release(&g_stream.lock);
}

bool kdp_stream_begin_frame(uint16_t clear_colour) {
    unsigned int candidate;
    bool accepted = false;

    kdp_lock_acquire(&g_stream.lock);

    if (!g_stream.recording) {
        release_finished_arena();

        /* Prefer the arena that is not currently being transmitted. */
        candidate = KDP_STREAM_ARENA_COUNT;
        for (unsigned int i = 0U; i < KDP_STREAM_ARENA_COUNT; ++i) {
            if (!g_stream.arenas[i].in_flight) {
                candidate = i;
                break;
            }
        }
        if (candidate != KDP_STREAM_ARENA_COUNT) {
            g_stream.recording_arena = candidate;
            kdp_encoder_init(&g_stream.encoder, g_stream.arenas[candidate].bytes,
                             sizeof(g_stream.arenas[candidate].bytes));
            g_stream.recording = true;

            (void)kdp_encode_clear(&g_stream.encoder, clear_colour);
            accepted = true;
        }
    }

    kdp_lock_release(&g_stream.lock);
    return accepted;
}

bool kdp_stream_recording(void) {
    bool recording;

    kdp_lock_acquire(&g_stream.lock);
    recording = g_stream.recording;
    kdp_lock_release(&g_stream.lock);
    return recording;
}

kdp_encoder_t *kdp_stream_encoder(void) {
    kdp_encoder_t *encoder;

    kdp_lock_acquire(&g_stream.lock);
    encoder = g_stream.recording ? &g_stream.encoder : NULL;
    kdp_lock_release(&g_stream.lock);

    /*
     * The returned pointer is used without the lock for the rest of the frame.
     * That is safe because the consumer never touches the encoder or a
     * recording arena: the transport only references an arena after the locked
     * end_frame submits it, by which point recording is false and the arena is
     * in_flight, so begin_frame will not pick it again until the frame is done.
     */
    return encoder;
}

bool kdp_stream_end_frame(void) {
    bool submitted = false;

    kdp_lock_acquire(&g_stream.lock);

    if (g_stream.recording) {
        g_stream.recording = false;

        (void)kdp_encode_end_frame(&g_stream.encoder);

        if (!kdp_encoder_ok(&g_stream.encoder)) {
            /* Too complex for the arena. Drop it whole - a truncated display
             * list would decode into garbage on the client. */
            g_stream.frames_overflowed++;
        } else {
            submitted = kdp_transport_submit(&g_stream.transport,
                                             g_stream.arenas[g_stream.recording_arena].bytes,
                                             kdp_encoder_length(&g_stream.encoder));
            if (submitted) {
                /* The previous sender's arena is implicitly released: submitting
                 * while busy drops that frame, so only the newest arena is
                 * actually being read. */
                for (unsigned int i = 0U; i < KDP_STREAM_ARENA_COUNT; ++i) {
                    g_stream.arenas[i].in_flight = false;
                }
                g_stream.arenas[g_stream.recording_arena].in_flight = true;
                g_stream.sending_arena = g_stream.recording_arena;
            }
        }
    }

    kdp_lock_release(&g_stream.lock);
    return submitted;
}

bool kdp_stream_next_chunk(uint8_t *out, size_t capacity, size_t *length) {
    bool sent;

    /* Whole chunk read + offset advance + arena release is one locked section,
     * so the transport fields cannot be observed in a torn state by the
     * producer's begin/end_frame and the arena cannot be re-encoded while the
     * transport is mid-chunk. */
    kdp_lock_acquire(&g_stream.lock);
    sent = kdp_transport_next_chunk(&g_stream.transport, out, capacity, length);
    if (sent) {
        release_finished_arena();
    }
    kdp_lock_release(&g_stream.lock);
    return sent;
}

bool kdp_stream_pending(void) {
    bool pending;

    kdp_lock_acquire(&g_stream.lock);
    pending = kdp_transport_busy(&g_stream.transport);
    kdp_lock_release(&g_stream.lock);
    return pending;
}

const kdp_transport_t *kdp_stream_transport(void) {
    /* Read-only view for status reporting. Counters may drift by a frame
     * between the caller's reads; payload_capacity is set once at init. */
    return &g_stream.transport;
}

uint32_t kdp_stream_frames_overflowed(void) {
    uint32_t overflowed;

    kdp_lock_acquire(&g_stream.lock);
    overflowed = g_stream.frames_overflowed;
    kdp_lock_release(&g_stream.lock);
    return overflowed;
}
