/* SPDX-License-Identifier: BSD-3-Clause */
#include "kdp_transport.h"

#include <string.h>

static void begin_frame(kdp_transport_t *transport, const uint8_t *frame, size_t length,
                        uint16_t chunks, uint8_t flags) {
    transport->frame = frame;
    transport->frame_length = length;
    transport->offset = 0U;
    transport->chunk_index = 0U;
    transport->chunk_count = (uint8_t)chunks;
    /* The header byte is the CODEC's dialect, nothing else. Mask even a
     * caller that still passes a scheduling bit: a peer that accepts only
     * KDP_FLAG_EXTENSIONS rejects every frame whose flags byte carries 0x02 or
     * 0x04 before it reaches the op carrying that signal. */
    transport->flags = (uint8_t)(flags & (uint8_t)KDP_FLAG_EXTENSIONS);
    transport->active = true;
    transport->frame_seq++;
}

void kdp_transport_init(kdp_transport_t *transport, uint16_t payload_capacity) {
    if (transport == NULL) {
        return;
    }
    memset(transport, 0, sizeof(*transport));
    transport->payload_capacity = (payload_capacity == 0U) ? 1U : payload_capacity;
}

uint16_t kdp_transport_chunks_required(const kdp_transport_t *transport, size_t length) {
    size_t capacity;
    size_t chunks;

    if (transport == NULL || length == 0U) {
        return 0U;
    }
    capacity = transport->payload_capacity;
    if (capacity == 0U) {
        return 0U;
    }
    chunks = (length + capacity - 1U) / capacity;
    if (chunks > KDP_MAX_CHUNKS_PER_FRAME) {
        return 0U;
    }
    return (uint16_t)chunks;
}

bool kdp_transport_submit(kdp_transport_t *transport, const uint8_t *frame, size_t length,
                          uint8_t flags) {
    uint16_t chunks;

    if (transport == NULL) {
        return false;
    }

    chunks = (frame == NULL) ? 0U : kdp_transport_chunks_required(transport, length);
    if (chunks == 0U) {
        /*
         * NULL, empty or oversized. Reject without touching the frame in
         * flight - a malformed frame must not be able to cancel a good one.
         * A caller bug is counted here too rather than failing silently, so it
         * shows up in telemetry instead of looking like a healthy link.
         */
        transport->frames_rejected++;
        return false;
    }

    if (transport->active) {
        transport->frames_dropped++;
    }

    transport->frames_submitted++;
    begin_frame(transport, frame, length, chunks, flags);
    return true;
}

bool kdp_transport_next_chunk(kdp_transport_t *transport, uint8_t *out, size_t out_capacity,
                              size_t *out_length) {
    size_t remaining;
    size_t payload;
    bool final_chunk;

    if (transport == NULL || out == NULL || out_length == NULL || !transport->active) {
        return false;
    }
    if (out_capacity < (size_t)KDP_CHUNK_HEADER_SIZE + 1U) {
        return false;
    }

    remaining = transport->frame_length - transport->offset;
    /* The header's chunk_count was derived from payload_capacity at submit
     * time, so a caller buffer holding less than a full payload would take
     * more chunks than the header claims (chunk_index would run past
     * chunk_count). Refuse outright instead of emitting a clipped chunk the
     * client cannot reassemble; the frame is untouched and the caller can
     * retry with an MTU-sized buffer. A tail that fits is still allowed. */
    if (out_capacity - (size_t)KDP_CHUNK_HEADER_SIZE < (size_t)transport->payload_capacity &&
        remaining > out_capacity - (size_t)KDP_CHUNK_HEADER_SIZE) {
        return false;
    }
    payload = transport->payload_capacity;
    if (payload > remaining) {
        payload = remaining;
    }

    final_chunk = (payload == remaining);

    /* Six-byte header (KDP.md §3.1): version, frame_seq, chunk_index,
     * chunk_count, flags, reserved.
     *
     * The flags byte is the CODEC's dialect byte, not a transport bitfield:
     * bit 0 is KDP_FLAG_EXTENSIONS (src/kdp_protocol_table.inc), and the pin
     * selects both the opcode walk and the CRC start from it
     * (KDP_CRC_OFFSET(flags)). It is never a completeness bit - which chunk is
     * last is stated by chunk_index + 1 == chunk_count, and the header defines
     * no FINAL flag at all. No other bit may be set: CHECKPOINT/RESYNC are a
     * FONT_FACE op in the payload, inside this frame's CRC. */
    out[0] = (uint8_t)KDP_VERSION;
    out[1] = transport->frame_seq;
    out[2] = transport->chunk_index;
    out[3] = transport->chunk_count;
    out[4] = transport->flags;
    out[5] = 0U;
    memcpy(&out[KDP_CHUNK_HEADER_SIZE], &transport->frame[transport->offset], payload);

    transport->offset += payload;
    transport->chunks_emitted++;
    if (transport->chunk_index < 0xFFU) {
        transport->chunk_index++;
    }

    if (final_chunk) {
        transport->active = false;
        transport->frame = NULL;
        transport->frames_completed++;
    }

    *out_length = (size_t)KDP_CHUNK_HEADER_SIZE + payload;
    return true;
}

bool kdp_transport_busy(const kdp_transport_t *transport) {
    return (transport != NULL) && transport->active;
}

void kdp_transport_abort(kdp_transport_t *transport) {
    if (transport == NULL || !transport->active) {
        return;
    }
    transport->active = false;
    transport->frame = NULL;
    transport->frames_dropped++;
}
