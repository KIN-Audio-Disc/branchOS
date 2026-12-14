/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP stream: the device-side tap that turns rendering into a wire stream.
 *
 * Owns two frame arenas, one transport, and the checkpoint machinery. A sketch
 * draws exactly as it always has; display_service records each primitive here
 * as well as rasterising it, so the local panel and the wireless mirror are
 * driven by the same draw calls and cannot drift apart.
 *
 * The two arenas exist to satisfy kdp_transport's no-copy contract: frame N can
 * still be going out over the radio while frame N+1 is being encoded. Without
 * the second arena the encoder would overwrite bytes the transport had not read
 * yet.
 *
 * v2 recovery (KDP.md §3.1/§3.6): every completed frame is recorded into a
 * ring of the last KDP_CHECKPOINT_DEPTH frames. The scheduler emits a
 * CHECKPOINT frame - the last N completed frames' full payloads (each with its
 * own END_FRAME) plus the frame being closed, under one frame_seq - every
 * KDP_CHECKPOINT_INTERVAL frames, immediately after a connect
 * (kdp_stream_set_mtu), and in answer to a client RESYNC_REQUEST
 * (kdp_stream_request_resync, feeding CHECKPOINT|RESYNC). The signal is the
 * first op of the checkpoint payload - a FONT_FACE op with sync flag bits -
 * never a header bit: the pin refuses any header flag except the dialect bit.
 * A checkpoint is a replay of recent frames, never a state dump: clients
 * retain resources and re-render the replayed ops. Each frame payload carries
 * a CRC-16 in its trailing END_FRAME so a client can detect corruption and ask
 * for a resync.
 *
 * SRAM note: besides the two live arenas (2 * KDP_STREAM_ARENA_BYTES), this
 * holds KDP_CHECKPOINT_DEPTH * KDP_STREAM_ARENA_BYTES of history plus
 * KDP_CHECKPOINT_MAX_BYTES of checkpoint assembly (~18 KiB at the defaults on a
 * 1210 KiB-BSS part). That is the honest cost of a depth-8 no-state-dump
 * recovery; trim KDP_CHECKPOINT_DEPTH if SRAM tightens.
 *
 * The stream is shared by two tasks on the firmware: display_task encodes
 * (kdp_stream_begin_frame / kdp_stream_end_frame, plus the encoder calls in
 * between) and ble_task drains (kdp_stream_next_chunk from the GATT notify
 * path, and kdp_stream_set_mtu on connection events).  Every shared-state
 * transition is serialised by the stream lock (src/kdp_lock.c - a bare-metal
 * PRIMASK critical section on target, a pthread mutex in host tests).  The arena
 * double-buffer protects the payload bytes; the lock protects the transport
 * fields and the in_flight flags.  Lock granularity is per operation: the
 * encoder writes between begin_frame and end_frame are never locked.
 */
#ifndef AP510_KDP_STREAM_H
#define AP510_KDP_STREAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kdp_encoder.h"
#include "kdp_transport.h"

/*
 * Per-frame arena size.
 *
 * A representative KIN frame is a clear, a handful of arcs and two text runs -
 * comfortably under 300 bytes. 1 KiB leaves generous headroom for a busy sketch
 * while keeping both arenas at 2 KiB total, which matters on a part where SRAM
 * is contended with the framebuffer and the BLE stack. A frame that exceeds it
 * trips the encoder's sticky overflow and is dropped whole, which is why
 * kdp_stream_frames_overflowed() is worth watching when authoring a sketch.
 */
#ifndef KDP_STREAM_ARENA_BYTES
#define KDP_STREAM_ARENA_BYTES 1024U
#endif

/*
 * Checkpoint assembly buffer.
 *
 * A checkpoint frame concatenates the last up-to-KDP_CHECKPOINT_DEPTH recorded
 * frames (each at most KDP_STREAM_ARENA_BYTES, recorded without their trailing
 * END_FRAME) and appends one END_FRAME + crc16. Sized for the worst case with
 * one arena of headroom. The transport references this buffer without copying
 * until the checkpoint frame has fully drained.
 */
#ifndef KDP_CHECKPOINT_MAX_BYTES
#define KDP_CHECKPOINT_MAX_BYTES ((KDP_CHECKPOINT_DEPTH + 1U) * KDP_STREAM_ARENA_BYTES)
#endif

/*
 * Prepare the stream. `att_mtu` is the negotiated ATT MTU; the usable KDP
 * payload per notification is derived from it. Safe to call again on
 * re-connection, which resets counters and drops anything in flight.
 */
void kdp_stream_init(uint16_t att_mtu);

/*
 * Re-derive chunk size after an MTU exchange. Drops any frame in flight and
 * schedules a CHECKPOINT on the next completed frame - kdp_stream_set_mtu is
 * how the BLE layer signals a (re)connect, and the recovery contract wants one
 * checkpoint immediately on connect, before live frames.
 */
void kdp_stream_set_mtu(uint16_t att_mtu);

/*
 * Start recording a frame. Selects the arena not currently being transmitted
 * and emits the opening CLEAR. Returns false if both arenas are busy, in which
 * case the caller should still render locally and simply not mirror this frame.
 */
bool kdp_stream_begin_frame(uint16_t clear_colour);

/* True between a successful begin_frame and the matching end_frame. */
bool kdp_stream_recording(void);

/*
 * The encoder for the frame being recorded, or NULL when not recording.
 * Callers use the kdp_encode_* family directly on it, so the stream does not
 * have to mirror every primitive in its own API.
 */
kdp_encoder_t *kdp_stream_encoder(void);

/*
 * Close the display list and hand it to the transport.
 *
 * Appends END_FRAME + CRC-16, records the frame into the checkpoint history,
 * and - if a checkpoint is due (every KDP_CHECKPOINT_INTERVAL frames, after a
 * connect, or after kdp_stream_request_resync) - submits a CHECKPOINT frame
 * that replays the recent history instead of a bare live frame.
 *
 * Returns false when the frame overflowed its arena or the transport refused
 * it; either way the frame is discarded rather than partially sent. This is the
 * single point where a too-complex frame is turned into a dropped frame.
 */
bool kdp_stream_end_frame(void);

/*
 * Schedule a plain CHECKPOINT on the next completed frame. Used on (re)connect
 * by kdp_stream_set_mtu; exposed for callers that want to force one.
 */
void kdp_stream_request_checkpoint(void);

/*
 * Schedule a CHECKPOINT|RESYNC on the next completed frame - the answer to a
 * client RESYNC_REQUEST (KDP.md §3.6). Call from the uplink path when the
 * decoder reports a RESYNC_REQUEST control write.
 */
void kdp_stream_request_resync(void);

/*
 * Pull the next chunk for transmission, typically from the BLE send path.
 *
 * Serialised against begin_frame/end_frame by the stream lock, so the chunk
 * header (version, frame_seq, chunk_index, chunk_count, dialect-only flags)
 * and the payload are always read from one consistent frame and the arena it
 * references is never re-encoded mid-chunk. Safe to call from any task
 * context; see src/kdp_lock.c.
 */
bool kdp_stream_next_chunk(uint8_t *out, size_t capacity, size_t *length);

/* True while chunks remain to be sent. */
bool kdp_stream_pending(void);

/* Read-only view of transport counters for status reporting. */
const kdp_transport_t *kdp_stream_transport(void);

/* Frames abandoned because they did not fit their arena. */
uint32_t kdp_stream_frames_overflowed(void);

/* Live frames dropped rather than superseding an in-flight checkpoint. A
 * non-zero, growing value is expected while a checkpoint drains (a checkpoint
 * can take many connection events); it proves the recovery frame is being
 * given priority over new pixels. */
uint32_t kdp_stream_frames_dropped_for_checkpoint(void);

/*
 * Frames the transport was holding that nobody drained, and which were
 * therefore abandoned to unblock the stream. Expected to climb slowly whenever
 * the device runs with no subscriber; climbing while a client is connected and
 * streaming means chunks are not reaching the notify path.
 */
uint32_t kdp_stream_frames_abandoned_undrained(void);

#endif
