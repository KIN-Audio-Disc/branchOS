/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN resource sender: the device-side driver that turns a declared resource
 * into the RES_DECLARE -> RES_CHUNK*(paced) -> RES_COMMIT wire sequence, plus a
 * deterministic LOD escalation policy.
 *
 * Why this exists
 * ---------------
 * The KDP encoder can already emit RES_* ops; nothing decided WHAT to send or
 * WHEN. This module owns both. A caller starts a job with a committed payload
 * and then calls kdp_resource_sender_tick() once per display frame; each tick
 * emits at most one op into the frame being recorded, so resource bytes stream
 * "behind live frames" without stealing a frame's whole budget (KDP.md §4).
 *
 * The pacing contract
 * -------------------
 * tick() writes into a caller-supplied kdp_encoder_t (the live frame). It
 * emits exactly one RES_* op per call and returns KDP_RES_SEND_BLOCKED when
 * the op would not fit - the caller keeps the same job and retries on the next
 * frame. A frame is dropped whole on overflow by the stream, so a blocked
 * sender simply waits rather than corrupting a frame.
 *
 * The LOD policy
 * --------------
 * Declare LOD 0 immediately when a client connects (something correct on
 * screen fast), stream it, then escalate one LOD at a time once the link shows
 * headroom: no dropped frames for kdp_lod_policy_settle() consecutive frames
 * after a commit. A drop during streaming resets the quiet streak; a
 * disconnect pauses everything. Deterministic and host-testable.
 *
 * No malloc; all state is caller-owned. Freestanding C11, no BLE dependency -
 * the transport/stream APIs stay out of this file.
 */
#ifndef AP510_KDP_RESOURCE_SENDER_H
#define AP510_KDP_RESOURCE_SENDER_H

#include <stdbool.h>
#include <stdint.h>

#include "kdp_encoder.h"

/* A fully-received resource payload waiting to be sent. */
typedef struct {
    uint16_t resource_id;
    uint8_t kind; /* KDP_RES_KIND_IMAGE / KDP_RES_KIND_GLYPH_ATLAS */
    uint8_t lod;  /* KDP_LOD_THUMBNAIL..KDP_LOD_FULL */
    uint16_t width;
    uint16_t height;
    uint8_t format; /* KDP_RES_FMT_* */
    const uint8_t *data;
    uint32_t byte_length;
    uint32_t crc32; /* precomputed; 0 means compute on start */
} kdp_resource_job_t;

/* Sender job progress. */
typedef enum {
    KDP_RES_SEND_IDLE = 0,   /* no job active */
    KDP_RES_SEND_DECLARING,  /* RES_DECLARE pending */
    KDP_RES_SEND_CHUNKING,   /* RES_CHUNK(s) pending */
    KDP_RES_SEND_COMMITTING, /* RES_COMMIT pending */
    KDP_RES_SEND_DONE        /* committed; job finished */
} kdp_res_send_phase_t;

/* Tick() outcomes. */
typedef enum {
    KDP_RES_TICK_IDLE = 0, /* nothing to send */
    KDP_RES_TICK_PROGRESS, /* an op was emitted; more remains */
    KDP_RES_TICK_DONE,     /* RES_COMMIT emitted; job complete */
    KDP_RES_TICK_BLOCKED,  /* op would overflow the frame; retry next frame */
    KDP_RES_TICK_INVALID   /* job data rejected (NULL/short payload) */
} kdp_res_tick_status_t;

typedef struct {
    kdp_resource_job_t job;
    kdp_res_send_phase_t phase;
    uint32_t offset;      /* bytes of payload already chunked */
    uint16_t chunk_bytes; /* max payload bytes per RES_CHUNK op */
} kdp_resource_sender_t;

/* LOD policy state. Zero-initialise before first use, or use
 * kdp_lod_policy_init() to set the settle threshold. */
typedef struct {
    bool client_connected;
    bool lod0_started;      /* LOD 0 has been declared at least once */
    uint8_t current_lod;    /* LOD currently on the wire (or just committed) */
    uint8_t max_lod;        /* highest LOD the job chain offers */
    uint32_t quiet_frames;  /* consecutive frames with a client and no drops */
    uint32_t settle_frames; /* quiet frames required before escalating */
    uint32_t last_dropped;  /* transport counters from the previous tick */
    uint32_t last_completed;
} kdp_lod_policy_t;

/* What the policy wants the sender to do next. */
typedef enum {
    KDP_LOD_ACTION_NONE = 0,   /* no client, or everything is done */
    KDP_LOD_ACTION_START_LOD0, /* begin streaming LOD 0 of the resource */
    KDP_LOD_ACTION_ESCALATE,   /* begin streaming the next LOD */
    KDP_LOD_ACTION_RETRY       /* re-stream the current LOD (was evicted) */
} kdp_lod_action_t;

/* Largest single RES_CHUNK payload the sender will emit. */
#define KDP_RESOURCE_SENDER_MAX_CHUNK 240U
/* The KDP encoder arena (kdp_stream.h) is 1 KiB; never exceed it. */
#define KDP_RESOURCE_SENDER_ARENA_CEILING 1024U
/* LODs a resource may offer (LOD 0..KDP_LOD_MAX). */
#define KDP_RESOURCE_SENDER_MAX_LODS (KDP_LOD_MAX + 1U)

/*
 * Initialise a sender. `chunk_bytes` is clamped to
 * [1, KDP_RESOURCE_SENDER_MAX_CHUNK].
 */
void kdp_resource_sender_init(kdp_resource_sender_t *sender, uint16_t chunk_bytes);

/*
 * Start streaming a job from its beginning (RES_DECLARE next tick).
 *
 * Returns false for a NULL data pointer with nonzero length, or a zero-sized
 * or oversized job. The crc32 is computed here (if the job left it 0) so a
 * commit always carries the true checksum.
 */
bool kdp_resource_sender_start(kdp_resource_sender_t *sender, const kdp_resource_job_t *job);

/*
 * Advance the job by at most one op into `encoder`.
 *
 * Call once per display frame, with the encoder of the frame being recorded
 * (possibly NULL when the stream is not recording - then this is a no-op that
 * returns KDP_RES_TICK_IDLE). Emits RES_DECLARE, then one RES_CHUNK per call
 * until the payload is exhausted, then RES_COMMIT. KDP_RES_TICK_BLOCKED means
 * the op did not fit; call again next frame.
 */
kdp_res_tick_status_t kdp_resource_sender_tick(kdp_resource_sender_t *sender,
                                               kdp_encoder_t *encoder);

/* True once the current job has been committed. */
bool kdp_resource_sender_done(const kdp_resource_sender_t *sender);

/* Abandon the current job without committing. */
void kdp_resource_sender_reset(kdp_resource_sender_t *sender);

/*
 * Initialise the LOD policy. `settle_frames` of 0 selects the default
 * (kdp_lod_policy_settle()).
 */
void kdp_lod_policy_init(kdp_lod_policy_t *policy, uint32_t settle_frames);

/*
 * LOD policy: decide the next action given connection + transport health.
 *
 * `frames_dropped`/`frames_completed` are the stream transport's cumulative
 * counters; the policy counts drops that occur between policy ticks. A drop
 * while streaming resets the quiet streak so escalation waits for a healthy
 * link. `previous_lod_done` tells the policy that the LOD currently on the
 * wire has committed, which is what makes an ESCALATE action meaningful.
 */
kdp_lod_action_t kdp_lod_policy_tick(kdp_lod_policy_t *policy, bool client_connected,
                                     uint32_t frames_dropped, uint32_t frames_completed,
                                     bool previous_lod_done);

/*
 * Default quiet frames required before escalating to the next LOD.
 */
uint32_t kdp_lod_policy_settle(void);

/*
 * Standard CRC-32 (IEEE 802.3, same polynomial as the wasm loader's CRC).
 */
uint32_t kdp_resource_sender_crc32(const uint8_t *data, uint32_t length);

/*
 * Multi-LOD resource manager: one resource, several LODs, driven by the LOD
 * policy. This is the level firmware wires into the frame loop - register the
 * resource once, then call kdp_resource_manager_tick() once per display frame.
 *
 * The manager owns a sender for the active LOD. On a fresh connection it
 * starts LOD 0; once the current LOD commits and the link stays quiet for the
 * settle window, it escalates to the next LOD, and so on until max_lod. A
 * disconnect pauses the chain; drops reset the quiet streak.
 */
typedef struct {
    kdp_resource_sender_t sender;
    kdp_lod_policy_t policy;
    const kdp_resource_job_t *lods[KDP_RESOURCE_SENDER_MAX_LODS];
    uint8_t lod_count;   /* how many LODs registered (>= 1) */
    uint8_t chunk_bytes; /* payload per RES_CHUNK */
    bool active;         /* a job is registered and can stream */
} kdp_resource_manager_t;

/*
 * Initialise a manager. `chunk_bytes` is the per-chunk payload (clamped to
 * KDP_RESOURCE_SENDER_MAX_CHUNK); `settle_frames` of 0 selects the default.
 */
void kdp_resource_manager_init(kdp_resource_manager_t *manager, uint16_t chunk_bytes,
                               uint32_t settle_frames);

/*
 * Register a resource's LOD chain. `lods` must point to an array of `lod_count`
 * jobs, LOD 0 first; the pointers are kept (no copy), so they must outlive the
 * manager. Returns false for a NULL/empty chain.
 */
bool kdp_resource_manager_register(kdp_resource_manager_t *manager, const kdp_resource_job_t *lods,
                                   uint8_t lod_count);

/*
 * Advance the manager by one frame: run the LOD policy, and if a LOD should be
 * streaming, emit at most one RES_* op into `encoder` (may be NULL when the
 * stream is not recording). Returns the action the policy chose.
 *
 * This is the pacing hook firmware calls between begin_frame and end_frame, so
 * resource bytes ride behind live display frames.
 */
kdp_lod_action_t kdp_resource_manager_tick(kdp_resource_manager_t *manager, kdp_encoder_t *encoder,
                                           bool client_connected, uint32_t frames_dropped,
                                           uint32_t frames_completed);

/* Drop the registered resource; the chain stops streaming. */
void kdp_resource_manager_clear(kdp_resource_manager_t *manager);

#endif
