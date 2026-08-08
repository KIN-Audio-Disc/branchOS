/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP mirror client: wire decoder + software renderer for the desktop
 * companion app and the headless replay tool.
 *
 * The mirror is byte-exact BY CONSTRUCTION: kin_mirror.c includes the
 * firmware's own src/kdp_protocol.h (the frozen length table) and
 * src/kdp_transport.c (chunk framing) directly instead of re-implementing
 * them, so a frame that renders on the panel decodes identically here. See
 * docs/KDP_DESKTOP.md.
 *
 * The decoder is freestanding C11 with no raylib, platform or heap
 * dependency: every byte of state lives in kin_mirror_t, which is meant to be
 * a single static (or tool-provided) allocation.
 *
 * Render semantics (all documented in docs/KDP_DESKTOP.md):
 *   * Coordinates are signed 16-bit and may fall outside the 240x240 canvas;
 *     drawing ops clip to both the canvas and the current CLIP rect.
 *   * RECT_ROUND corners are quarter circles of the given radius, clamped to
 *     min(w,h)/2. CIRCLE is a filled disc. LINE is a thick segment whose
 *     thickness is `width` pixels, centred on the ideal line.
 *   * TEXT renders with a built-in 5x7 bitmap font scaled to `size` px.
 *     FONT_FACE declarations are tracked (and logged) but atlas commits are
 *     not rasterised yet - this is the "start with a local font" step of the
 *     docs/KDP.md §5 fallback chain.
 *   * BLIT renders the highest COMMITTED LOD held for a resource (RGB565 and
 *     RGB565A; JPEG/PNG LODs are tracked but not rasterised). A BLIT of a
 *     resource with no committed LOD draws nothing. RES_COMMIT only marks a
 *     LOD renderable when its data is complete AND its IEEE CRC32 matches.
 *   * A frame is only presented (canvas updated, frame counted) when it
 *     arrives on a FINAL chunk AND contains a trailing END_FRAME. Anything
 *     else is discarded whole: incomplete frames, decode errors and
 *     over-complex frames never reach the presented canvas.
 *   * Unknown extension opcodes (0xC0-0xFF) are skipped blind using their
 *     explicit length byte; unknown core opcodes abort the frame.
 */
#ifndef KIN_MIRROR_H
#define KIN_MIRROR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The canvas is the panel geometry the protocol is specified against. */
#define KIN_MIRROR_CANVAS_WIDTH 240U
#define KIN_MIRROR_CANVAS_HEIGHT 240U
#define KIN_MIRROR_CANVAS_PIXELS (KIN_MIRROR_CANVAS_WIDTH * KIN_MIRROR_CANVAS_HEIGHT)

/* A single reassembled frame payload can be at most this large. */
#define KIN_MIRROR_MAX_FRAME_BYTES (128U * 1024U)
/* Ops per frame beyond this drop the frame whole rather than truncating it. */
#define KIN_MIRROR_MAX_FRAME_OPS 256U
/* Resource table: 16 ids x 4 LODs, 256 KiB of backing data in the pool. */
#define KIN_MIRROR_MAX_RESOURCES 16U
#define KIN_MIRROR_MAX_LODS 4U /* KDP_LOD_MAX + 1 */
#define KIN_MIRROR_RESOURCE_BYTES (256U * 1024U)
/* Declared font faces are remembered for fallback-chain logging. */
#define KIN_MIRROR_MAX_FONTS 8U
#define KIN_MIRROR_FONT_FAMILY_MAX 64U
/* Upper bound on the named fields a single op can carry. */
#define KIN_MIRROR_MAX_FIELD_COUNT 8U
/* Suggested size for the JSON dump buffer (kin_mirror_ops_to_json). */
#define KIN_MIRROR_JSON_CAP (64U * 1024U)

/* Events returned by the feed functions, one per call at most. */
typedef enum {
    KIN_MIRROR_EVENT_NONE = 0,          /* chunk accepted, frame still assembling */
    KIN_MIRROR_EVENT_FRAME_RENDERED,    /* FINAL + END_FRAME: canvas updated */
    KIN_MIRROR_EVENT_FRAME_INCOMPLETE,  /* FINAL arrived without END_FRAME (or chunks missing) */
    KIN_MIRROR_EVENT_FRAME_DECODE_ERR,  /* unknown core opcode or truncated payload */
    KIN_MIRROR_EVENT_FRAME_TOO_COMPLEX, /* op budget exceeded; frame dropped whole */
    KIN_MIRROR_EVENT_STALE_DROPPED,     /* a chunk with a new seq discarded a partial frame */
    KIN_MIRROR_EVENT_BAD_INPUT,         /* malformed chunk header or oversized payload */
} kin_mirror_event_t;

/* Decoder telemetry. These are the numbers the Mirror tab and the replay tool
 * report; a rising frames_incomplete count on a live link means a dropped
 * chunk or an out-of-date sender. */
typedef struct {
    uint64_t chunks_received;
    uint64_t frames_presented;
    uint64_t frames_incomplete;
    uint64_t frames_decode_err;
    uint64_t frames_too_complex;
    uint64_t stale_dropped;
    uint64_t bad_inputs;
    uint64_t ops_decoded;
    uint64_t ops_skipped_extension;
    uint64_t text_runs;
    uint64_t blits_drawn;
    uint64_t blits_missed;     /* BLIT of a resource with no committed LOD */
    uint64_t blits_undecoded;  /* committed LOD in an unsupported format (JPEG/PNG) */
    uint64_t resources_committed;
    uint64_t crc_mismatches;
    uint64_t font_faces;
} kin_mirror_stats_t;

/* One named field of a decoded op, for the op log / JSON dump. `value_bytes`
 * points into the mirror's frame buffer and stays valid until the next feed
 * call. Ints are the raw wire values (colours are RGB565, sizes are pixels). */
typedef enum {
    KIN_MIRROR_FIELD_INT = 0,
    KIN_MIRROR_FIELD_STR = 1,  /* TEXT utf8, FONT_FACE family */
    KIN_MIRROR_FIELD_DATA = 2, /* RES_CHUNK data, extension payload */
} kin_mirror_field_kind_t;

typedef struct {
    const char *name; /* canonical field name, e.g. "cx", "colour", "radius" */
    kin_mirror_field_kind_t kind;
    int64_t value_int;
    const uint8_t *value_bytes; /* STR/DATA: pointer into the frame buffer */
    size_t value_len;
} kin_mirror_field_t;

/* One decoded op from the last frame. `name` is a static string such as
 * "RECT_ROUND", or "EXT_0xC7" for an extension opcode; `payload_bytes` is
 * exactly kdp_op_payload_length()'s result for the op (bytes after the
 * opcode, which for extension ops includes the explicit length byte). */
typedef struct {
    uint8_t opcode;
    const char *name;
    size_t payload_bytes;
    size_t nfields;
    kin_mirror_field_t fields[KIN_MIRROR_MAX_FIELD_COUNT];
} kin_mirror_op_t;

/* ---- internal layout (exposed so kin_mirror_t can be a static allocation) ---- */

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
} kin_mirror_lod_t;

typedef struct {
    bool in_use;
    /* The LOD the device is currently streaming (the one RES_CHUNK writes to
     * and RES_COMMIT applies to, per docs/KDP.md §4: "RES_COMMIT commits the
     * most recently declared LOD"). */
    uint8_t streaming_lod;
    kin_mirror_lod_t lods[KIN_MIRROR_MAX_LODS];
} kin_mirror_resource_t;

typedef struct {
    bool in_use;
    uint8_t font_id;
    uint8_t flags;
    uint8_t fallback;
    uint16_t weight;
    char family[KIN_MIRROR_FONT_FAMILY_MAX];
} kin_mirror_font_t;

typedef struct {
    /* Canvas double buffer. Drawing goes into `working`; it becomes
     * `presented` only when a complete frame decodes. 240x240 RGB565. */
    uint16_t working[KIN_MIRROR_CANVAS_PIXELS];
    uint16_t presented[KIN_MIRROR_CANVAS_PIXELS];

    /* Transport reassembly: a partial frame in hand is keyed on frame_seq. */
    uint8_t frame_buffer[KIN_MIRROR_MAX_FRAME_BYTES];
    size_t frame_length;
    uint8_t frame_seq;
    int last_completed_seq; /* -1 = none yet; rejects stale FINAL chunks */
    uint8_t next_chunk_index;
    uint8_t chunk_count;
    bool frame_pending;
    bool frame_gapped;

    /* Clip state, reset to the full canvas at the start of every frame. */
    int16_t clip_x;
    int16_t clip_y;
    uint16_t clip_w;
    uint16_t clip_h;

    /* Resource store. The pool is a block allocator (no malloc): a free block
     * is a u32 size + u32 next-offset header followed by payload bytes. */
    uint64_t pool[(KIN_MIRROR_RESOURCE_BYTES + 7U) / 8U];
    uint32_t pool_free_head;
    kin_mirror_resource_t resources[KIN_MIRROR_MAX_RESOURCES];

    kin_mirror_font_t fonts[KIN_MIRROR_MAX_FONTS];

    /* Op log of the last decoded frame (valid until the next feed call). */
    kin_mirror_op_t ops[KIN_MIRROR_MAX_FRAME_OPS];
    size_t op_count;
    size_t decoded_payload_bytes; /* sum of payload lengths, excl. opcode bytes */
    size_t frame_bytes;           /* total bytes the frame occupied */

    uint64_t frame_index; /* presented-frame counter, starts at 0 */
    kin_mirror_event_t last_event;
    kin_mirror_stats_t stats;
} kin_mirror_t;

/* ---- API ---- */

/* Reset every buffer, table and counter. Call once before first use. */
void kin_mirror_init(kin_mirror_t *mirror);

/*
 * Feed one transport chunk: [u8 frame_seq][u8 chunk_index][u8 chunk_count]
 * [u8 flags b0=FINAL] followed by payload bytes. Chunks are reassembled per
 * docs/KDP.md §3.3: a chunk whose seq differs from the partial frame in hand
 * discards that partial frame (KIN_MIRROR_EVENT_STALE_DROPPED). When the
 * FINAL chunk of a frame arrives the frame is decoded and, if it ends with
 * END_FRAME, rendered. `length` must be >= KDP_CHUNK_HEADER_SIZE.
 */
kin_mirror_event_t kin_mirror_feed_chunk(kin_mirror_t *mirror, const uint8_t *chunk,
                                         size_t length);

/* Decode a raw frame payload directly (no transport framing). */
kin_mirror_event_t kin_mirror_feed_frame(kin_mirror_t *mirror, const uint8_t *frame,
                                         size_t length);

/* The presented 240x240 RGB565 canvas (read-only; not valid before the first
 * presented frame, but always zeroed by init). */
const uint16_t *kin_mirror_canvas(const kin_mirror_t *mirror);

const kin_mirror_stats_t *kin_mirror_stats(const kin_mirror_t *mirror);

/* Number of frames presented so far (== stats.frames_presented). */
uint64_t kin_mirror_frame_index(const kin_mirror_t *mirror);

/*
 * Serialise the last decoded frame's ops as JSON, e.g.:
 *
 *   {"frame":3,"presented":true,"event":"RENDERED",
 *    "decoded_payload_bytes":42,"frame_bytes":45,
 *    "ops":[{"op":1,"name":"CLEAR","payload_bytes":2,"fields":{"colour":0}},
 *           {"op":6,"name":"TEXT","payload_bytes":14,
 *            "fields":{"x":4,"y":8,"font":0,"size":16,"colour":65535,"text":"KIN"}}]}
 *
 * The dump is pure ASCII: STR fields are JSON-escaped (\u00XX for bytes
 * outside 0x20..0x7E) and DATA fields are lowercase hex. Returns the bytes
 * that would have been written (like snprintf); the buffer is always
 * NUL-terminated when capacity > 0.
 */
size_t kin_mirror_ops_to_json(const kin_mirror_t *mirror, char *buffer, size_t capacity);

/* sizeof(kin_mirror_t), for bindings that must allocate it opaquely
 * (tools/kdp_replay.py builds the shared object and asks). */
size_t kin_mirror_sizeof(void);

#endif
