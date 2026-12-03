/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP v2 frame transport: chunking, drop-stale, and checkpoint flags.
 *
 * Splits a completed display list into MTU-sized chunks and hands them out one
 * at a time, so the caller can pace them against whatever the link will accept
 * (a GATT notification queue, a socket, a test harness).
 *
 * The chunk header is six bytes (KDP_V2.md §3.1): version, frame_seq,
 * chunk_index, chunk_count, flags, reserved. The flags byte carries the codec
 * DIALECT (bit 0, KDP_FLAG_EXTENSIONS), never FINAL: a frame is complete when
 * chunk_index + 1 == chunk_count. CHECKPOINT / RESYNC ride bits 1-2 on every
 * chunk of a checkpoint frame (the stream decides which frames are checkpoints);
 * they are this template's scheduling, not pin flags (decision D3).
 *
 * Why drop-stale
 * --------------
 * The failure mode that ruins a wireless mirror is queueing. If the renderer
 * outruns the link and frames accumulate, every frame still arrives - each one
 * later than the last - and the display drifts steadily further behind reality
 * until it is useless. Latency grows without bound while throughput looks fine.
 *
 * So this transport holds at most one frame. Submitting a new frame while one
 * is still going out discards the in-flight frame outright and starts the new
 * one. The link then always carries the freshest state the device has, and
 * end-to-end latency is bounded by a single frame time regardless of how far
 * the renderer outruns the radio. Dropping frame 41 to show frame 42 on time is
 * invisible at 30 fps; showing frame 41 late is not.
 *
 * Partial frames are never emitted after a drop: the client keys reassembly on
 * frame_seq, so the abandoned chunks are discarded rather than blended into the
 * next frame.
 *
 * Buffer ownership
 * ----------------
 * The transport does not copy. `frame` must stay valid and unmodified until
 * either the frame completes or a later submit drops it, so callers rendering
 * continuously should double-buffer: encode into arena B while arena A is in
 * flight, then submit B. kdp_transport_busy() reports whether the previously
 * submitted buffer is still being read.
 */
#ifndef AP510_KDP_TRANSPORT_H
#define AP510_KDP_TRANSPORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kdp_protocol.h"

typedef struct {
    const uint8_t *frame;
    size_t frame_length;
    size_t offset;
    uint16_t payload_capacity;
    uint8_t frame_seq;
    uint8_t chunk_index;
    uint8_t chunk_count;
    /* The frame header's flags byte (the codec dialect plus this template's
     * scheduling bits). Live frames pass 0; checkpoints pass CHECKPOINT /
     * RESYNC pending D3. It is not a FINAL set. */
    uint8_t flags;
    bool active;

    /* Observability. These are the numbers worth putting on a status
     * characteristic: a rising drop count is the signal that the renderer is
     * outrunning the link. */
    uint32_t frames_submitted;
    uint32_t frames_completed;
    uint32_t frames_dropped;
    uint32_t frames_rejected;
    /*
     * Monotonic count of chunks handed out, and the only reliable "is anyone
     * draining this?" signal available to the stream. chunk_index cannot serve
     * that purpose: it restarts at 0 on every frame, so a stream that submits
     * a frame per tick and never sends a chunk shows the same chunk_index
     * forever as one that is draining perfectly.
     */
    uint32_t chunks_emitted;
} kdp_transport_t;

/*
 * `payload_capacity` is the KDP bytes carried per chunk, i.e. the negotiated
 * ATT MTU minus ATT overhead minus KDP_CHUNK_HEADER_SIZE. Values below 1 are
 * clamped to 1 so the transport always makes progress; call this again on an
 * MTU change, which resets any frame in flight.
 */
void kdp_transport_init(kdp_transport_t *transport, uint16_t payload_capacity);

/*
 * Offer a completed display list.
 *
 * `flags` is the frame header's flags byte, written verbatim into every chunk:
 * normally 0 for a live frame, or KDP_CHUNK_FLAG_CHECKPOINT (optionally OR'd
 * with KDP_CHUNK_FLAG_RESYNC) for a checkpoint frame. Bit 0 is the codec
 * DIALECT; there is no FINAL bit, and completeness is chunk_index + 1 ==
 * chunk_count.
 *
 * Returns true if the frame was accepted. A frame is rejected when it is empty
 * or would need more than KDP_MAX_CHUNKS_PER_FRAME chunks; rejection leaves any
 * in-flight frame untouched, so an oversized frame cannot disturb a good one.
 *
 * Accepting while busy drops the in-flight frame - see the note above.
 */
bool kdp_transport_submit(kdp_transport_t *transport, const uint8_t *frame, size_t length,
                          uint8_t flags);

/*
 * Write the next chunk (header + payload) into `out`.
 *
 * Returns false when there is nothing to send or `out` is too small. On success
 * `*out_length` receives the bytes written, always at least
 * KDP_CHUNK_HEADER_SIZE. The frame is complete once the chunk with
 * chunk_index + 1 == chunk_count has been returned, after which the transport
 * goes idle.
 */
bool kdp_transport_next_chunk(kdp_transport_t *transport, uint8_t *out, size_t out_capacity,
                              size_t *out_length);

/* True while a submitted frame still has chunks to hand out. */
bool kdp_transport_busy(const kdp_transport_t *transport);

/* Abandon the frame in flight, counting it as dropped. */
void kdp_transport_abort(kdp_transport_t *transport);

/* Chunks a frame of `length` bytes needs; 0 when it cannot be represented. */
uint16_t kdp_transport_chunks_required(const kdp_transport_t *transport, size_t length);

#endif
