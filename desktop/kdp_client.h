/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP mirror client runtime (desktop/kdp_client.h).
 *
 * The stateful-but-recoverable half of the desktop KDP client
 * (docs/KDP.md): transport reassembly over the 6-byte chunk header,
 * checkpoint/resync recovery, retained objects (resources, glyph atlases),
 * the clip/style/transform state, the Gyrfalcon-mapped software rasteriser
 * that turns decoded commands into pixels, and the uplink encoder
 * (encoder state + button events + resync control).
 *
 * Freestanding C11, no raylib, no heap: every byte of state lives in
 * kdp_client_t, intended as a single static allocation (the Mirror tab
 * and the headless replay tool both use it). Rendering is the same
 * fixed-point pipeline the firmware's Gyrfalcon software rasteriser is
 * specified against (docs/GYRFALCON.md §4), so pixels are identical on
 * device, desktop and replay tool; the round mask is the compositor's
 * concern and is NOT applied here (see desktop/kin_mirror.c).
 *
 * Recovery contract (docs/KDP.md §3.6):
 *   1. the client keeps the last KDP_CHECKPOINT_DEPTH complete frames;
 *   2. a frame_seq gap, CRC mismatch or incomplete frame discards the frame,
 *      renders nothing, and sets the resync-pending flag (the host sends
 *      RESYNC_REQUEST via kdp_client_encode_resync_request);
 *   3. a CHECKPOINT frame is absolute: the canvas is cleared and the frame's
 *      ops are replayed from scratch, which re-synchronises a late joiner;
 *   4. live frames are only presented once a checkpoint has been rendered
 *      (on connect the device sends one immediately).
 *
 * Render state (clip, v7 STYLE ink/blend, TEXT_SHADOW, transform) resets at
 * every frame start — required so a checkpoint, which concatenates several
 * frames' ops, replays each frame exactly as it rendered live. Geometry ops
 * carry no colour: fill ink is style.fill, text band ink is style.text and
 * shadow ink comes from the state op 0xD5.
 */
#ifndef DESKTOP_KDP_CLIENT_H
#define DESKTOP_KDP_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kdp_decoder.h"

#ifdef __cplusplus
extern "C" {
#endif

/* KDP_CHECKPOINT_DEPTH comes from src/kdp_protocol.h: the client's replay
 * depth is the device's checkpoint depth, not a second desktop constant.
 *

 * Consecutive stale-gate rejections after which the client asks the device
 * for a checkpoint (docs/KDP.md §3.6.6).
 *
 * Ordinary drop-stale traffic is short: when a new frame supersedes a partial
 * one, at most the remaining chunks of the dropped frame arrive late — a few
 * dozen at the very worst on a 23-byte MTU. A run an order of magnitude
 * longer than that means the two ends disagree about which sequence is
 * newer, which no other protocol event detects (no gap, no CRC failure, no
 * incomplete frame — the stall looks perfectly healthy). 128 is above any
 * legitimate burst and still under a second of stream time.
 */
#define KDP_STALE_RESYNC_THRESHOLD 128U

/*
 * Detents per encoder revolution, and the ONLY place the desktop decides how
 * far a detent turns the dial. Must equal the device's
 * KDP_UPLINK_DESC_ENCODER_RESOLUTION (src/kdp_uplink.h) — the device reports
 * it in INPUT_DESC, and this is the value used until that descriptor lands.
 * The two ends divide the same position by this to get the same angle; any
 * disagreement here IS a dial that turns at the wrong ratio.
 */
#define KDP_ENCODER_RESOLUTION_DEFAULT 16U

/* Resource table: 16 ids x 4 LODs, 256 KiB of backing data in the pool. */
#define KDP_MAX_RESOURCES 16U
#define KDP_MAX_LODS 4U /* KDP_LOD_MAX + 1 */
#define KDP_RESOURCE_BYTES (256U * 1024U)
/* Declared font faces are remembered for the fallback chain. */
#define KDP_MAX_FONTS 8U
#define KDP_FONT_FAMILY_MAX 64U
/* Pending (unacknowledged) button events the uplink will retry. */
#define KDP_BTN_QUEUE 16U

/* Events returned by the feed functions, one per call at most. */
typedef enum {
    KDP_EVENT_NONE = 0,            /* chunk accepted, frame still assembling */
    KDP_EVENT_FRAME_RENDERED,      /* live FINAL + END_FRAME + CRC ok: canvas updated */
    KDP_EVENT_CHECKPOINT_RENDERED, /* CHECKPOINT frame rendered (absolute) */
    KDP_EVENT_FRAME_INCOMPLETE,    /* FINAL without END_FRAME, or missing chunks */
    KDP_EVENT_FRAME_DECODE_ERR,    /* unknown core opcode or truncated payload */
    KDP_EVENT_FRAME_CRC_MISMATCH,  /* END_FRAME crc16 disagrees with the payload */
    KDP_EVENT_FRAME_TOO_COMPLEX,   /* op budget exceeded; frame dropped whole */
    KDP_EVENT_STALE_DROPPED,       /* a chunk with a new seq discarded a partial frame */
    KDP_EVENT_GAP_DETECTED,        /* frame_seq skipped ahead of the completed frame */
    KDP_EVENT_PRE_SYNC_DROPPED,    /* live frame before the first checkpoint: not presented */
    KDP_EVENT_BAD_INPUT,           /* malformed chunk header or oversized payload */
} kdp_event_t;

/* Decoder telemetry. A rising frames_incomplete/crc_mismatch count on a live
 * link means the link is losing data; each such event also raised a
 * resync request, so resync_requests should track them. */
typedef struct {
    uint64_t chunks_received;
    uint64_t frames_presented;
    uint64_t checkpoints_rendered;
    uint64_t frames_incomplete;
    uint64_t frames_decode_err;
    uint64_t frames_crc_mismatch;
    uint64_t frames_too_complex;
    uint64_t stale_dropped;
    uint64_t gaps_detected;
    uint64_t pre_sync_dropped;
    uint64_t resync_requests;
    uint64_t bad_inputs;
    uint64_t ops_decoded;
    uint64_t ops_skipped_extension;
    uint64_t text_runs;
    uint64_t text_size_skipped; /* TEXT em_q8 below one Q8 pixel (pin: named skip) */
    uint64_t blits_drawn;
    uint64_t blits_missed;    /* IMAGE of a resource with no committed LOD */
    uint64_t blits_undecoded; /* committed LOD in an unsupported format (JPEG/PNG) */
    uint64_t blits_rotated;   /* IMAGE with angle/flags/dither: no rotator, counted skip */
    uint64_t resources_committed;
    uint64_t resource_crc_mismatches;
    uint64_t font_faces;
    uint64_t uplink_enc_sent;    /* ENC_STATE messages emitted */
    uint64_t uplink_btn_sent;    /* BTN_EVENT messages emitted (incl. retries) */
    uint64_t uplink_btn_acked;   /* button events acknowledged by INPUT_STATE echo */
    uint64_t uplink_btn_retried; /* re-emitted because the echo had not arrived */
} kdp_stats_t;

/* ---- internal layout (exposed so kdp_client_t is a static allocation) ---- */

typedef struct {
    bool in_use;
    uint32_t pool_offset; /* 8-aligned offset of the payload into the pool */
    uint32_t byte_length;
    uint32_t data_filled;
    uint32_t crc32;
    bool committed;
    uint16_t width;
    uint16_t height;
    uint8_t kind;
    uint8_t format;
    uint8_t lod;
} kdp_lod_t;

typedef struct {
    bool in_use;
    /* The LOD the device is currently streaming: RES_CHUNK writes to it and
     * RES_COMMIT applies to it until the next RES_DECLARE (docs/KDP.md §4
     * convention, unchanged in v2). */
    uint8_t streaming_lod;
    kdp_lod_t lods[KDP_MAX_LODS];
} kdp_resource_t;

typedef struct {
    bool in_use;
    uint8_t font_id;
    uint8_t flags;
    uint8_t fallback;
    uint16_t weight;
    char family[KDP_FONT_FAMILY_MAX];
} kdp_font_t;

/* One pending button event in the uplink retry ring. */
typedef struct {
    uint8_t btn;
    uint8_t state;
    uint8_t seq;
    bool acked;
    uint8_t retries;
} kdp_pending_btn_t;

typedef struct {
    /* Canvas double buffer. Drawing goes into `working`; it becomes
     * `presented` only when a complete, CRC-valid frame renders. */
    uint16_t working[KDP_CANVAS_PIXELS];
    uint16_t presented[KDP_CANVAS_PIXELS];

    /* Transport reassembly: a partial frame in hand is keyed on frame_seq. */
    uint8_t frame_buffer[KDP_MAX_FRAME_BYTES];
    size_t frame_length;
    uint8_t frame_seq;
    int last_completed_seq; /* -1 = none yet; rejects stale FINAL chunks */
    uint8_t next_chunk_index;
    uint8_t chunk_count;
    uint8_t frame_sync_flags; /* CHECKPOINT/RESYNC op bits seen for this frame;
                               * the chunk header's flags are dialect-only */
    bool frame_pending;
    bool frame_gapped;

    /* Recovery state (docs/KDP.md §3.6). */
    bool synced;         /* true after the first CHECKPOINT frame rendered */
    bool resync_pending; /* a gap/CRC/incomplete/pre-sync event happened */
    /* Consecutive chunks rejected by the stale gate. A device whose frame_seq
     * restarts (kdp_stream_set_mtu re-inits the transport) sits "behind" the
     * client until it climbs back, and nothing else in the protocol notices —
     * so a long run asks for a checkpoint instead of waiting it out. */
    uint16_t stale_streak;

    /* Retained frames: ring of the last KDP_CHECKPOINT_DEPTH complete,
     * CRC-valid frame payloads, oldest first in accessor order. */
    uint8_t history[KDP_CHECKPOINT_DEPTH][KDP_MAX_FRAME_BYTES];
    uint8_t history_seq[KDP_CHECKPOINT_DEPTH];
    uint8_t history_flags[KDP_CHECKPOINT_DEPTH]; /* op-level sync bits, not the
                                                  * chunk header's dialect byte */
    size_t history_len[KDP_CHECKPOINT_DEPTH];
    uint8_t history_head;  /* next slot to write */
    uint8_t history_count; /* entries held */

    /* Decode working set of the current frame (valid until the next feed). */
    kdp_cmd_t cmds[KDP_MAX_FRAME_OPS];
    kdp_decode_result_t last_decode;

    /* Render state, reset to defaults at every frame start. `style` is the
     * v7 STYLE record; `shadow` is the 12-byte TEXT_SHADOW record. */
    int16_t clip_x;
    int16_t clip_y;
    uint16_t clip_w;
    uint16_t clip_h;
    kdp_style_t style;
    kdp_text_shadow_t shadow;
    uint8_t blend_mode;   /* style.blend; kept as its own byte for put_px() */
    int32_t transform[9]; /* 3x3 16.16 fixed, row-major */

    /* Resource store. The pool is a block allocator (no malloc): a free block
     * is a u32 size + u32 next-offset header followed by payload bytes. */
    uint64_t pool[(KDP_RESOURCE_BYTES + 7U) / 8U];
    uint32_t pool_free_head;
    kdp_resource_t resources[KDP_MAX_RESOURCES];

    kdp_font_t fonts[KDP_MAX_FONTS];

    /* Device input descriptor (INPUT_DESC extension) and the latest echo
     * (INPUT_STATE extension). Defaults assume one encoder + one button. */
    uint8_t input_encoders;
    uint8_t input_buttons;
    uint8_t input_flags;
    uint16_t input_resolution;
    uint8_t echo_enc;
    int16_t echo_position;
    uint8_t echo_pressed;
    uint8_t echo_last_seq;

    /* Uplink: encoder is a state-sync (absolute position, lossy-ok); buttons
     * are a sequenced event stream retried until the device echo lands. */
    uint8_t enc_id;
    int16_t enc_position;
    bool enc_dirty;
    uint8_t btn_next_seq;
    kdp_pending_btn_t btn_ring[KDP_BTN_QUEUE];
    uint8_t btn_ring_head; /* next slot to fill */
    uint8_t btn_ring_count;

    uint64_t frame_index; /* presented-frame counter, starts at 0 */
    kdp_event_t last_event;
    kdp_stats_t stats;
} kdp_client_t;

/* ---- API ---- */

/* Reset every buffer, table and counter. Call once before first use. */
void kdp_client_init(kdp_client_t *client);

/*
 * Feed one transport chunk: [u8 version][u8 frame_seq][u8 chunk_index]
 * [u8 chunk_count][u8 flags b0=DIALECT][u8 reserved]
 * followed by payload bytes (docs/KDP.md §3.1). The recovery signal is a
 * FONT_FACE op in the payload, not a header bit. Reassembly follows the
 * v1 drop-stale rule: a chunk whose seq differs from the partial frame in
 * hand discards that partial frame. When the FINAL chunk of a frame arrives
 * the frame is decoded (length table + END_FRAME CRC-16) and, if valid,
 * rendered — a live frame draws on top of the presented canvas, a
 * CHECKPOINT frame clears first (absolute). Any loss (dropped partial,
 * chunk gap, seq jump, missing END_FRAME, CRC mismatch) sets the
 * resync-pending flag so the host can send RESYNC_REQUEST. `length` must be
 * >= KDP_CHUNK_HEADER_SIZE.
 */
kdp_event_t kdp_client_feed_chunk(kdp_client_t *client, const uint8_t *chunk, size_t length);

/* Decode a raw frame payload directly (no transport framing). A CHECKPOINT
 * is recognised from its leading sync op, not from header flags. */
kdp_event_t kdp_client_feed_frame(kdp_client_t *client, const uint8_t *frame, size_t length);

/* The presented 240x240 RGB565 canvas (read-only; zeroed by init). */
const uint16_t *kdp_client_canvas(const kdp_client_t *client);

const kdp_stats_t *kdp_client_stats(const kdp_client_t *client);

/* Number of frames presented so far (== stats.frames_presented +
 * stats.checkpoints_rendered). */
uint64_t kdp_client_frame_index(const kdp_client_t *client);

/* True once a CHECKPOINT frame has been rendered (docs/KDP.md §3.6.5). */
bool kdp_client_synced(const kdp_client_t *client);

/* Testing helper: mark the client as already synchronised so live frames
 * render before the first CHECKPOINT (used by single-frame fixtures and the
 * replay tool's --no-presync-gate). Not part of normal device recovery. */
void kdp_client_force_sync(kdp_client_t *client);

/* The frame_seq of the last completed frame (for status displays). */
int kdp_client_last_completed_seq(const kdp_client_t *client);

/*
 * Recovery handshake: returns and clears the resync-pending flag. The host
 * calls this each poll; when true it must send a RESYNC_REQUEST
 * (kdp_client_encode_resync_request) on the uplink. The flag is set by
 * any frame loss or corruption and cleared when a CHECKPOINT renders.
 */
bool kdp_client_poll_resync(kdp_client_t *client);

/* Retained-frame history (oldest first). Returns false when `index` is out
 * of range. `payload` points into the client's history and stays valid until
 * the next feed. */
bool kdp_client_history_frame(const kdp_client_t *client, size_t index, uint8_t *seq,
                              uint8_t *flags, const uint8_t **payload, size_t *length);

/* ---- Uplink (docs/KDP.md §3.4) ---- */

/* Set the absolute encoder position (state-sync: lossy-ok, periodic resync
 * is the host's pacing concern; encode_enc_state is cheap to call). */
void kdp_client_set_encoder(kdp_client_t *client, uint8_t enc, int16_t position);

/* Encode the ENC_STATE uplink message when the encoder is dirty, writing
 * [op 0x01][enc][position i16 LE] (4 bytes). Returns the length written or
 * 0 when nothing new to send. Clears the dirty flag. */
size_t kdp_client_encode_enc_state(kdp_client_t *client, uint8_t out[KDP_UPLINK_ENC_STATE_LEN]);

/* Queue a button event (state: KDP_BTN_STATE_DOWN/UP/CLICK). The event is
 * assigned the next seq and retried until the device's INPUT_STATE echo
 * acknowledges it. */
void kdp_client_push_button(kdp_client_t *client, uint8_t btn, uint8_t state);

/* Encode the next unacknowledged BTN_EVENT, writing [op 0x02][btn][state][seq]
 * (4 bytes). Returns the length written or 0 when all events are acked.
 * Unacked events are re-emitted on every call (reliable retry). */
size_t kdp_client_encode_btn_event(kdp_client_t *client, uint8_t out[KDP_UPLINK_BTN_EVENT_LEN]);

/* Acknowledge button events up to and including `last_btn_seq` (fed from the
 * device's INPUT_STATE echo, docs/KDP.md §3.5). Also updates the input
 * echo state shown in the mirror. */
void kdp_client_note_input_echo(kdp_client_t *client, uint8_t last_btn_seq);

/* Encode the RESYNC_REQUEST control write: [op 0x00] (1 byte). */
size_t kdp_client_encode_resync_request(uint8_t out[KDP_UPLINK_RESYNC_LEN]);

/* ---- Input descriptor / echo readout (docs/KDP.md §3.4-3.5) ---- */

uint8_t kdp_client_input_encoders(const kdp_client_t *client);
uint8_t kdp_client_input_buttons(const kdp_client_t *client);
uint8_t kdp_client_input_flags(const kdp_client_t *client);
uint16_t kdp_client_input_resolution(const kdp_client_t *client);

/* Latest INPUT_STATE echo from the device (what the panel is showing). */
void kdp_client_input_state(const kdp_client_t *client, uint8_t *enc, int16_t *position,
                            uint8_t *pressed_mask, uint8_t *last_btn_seq);

/* sizeof(kdp_client_t), for bindings that must allocate it opaquely. */
size_t kdp_client_sizeof(void);

#ifdef __cplusplus
}
#endif

#endif /* DESKTOP_KDP_CLIENT_H */
