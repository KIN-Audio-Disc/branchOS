/* SPDX-License-Identifier: BSD-3-Clause */
#include "kdp_resource_sender.h"

#include <stddef.h>

/*
 * How much of the frame arena a single RES_CHUNK op may occupy (header +
 * payload). The stream arena is 1 KiB and a chunk rides inside a live display
 * frame, so the payload is bounded well below the arena ceiling.
 */
#define KDP_RESOURCE_SENDER_CHUNK_PAYLOAD 240U

void kdp_resource_sender_init(kdp_resource_sender_t *sender, uint16_t chunk_bytes) {
    if (sender == NULL) {
        return;
    }
    sender->phase = KDP_RES_SEND_IDLE;
    sender->offset = 0U;
    sender->chunk_bytes = chunk_bytes < 1U ? 1U
                                           : (chunk_bytes > KDP_RESOURCE_SENDER_MAX_CHUNK
                                                  ? KDP_RESOURCE_SENDER_MAX_CHUNK
                                                  : chunk_bytes);
}

bool kdp_resource_sender_start(kdp_resource_sender_t *sender, const kdp_resource_job_t *job) {
    if (sender == NULL || job == NULL) {
        return false;
    }
    if (job->byte_length == 0U || (job->data == NULL && job->byte_length != 0U)) {
        return false;
    }
    if (job->byte_length > UINT32_MAX) {
        return false;
    }

    sender->job = *job;
    if (sender->job.crc32 == 0U) {
        sender->job.crc32 = kdp_resource_sender_crc32(sender->job.data, sender->job.byte_length);
    }
    sender->phase = KDP_RES_SEND_DECLARING;
    sender->offset = 0U;
    return true;
}

/*
 * True when `bytes` more op bytes fit the encoder. The encoder's overflow is
 * sticky (a frame that overflows is dropped whole), so the sender must never
 * attempt a write that would not fit: it returns BLOCKED and retries on the
 * next frame instead of poisoning the live display frame.
 */
static bool op_fits(const kdp_encoder_t *encoder, size_t bytes) {
    if (encoder == NULL) {
        return false;
    }
    if (!kdp_encoder_ok(encoder)) {
        return false;
    }
    return kdp_encoder_length(encoder) + bytes <= encoder->capacity;
}

kdp_res_tick_status_t kdp_resource_sender_tick(kdp_resource_sender_t *sender,
                                               kdp_encoder_t *encoder) {
    if (sender == NULL || sender->phase == KDP_RES_SEND_IDLE ||
        sender->phase == KDP_RES_SEND_DONE) {
        return KDP_RES_TICK_IDLE;
    }
    if (encoder == NULL) {
        return KDP_RES_TICK_IDLE;
    }

    switch (sender->phase) {
    case KDP_RES_SEND_DECLARING: {
        /* RES_DECLARE: 1 op + 13 payload bytes. */
        if (!op_fits(encoder, 14U)) {
            return KDP_RES_TICK_BLOCKED;
        }
        if (!kdp_encode_res_declare(encoder, sender->job.resource_id, sender->job.kind,
                                    sender->job.lod, sender->job.width, sender->job.height,
                                    sender->job.format, sender->job.byte_length)) {
            return KDP_RES_TICK_BLOCKED;
        }
        sender->phase = KDP_RES_SEND_CHUNKING;
        return KDP_RES_TICK_PROGRESS;
    }

    case KDP_RES_SEND_CHUNKING: {
        const uint32_t remaining = sender->job.byte_length - sender->offset;
        const uint16_t payload =
            (uint16_t)(remaining > (uint32_t)sender->chunk_bytes ? (uint32_t)sender->chunk_bytes
                                                                 : remaining);
        const uint8_t *data = sender->job.data + sender->offset;

        /* RES_CHUNK: 1 op + 8 header bytes + payload. */
        if (!op_fits(encoder, 9U + (size_t)payload)) {
            return KDP_RES_TICK_BLOCKED;
        }
        if (!kdp_encode_res_chunk(encoder, sender->job.resource_id, sender->offset, data,
                                  payload)) {
            return KDP_RES_TICK_BLOCKED;
        }
        sender->offset += payload;
        if (sender->offset >= sender->job.byte_length) {
            sender->phase = KDP_RES_SEND_COMMITTING;
        }
        return KDP_RES_TICK_PROGRESS;
    }

    case KDP_RES_SEND_COMMITTING: {
        /* RES_COMMIT: 1 op + 6 payload bytes. */
        if (!op_fits(encoder, 7U)) {
            return KDP_RES_TICK_BLOCKED;
        }
        if (!kdp_encode_res_commit(encoder, sender->job.resource_id, sender->job.crc32)) {
            return KDP_RES_TICK_BLOCKED;
        }
        sender->phase = KDP_RES_SEND_DONE;
        return KDP_RES_TICK_DONE;
    }

    default:
        return KDP_RES_TICK_IDLE;
    }
}

bool kdp_resource_sender_done(const kdp_resource_sender_t *sender) {
    return sender != NULL && sender->phase == KDP_RES_SEND_DONE;
}

void kdp_resource_sender_reset(kdp_resource_sender_t *sender) {
    if (sender == NULL) {
        return;
    }
    sender->phase = KDP_RES_SEND_IDLE;
    sender->offset = 0U;
}

uint32_t kdp_lod_policy_settle(void) {
    /* 30 fps: 15 quiet frames is half a second of a healthy link. */
    return 15U;
}

void kdp_lod_policy_init(kdp_lod_policy_t *policy, uint32_t settle_frames) {
    if (policy == NULL) {
        return;
    }
    policy->client_connected = false;
    policy->lod0_started = false;
    policy->current_lod = 0U;
    policy->max_lod = 0U;
    policy->quiet_frames = 0U;
    policy->settle_frames = settle_frames == 0U ? kdp_lod_policy_settle() : settle_frames;
    policy->last_dropped = 0U;
    policy->last_completed = 0U;
}

kdp_lod_action_t kdp_lod_policy_tick(kdp_lod_policy_t *policy, bool client_connected,
                                     uint32_t frames_dropped, uint32_t frames_completed,
                                     bool previous_lod_done) {
    uint32_t dropped_since = 0U;
    uint32_t completed_since = 0U;

    if (policy == NULL) {
        return KDP_LOD_ACTION_NONE;
    }

    if (frames_dropped >= policy->last_dropped) {
        dropped_since = frames_dropped - policy->last_dropped;
    }
    if (frames_completed >= policy->last_completed) {
        completed_since = frames_completed - policy->last_completed;
    }
    policy->last_dropped = frames_dropped;
    policy->last_completed = frames_completed;

    if (!client_connected) {
        /* No client: pause everything and forget the quiet streak. */
        policy->client_connected = false;
        policy->quiet_frames = 0U;
        return KDP_LOD_ACTION_NONE;
    }

    if (!policy->client_connected) {
        /* Fresh connect: LOD 0 immediately, so something correct shows fast. */
        policy->client_connected = true;
        policy->lod0_started = true;
        policy->current_lod = 0U;
        policy->quiet_frames = 0U;
        return KDP_LOD_ACTION_START_LOD0;
    }

    if (dropped_since != 0U) {
        /* A drop during streaming means the link is congested: wait. */
        policy->quiet_frames = 0U;
        return KDP_LOD_ACTION_NONE;
    }

    if (completed_since != 0U) {
        policy->quiet_frames++;
    }

    if (!policy->lod0_started) {
        policy->lod0_started = true;
        return KDP_LOD_ACTION_START_LOD0;
    }

    if (previous_lod_done && policy->current_lod < policy->max_lod &&
        policy->quiet_frames >= policy->settle_frames) {
        policy->quiet_frames = 0U;
        policy->current_lod++;
        return KDP_LOD_ACTION_ESCALATE;
    }

    return KDP_LOD_ACTION_NONE;
}

/*
 * CRC-32 (IEEE 802.3, reflected 0xEDB88320), matching the desktop client's
 * verifier and the wasm loader's checksum. Deterministic and dependency-free.
 */
uint32_t kdp_resource_sender_crc32(const uint8_t *data, uint32_t length) {
    uint32_t crc = UINT32_MAX;
    uint32_t i;

    if (data == NULL) {
        return 0U;
    }
    for (i = 0U; i < length; ++i) {
        uint32_t bit;

        crc ^= data[i];
        for (bit = 0U; bit < 8U; ++bit) {
            const uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
            crc = (crc >> 1U) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

/* ------------------------------------------------------------------ */
/* Multi-LOD manager                                                   */
/* ------------------------------------------------------------------ */

void kdp_resource_manager_init(kdp_resource_manager_t *manager, uint16_t chunk_bytes,
                               uint32_t settle_frames) {
    if (manager == NULL) {
        return;
    }
    kdp_resource_sender_init(&manager->sender, chunk_bytes);
    kdp_lod_policy_init(&manager->policy, settle_frames);
    manager->lod_count = 0U;
    manager->chunk_bytes = chunk_bytes < 1U ? 1U
                                            : (chunk_bytes > KDP_RESOURCE_SENDER_MAX_CHUNK
                                                   ? KDP_RESOURCE_SENDER_MAX_CHUNK
                                                   : chunk_bytes);
    manager->active = false;
}

bool kdp_resource_manager_register(kdp_resource_manager_t *manager, const kdp_resource_job_t *lods,
                                   uint8_t lod_count) {
    uint8_t i;

    if (manager == NULL || lods == NULL || lod_count == 0U ||
        lod_count > KDP_RESOURCE_SENDER_MAX_LODS) {
        return false;
    }
    for (i = 0U; i < lod_count; ++i) {
        manager->lods[i] = &lods[i];
    }
    manager->lod_count = lod_count;
    manager->policy.max_lod = (uint8_t)(lod_count - 1U);
    manager->policy.lod0_started = false;
    manager->policy.current_lod = 0U;
    manager->policy.quiet_frames = 0U;
    manager->active = true;
    kdp_resource_sender_reset(&manager->sender);
    return true;
}

void kdp_resource_manager_clear(kdp_resource_manager_t *manager) {
    if (manager == NULL) {
        return;
    }
    manager->active = false;
    manager->lod_count = 0U;
    kdp_resource_sender_reset(&manager->sender);
    kdp_lod_policy_init(&manager->policy, manager->policy.settle_frames);
}

kdp_lod_action_t kdp_resource_manager_tick(kdp_resource_manager_t *manager, kdp_encoder_t *encoder,
                                           bool client_connected, uint32_t frames_dropped,
                                           uint32_t frames_completed) {
    kdp_lod_action_t action;

    if (manager == NULL || !manager->active) {
        return KDP_LOD_ACTION_NONE;
    }

    action = kdp_lod_policy_tick(&manager->policy, client_connected, frames_dropped,
                                 frames_completed, kdp_resource_sender_done(&manager->sender));

    if (action == KDP_LOD_ACTION_START_LOD0) {
        if (!kdp_resource_sender_start(&manager->sender, manager->lods[0])) {
            return KDP_LOD_ACTION_NONE;
        }
        action = KDP_LOD_ACTION_NONE; /* the sender now streams; nothing to start */
    } else if (action == KDP_LOD_ACTION_ESCALATE) {
        if (manager->policy.current_lod < manager->lod_count &&
            !kdp_resource_sender_start(&manager->sender,
                                       manager->lods[manager->policy.current_lod])) {
            return KDP_LOD_ACTION_NONE;
        }
        action = KDP_LOD_ACTION_NONE; /* escalation is happening via the sender */
    }

    /* Push at most one op for the current job, if there is one. */
    if (kdp_resource_sender_done(&manager->sender)) {
        return action;
    }
    (void)kdp_resource_sender_tick(&manager->sender, encoder);
    return action;
}
