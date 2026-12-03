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
 * One slot of the checkpoint history ring: the full display-list payload of a
 * completed frame, INCLUDING its trailing END_FRAME op. A checkpoint replay
 * (docs/KDP.md §3.1, pinned by tests/fixtures/kdp_v4) concatenates the last
 * N completed frames' full payloads byte-preserving, then appends the current
 * frame's ops without its END_FRAME, then one final END_FRAME whose CRC covers
 * the whole replayed prefix. The intermediate END_FRAME ops are historical
 * bytes with their own CRCs; only the final one terminates the frame.
 */
typedef struct {
    uint8_t bytes[KDP_STREAM_ARENA_BYTES];
    uint16_t length;
    bool valid;
} kdp_stream_history_slot_t;

/*
 * The stream is shared between display_task (kdp_stream_begin_frame /
 * kdp_stream_end_frame, plus the encoder calls between them) and ble_task
 * (kdp_stream_next_chunk from the GATT notify path, and kdp_stream_set_mtu on
 * connection events).  Every transition that touches shared state - the
 * transport's frame/offset/chunk_index/active/frame_seq fields, the arena
 * in_flight flags, the checkpoint buffer and history ring, g_stream.recording,
 * the checkpoint scheduling flags, and the overflow counter - runs under
 * g_stream.lock.  The encoder buffer itself needs no lock: while recording is
 * true only the producer writes arena bytes, and the transport never references
 * a recording arena (submit happens in the same locked end_frame that flips
 * recording off).
 *
 * The checkpoint assembly buffer (g_stream.checkpoint_bytes) is owned by the
 * transport once submitted - the transport reads it without copying until the
 * frame drains - so it is guarded by the same in_flight discipline as the live
 * arenas: it is only overwritten when the previous checkpoint has fully sent
 * or has been superseded by a newer submit.
 *
 * Lock cost note: the per-frame critical section stays tiny (field updates plus
 * one history-record memcpy of at most KDP_STREAM_ARENA_BYTES). The checkpoint
 * path additionally concatenates up to KDP_CHECKPOINT_DEPTH * KDP_STREAM_ARENA_BYTES
 * under the lock, but only once per checkpoint interval, so the average disable
 * window is negligible.
 */
static struct {
    kdp_lock_t lock;
    kdp_stream_arena_t arenas[KDP_STREAM_ARENA_COUNT];
    kdp_encoder_t encoder;
    kdp_transport_t transport;
    kdp_stream_history_slot_t history[KDP_CHECKPOINT_DEPTH];
    uint8_t history_next;
    uint8_t history_count;
    uint8_t checkpoint_bytes[KDP_CHECKPOINT_MAX_BYTES];
    /* The recovery signal of the frame the transport currently holds, read
     * from its FONT_FACE op rather than from the header. Non-zero only while a
     * checkpoint is in flight; bit 3 = checkpoint, bit 4 = resync answer. */
    uint8_t in_flight_sync_flags;
    unsigned int recording_arena;
    unsigned int sending_arena;
    bool recording;
    bool checkpoint_pending;
    bool resync_pending;
    uint32_t frames_since_checkpoint;
    uint32_t frames_overflowed;
    uint32_t frames_dropped_for_checkpoint;
    /* Drain watchdog — see KDP_STREAM_DRAIN_STALL_FRAMES. */
    uint32_t drain_last_chunks;
    uint32_t drain_idle_frames;
    uint32_t frames_abandoned_undrained;
    bool drain_stalled;
} g_stream;

/*
 * How many consecutive rendered frames the transport may make ZERO progress
 * before the frame it is holding is abandoned.
 *
 * The rule "a live frame must never supersede an in-flight checkpoint" is
 * right while the checkpoint is being sent, and a trap when nothing is sending
 * it. Nothing pumps kdp_stream_next_chunk() except the GATT notify callback, so
 * with no subscriber the connect checkpoint stays in flight forever and every
 * frame the device draws is dropped in its favour — permanently. Measured on
 * the device: `complete 0` with `cp-drop` climbing by exactly 30 per second,
 * from four seconds after boot, unbounded.
 *
 * The real damage is not the dropped pixels — nobody is watching — but that
 * history_record() only runs for frames that are actually submitted. A stream
 * jammed this way stops recording history, so the checkpoint a client
 * eventually receives replays state frozen at the moment of the jam rather than
 * anything recent.
 *
 * 30 frames is one second at 30 fps. A subscribed link cannot be that idle:
 * the notify timer fires every AP510_KDP_NOTIFY_PERIOD_MS and takes a chunk on
 * every expiry, and ns_ble_send_value() has no back-pressure to stall it, so
 * chunks_emitted advancing is equivalent to "someone is listening". A full
 * second of nothing means nobody is.
 */
#define KDP_STREAM_DRAIN_STALL_FRAMES 30U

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

/* Mark whichever buffer the transport has finished with as reusable.  Callers
 * must hold g_stream.lock: this reads transport->active and clears the same
 * in_flight flags that begin_frame selects from, plus the checkpoint buffer
 * that a fully-drained checkpoint frame releases. */
static void release_finished_arena(void) {
    if (!kdp_transport_busy(&g_stream.transport)) {
        for (unsigned int i = 0U; i < KDP_STREAM_ARENA_COUNT; ++i) {
            g_stream.arenas[i].in_flight = false;
        }
        g_stream.in_flight_sync_flags = 0U;
    }
}

/*
 * Record a completed frame's FULL payload (including its END_FRAME) into the
 * history ring, evicting the oldest slot when full. Callers must hold
 * g_stream.lock and pass a pointer into a live arena that is not in flight
 * yet.
 */
static void history_record(const uint8_t *payload, size_t length) {
    kdp_stream_history_slot_t *slot;

    if (length > KDP_STREAM_ARENA_BYTES) {
        length = KDP_STREAM_ARENA_BYTES;
    }
    slot = &g_stream.history[g_stream.history_next];
    if (length != 0U) {
        memcpy(slot->bytes, payload, length);
    }
    slot->length = (uint16_t)length;
    slot->valid = (length != 0U);
    g_stream.history_next = (uint8_t)((g_stream.history_next + 1U) % KDP_CHECKPOINT_DEPTH);
    if (g_stream.history_count < KDP_CHECKPOINT_DEPTH) {
        g_stream.history_count++;
    }
}

/*
 * Assemble a checkpoint frame payload into g_stream.checkpoint_bytes:
 *
 *   [FONTFACE signal op] [replayed history frames, oldest first]
 *   [current ops, no END_FRAME] [one END_FRAME + crc16]
 *
 * The signal is the FIRST op so a receiver can recognise an absolute-recovery
 * frame from chunk 0 while the rest is still in flight. It is a normal op in
 * the payload, before END_FRAME and inside the CRC - never a header bit. Its
 * layout comes from the generated table, not hand-typed offsets. Returns the
 * payload length, or 0 if even the signal and trailer do not fit. Callers hold
 * g_stream.lock and must not call while a previous checkpoint is in flight.
 */
static size_t checkpoint_assemble(const uint8_t *current_ops, size_t current_ops_length,
                                  uint8_t sync_flags) {
    const size_t signal_length = 1U + (size_t)KDP_OP_FONT_FACE_PAYLOAD;
    const size_t trailer_length = 3U; /* END_FRAME opcode + u16 crc16 */
    size_t budget = KDP_CHECKPOINT_MAX_BYTES;
    size_t out = 0U;
    unsigned int oldest;
    unsigned int i;

    if (budget < signal_length + trailer_length + current_ops_length) {
        return 0U;
    }
    budget -= signal_length + trailer_length + current_ops_length;

    {
        uint8_t *signal = &g_stream.checkpoint_bytes[out];

        memset(signal, 0, signal_length);
        signal[0] = (uint8_t)KDP_OP_FONT_FACE;
        signal[1U + (size_t)KDP_OP_FONT_FACE_FONT_OFF] = (uint8_t)KDP_SYNC_FONT_ID;
        signal[1U + (size_t)KDP_OP_FONT_FACE_FLAGS_OFF] = sync_flags;
        signal[1U + (size_t)KDP_OP_FONT_FACE_FALLBACK_OFF] = (uint8_t)KDP_FONT_FALLBACK_SYSTEM;
        out += signal_length;
    }

    oldest = (unsigned int)(((unsigned int)g_stream.history_next + KDP_CHECKPOINT_DEPTH -
                             (unsigned int)g_stream.history_count) %
                            KDP_CHECKPOINT_DEPTH);
    for (i = 0U; i < (unsigned int)g_stream.history_count; ++i) {
        const kdp_stream_history_slot_t *slot =
            &g_stream.history[(oldest + i) % KDP_CHECKPOINT_DEPTH];

        if (slot->valid && slot->length != 0U && slot->length <= budget - (out - signal_length)) {
            memcpy(&g_stream.checkpoint_bytes[out], slot->bytes, slot->length);
            out += slot->length;
        }
    }
    if (current_ops != NULL && current_ops_length != 0U) {
        memcpy(&g_stream.checkpoint_bytes[out], current_ops, current_ops_length);
        out += current_ops_length;
    }
    {
        uint16_t crc = kdp_crc16(g_stream.checkpoint_bytes, out);

        g_stream.checkpoint_bytes[out++] = (uint8_t)KDP_OP_END_FRAME;
        g_stream.checkpoint_bytes[out++] = (uint8_t)(crc & 0xFFU);
        g_stream.checkpoint_bytes[out++] = (uint8_t)(crc >> 8U);
    }
    return out;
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
     * arena too or it would be leaked until the next successful send.
     *
     * Carry frame_seq across the re-init. kdp_transport_init() memsets the
     * whole transport, which would restart the sequence at 0 — but this
     * function runs on BOTH connection events (ble_peripheral.c calls it on
     * CONNECTED with the 23-byte floor and again on MTU_UPDATED with the
     * negotiated value), so a reset here makes the device's sequence jump
     * BACKWARDS underneath a client that is already mid-stream. The client's
     * stale gate then rejects every frame until the device climbs back past
     * where it was — a visibly frozen mirror for up to ~127 frames. An MTU
     * change resizes chunks; it does not start a new stream, so the sequence
     * has no reason to restart. (A genuinely new client re-inits its own
     * decoder and accepts whatever seq arrives first.) */
    const uint8_t carried_seq = g_stream.transport.frame_seq;
    kdp_transport_init(&g_stream.transport, payload_capacity_for(att_mtu));
    g_stream.transport.frame_seq = carried_seq;
    for (unsigned int i = 0U; i < KDP_STREAM_ARENA_COUNT; ++i) {
        g_stream.arenas[i].in_flight = false;
    }
    g_stream.in_flight_sync_flags = 0U;
    g_stream.recording = false;
    /* A (re)connect means a fresh client: answer with a checkpoint on the next
     * frame, before any live frames, and drop any stale resync request. */
    g_stream.resync_pending = false;
    g_stream.checkpoint_pending = true;
    g_stream.frames_since_checkpoint = 0U;
    /* kdp_transport_init() zeroed chunks_emitted, so the drain watchdog's
     * baseline has to follow it or the first frame after a reconnect reads as
     * a full second of progress that never happened. */
    g_stream.drain_last_chunks = g_stream.transport.chunks_emitted;
    g_stream.drain_idle_frames = 0U;
    g_stream.drain_stalled = false;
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

/* Mark an arena as the one the transport is reading. Callers must hold
 * g_stream.lock. Also releases the checkpoint buffer: the transport references
 * exactly one buffer after any submit - the newest one. */
static void mark_arena_in_flight(unsigned int arena) {
    for (unsigned int i = 0U; i < KDP_STREAM_ARENA_COUNT; ++i) {
        g_stream.arenas[i].in_flight = false;
    }
    g_stream.arenas[arena].in_flight = true;
    g_stream.sending_arena = arena;
    /* A live arena is now the transport's buffer: any checkpoint it may have
     * held was superseded by this submit. */
    g_stream.in_flight_sync_flags = 0U;
}

bool kdp_stream_end_frame(void) {
    bool submitted = false;

    kdp_lock_acquire(&g_stream.lock);

    if (g_stream.recording) {
        g_stream.recording = false;

        /* Appends END_FRAME + the frame's crc16. */
        (void)kdp_encode_end_frame(&g_stream.encoder);

        if (!kdp_encoder_ok(&g_stream.encoder)) {
            /* Too complex for the arena. Drop it whole - a truncated display
             * list would decode into garbage on the client. */
            g_stream.frames_overflowed++;
        } else {
            const size_t encoded_length = kdp_encoder_length(&g_stream.encoder);
            /*
             * The encoder's own six-byte header is the frame header, and the
             * transport writes that same header per chunk with the real
             * chunk_index/chunk_count/flags. So the stream carries OPS ONLY from
             * here on: skipping the encoded header is what keeps the wire at one
             * six-byte header (KDP.md section 3.1) instead of two, and it is
             * what makes the recorded history a replayable ops prefix.
             */
            const size_t full_length = (encoded_length > (size_t)KDP_FRAME_HEADER_SIZE)
                                           ? (encoded_length - (size_t)KDP_FRAME_HEADER_SIZE)
                                           : 0U;
            const size_t core_length =
                (full_length >= 3U) ? (full_length - 3U) : 0U; /* frame ops, no END_FRAME */
            const uint8_t *payload =
                g_stream.arenas[g_stream.recording_arena].bytes + KDP_FRAME_HEADER_SIZE;
            /* Capture before submit mutates the transport: submitting now may
             * supersede (drop) the in-flight frame. If that frame was a
             * checkpoint that never drained, schedule a retry so the client
             * still gets its recovery frame. */
            const bool supersedes_checkpoint =
                kdp_transport_busy(&g_stream.transport) &&
                ((g_stream.in_flight_sync_flags & KDP_FONT_FLAG_CHECKPOINT) != 0U);
            const uint8_t superseded_sync_flags = g_stream.in_flight_sync_flags;
            uint8_t sync_flags = 0U;

            /*
             * Drain watchdog. chunks_emitted is monotonic and only advances
             * when something actually takes a chunk, so it answers the one
             * question the drop-stale rules cannot ask for themselves: is
             * anybody reading this stream at all?
             */
            if (kdp_transport_busy(&g_stream.transport)) {
                if (g_stream.transport.chunks_emitted != g_stream.drain_last_chunks) {
                    g_stream.drain_last_chunks = g_stream.transport.chunks_emitted;
                    g_stream.drain_idle_frames = 0U;
                    if (g_stream.drain_stalled) {
                        /* Someone started draining. They joined mid-stream and
                         * have no absolute state, so owe them a checkpoint. */
                        g_stream.drain_stalled = false;
                        g_stream.checkpoint_pending = true;
                    }
                } else if (g_stream.drain_idle_frames < UINT32_MAX) {
                    g_stream.drain_idle_frames++;
                }
            } else {
                g_stream.drain_last_chunks = g_stream.transport.chunks_emitted;
                g_stream.drain_idle_frames = 0U;
                g_stream.drain_stalled = false;
            }
            if (g_stream.drain_idle_frames >= KDP_STREAM_DRAIN_STALL_FRAMES) {
                g_stream.drain_stalled = true;
            }

            /*
             * A periodic checkpoint into a stream nobody is draining is pure
             * waste: it cannot be delivered, and it costs every live frame
             * behind it. An explicitly requested one (connect, resync) still
             * goes through — those exist precisely because a client is
             * arriving — and the stall path below stops it jamming the stream.
             */
            const bool checkpoint_due =
                g_stream.resync_pending || g_stream.checkpoint_pending ||
                ((g_stream.frames_since_checkpoint >= KDP_CHECKPOINT_INTERVAL) &&
                 !g_stream.drain_stalled);

            /* If the transport has finished draining the checkpoint (it is no
             * longer busy, but we never submitted a live frame over it), clear
             * the in-flight marker so future checkpoints can be scheduled. */
            if (g_stream.in_flight_sync_flags != 0U && !kdp_transport_busy(&g_stream.transport)) {
                g_stream.in_flight_sync_flags = 0U;
            }

            /* History records every well-formed LIVE frame, connected or not,
             * so a late join or resync replays meaningful recent state.
             * Checkpoint frames themselves are deliberately NOT recorded: a
             * checkpoint already contains a replay prefix, so recording it
             * would make every checkpoint replay older checkpoints and the
             * payload would grow without bound. */
            if (checkpoint_due && g_stream.in_flight_sync_flags == 0U) {
                sync_flags = (uint8_t)KDP_FONT_FLAG_CHECKPOINT;
                if (g_stream.resync_pending) {
                    sync_flags |= (uint8_t)KDP_FONT_FLAG_RESYNC;
                }
                const size_t checkpoint_length =
                    checkpoint_assemble(payload, core_length, sync_flags);
                /* 0 is the dialect: the signal is in the payload, so the pin
                 * sees a legal flag-clear frame whose CRC covers the op. */
                submitted = kdp_transport_submit(&g_stream.transport, g_stream.checkpoint_bytes,
                                                 checkpoint_length, 0U);
                if (!submitted) {
                    /* The assembled checkpoint cannot be represented on this
                     * link (pathological: more than KDP_MAX_CHUNKS_PER_FRAME
                     * chunks at a tiny MTU). Ship the live frame instead so the
                     * client still gets this frame. */
                    submitted = kdp_transport_submit(&g_stream.transport, payload, full_length, 0U);
                    if (submitted) {
                        g_stream.in_flight_sync_flags = 0U;
                        mark_arena_in_flight(g_stream.recording_arena);
                        history_record(payload, full_length);
                    }
                } else {
                    /* The transport now references the checkpoint buffer, not
                     * any arena. */
                    for (unsigned int i = 0U; i < KDP_STREAM_ARENA_COUNT; ++i) {
                        g_stream.arenas[i].in_flight = false;
                    }
                    g_stream.in_flight_sync_flags = sync_flags;
                }
                g_stream.resync_pending = false;
                g_stream.checkpoint_pending = false;
                g_stream.frames_since_checkpoint = 0U;
            } else {
                /* Either no checkpoint is due, or one is due but the previous
                 * checkpoint is still draining: ship the live frame. */
                const bool in_flight_is_checkpoint =
                    kdp_transport_busy(&g_stream.transport) &&
                    ((g_stream.in_flight_sync_flags & KDP_FONT_FLAG_CHECKPOINT) != 0U);
                if (in_flight_is_checkpoint && !g_stream.drain_stalled) {
                    /* A live frame must NEVER supersede an in-flight
                     * checkpoint. A checkpoint is up to ~9 KiB (~40 chunks at
                     * a 247-byte MTU), so it takes many connection events to
                     * drain - at 30 fps a live frame arrives every 33 ms and
                     * would supersede it before it completes, so the client
                     * would never sync (presented 0, resync loop). Drop this
                     * live frame instead and let the checkpoint finish; the
                     * client needs the recovery frame more than one frame of
                     * pixels. */
                    g_stream.frames_dropped_for_checkpoint++;
                    /* The checkpoint is still draining: do NOT let the retry
                     * block below re-arm it. It is already in flight; a re-arm
                     * would only queue a duplicate the moment it drains. */
                    g_stream.checkpoint_pending = false;
                    g_stream.resync_pending = false;
                } else {
                    if (in_flight_is_checkpoint) {
                        /*
                         * Abandoning an undrained checkpoint. Nothing has taken
                         * a chunk for a full second, so it is not "in flight"
                         * in any useful sense — it is a blockage. The submit
                         * below discards it (drop-stale), which must be
                         * reflected here or in_flight_sync_flags would stay
                         * set against a transport that no longer holds a
                         * checkpoint, and every future checkpoint would be
                         * suppressed by the guard above. Deliberately NOT
                         * re-armed: re-arming would
                         * queue another checkpoint that stalls identically,
                         * one per frame, forever. The re-arm happens when
                         * drain resumes instead, where a client actually
                         * exists to receive it.
                         */
                        g_stream.in_flight_sync_flags = 0U;
                        g_stream.frames_abandoned_undrained++;
                    }
                    submitted = kdp_transport_submit(&g_stream.transport, payload, full_length, 0U);
                    if (submitted) {
                        g_stream.in_flight_sync_flags = 0U;
                        mark_arena_in_flight(g_stream.recording_arena);
                        history_record(payload, full_length);
                    }
                    if (!checkpoint_due) {
                        g_stream.frames_since_checkpoint++;
                    }
                }
            }

            /* If this submit dropped an undelivered checkpoint, retry it on the
             * next frame instead of waiting a full checkpoint interval.
             * Only re-arm when the checkpoint was ACTUALLY superseded by a
             * live submit: the skip path above (live frame dropped while a
             * checkpoint drains) leaves the checkpoint alive, so re-arming it
             * here would queue an immediate duplicate the moment it drains and
             * starve live frames forever (cp-drop climbing at ~25/30 frames). */
            /* ...and not when the checkpoint was abandoned for not draining.
             * There the retry is the bug: the replacement would stall the same
             * way, once per frame, forever. That case re-arms when drain
             * resumes, which is the moment a client exists to receive it. */
            if (supersedes_checkpoint && submitted && !g_stream.drain_stalled) {
                if ((superseded_sync_flags & KDP_FONT_FLAG_RESYNC) != 0U) {
                    g_stream.resync_pending = true;
                } else {
                    g_stream.checkpoint_pending = true;
                }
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

uint32_t kdp_stream_frames_dropped_for_checkpoint(void) {
    uint32_t dropped;

    kdp_lock_acquire(&g_stream.lock);
    dropped = g_stream.frames_dropped_for_checkpoint;
    kdp_lock_release(&g_stream.lock);
    return dropped;
}

uint32_t kdp_stream_frames_abandoned_undrained(void) {
    uint32_t abandoned;

    kdp_lock_acquire(&g_stream.lock);
    abandoned = g_stream.frames_abandoned_undrained;
    kdp_lock_release(&g_stream.lock);
    return abandoned;
}

void kdp_stream_request_checkpoint(void) {
    kdp_lock_acquire(&g_stream.lock);
    g_stream.checkpoint_pending = true;
    kdp_lock_release(&g_stream.lock);
}

void kdp_stream_request_resync(void) {
    kdp_lock_acquire(&g_stream.lock);
    g_stream.resync_pending = true;
    kdp_lock_release(&g_stream.lock);
}
