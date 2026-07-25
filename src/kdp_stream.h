/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP stream: the device-side tap that turns rendering into a wire stream.
 *
 * Owns two frame arenas and one transport. A sketch draws exactly as it always
 * has; display_service records each primitive here as well as rasterising it,
 * so the local panel and the wireless mirror are driven by the same draw calls
 * and cannot drift apart.
 *
 * The two arenas exist to satisfy kdp_transport's no-copy contract: frame N can
 * still be going out over the radio while frame N+1 is being encoded. Without
 * the second arena the encoder would overwrite bytes the transport had not read
 * yet.
 *
 * Everything here is single-threaded by design and expects to be driven from
 * the render loop. The only cross-context call is kdp_stream_next_chunk(),
 * which the BLE send path calls; see the note on that function.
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
 * Prepare the stream. `att_mtu` is the negotiated ATT MTU; the usable KDP
 * payload per notification is derived from it. Safe to call again on
 * re-connection, which resets counters and drops anything in flight.
 */
void kdp_stream_init(uint16_t att_mtu);

/* Re-derive chunk size after an MTU exchange. Drops any frame in flight. */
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
 * Returns false when the frame overflowed its arena or the transport refused
 * it; either way the frame is discarded rather than partially sent. This is the
 * single point where a too-complex frame is turned into a dropped frame.
 */
bool kdp_stream_end_frame(void);

/*
 * Pull the next chunk for transmission, typically from the BLE send path.
 *
 * The transport is not internally locked. On this firmware the render loop and
 * the BLE send both run from the main cooperative loop, so no locking is
 * needed; if that ever changes, this is the call to serialise against
 * kdp_stream_end_frame().
 */
bool kdp_stream_next_chunk(uint8_t *out, size_t capacity, size_t *length);

/* True while chunks remain to be sent. */
bool kdp_stream_pending(void);

/* Read-only view of transport counters for status reporting. */
const kdp_transport_t *kdp_stream_transport(void);

/* Frames abandoned because they did not fit their arena. */
uint32_t kdp_stream_frames_overflowed(void);

#endif
