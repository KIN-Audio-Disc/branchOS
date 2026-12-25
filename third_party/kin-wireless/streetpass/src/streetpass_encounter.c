/* SPDX-License-Identifier: BSD-3-Clause */
/* Pure encounter state machine: mb_event_t-style inputs, dedupe by
 * (pubkey_hash, avatar_digest, transport), named refusals 0..8, no global IDs,
 * no clock read and no radio call. */
#include "streetpass/streetpass_abi.h"
#include "streetpass/streetpass_modules.h"

#include <string.h>

void sp_encounter_from_avatar(const sp_avatar_profile_t *avatar, uint8_t transport,
                              uint32_t seen_at_ticks, int8_t rssi_i8,
                              sp_encounter_t *out) {
    memset(out, 0, sizeof(*out));
    if (avatar == NULL || out == NULL) {
        return;
    }
    memcpy(out->peer_pubkey_hash, avatar->pubkey_hash, SP_LIMIT_DIGEST_LEN);
    memcpy(out->avatar_digest, avatar->avatar_digest, SP_LIMIT_DIGEST_LEN);
    out->seen_at_ticks = seen_at_ticks;
    out->rssi_i8 = rssi_i8;
    out->transport = transport;
    out->flags = avatar->flags;
    for (uint8_t i = 0U; i < SP_LIMIT_TOP_GENRES; ++i) {
        out->chart_summary[i] = (avatar->flags & SP_LIMIT_CONSENT_TOP_GENRES) != 0U
                                    ? avatar->top_genres[i] : 0U;
    }
}

void sp_engine_init(sp_engine_t *engine) {
    if (engine != NULL) {
        memset(engine, 0, sizeof(*engine));
        engine->state = SP_STATE_IDLE;
    }
}

sp_refusal_t sp_engine_merge(sp_engine_t *engine, const sp_encounter_t *incoming) {
    if (engine == NULL || incoming == NULL || incoming->transport == SP_TRANSPORT_NONE ||
        incoming->transport > SP_TRANSPORT_OFFLINE_FILE) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    for (uint16_t i = 0U; i < engine->encounter_count; ++i) {
        sp_encounter_t *existing = &engine->encounters[i];
        if (memcmp(existing->peer_pubkey_hash, incoming->peer_pubkey_hash,
                   SP_LIMIT_DIGEST_LEN) == 0 &&
            memcmp(existing->avatar_digest, incoming->avatar_digest,
                   SP_LIMIT_DIGEST_LEN) == 0 &&
            existing->transport == incoming->transport) {
            if (incoming->seen_at_ticks < existing->seen_at_ticks) {
                return SP_REFUSAL_REPLAY_REJECTED;
            }
            if (incoming->seen_at_ticks == existing->seen_at_ticks) {
                if (incoming->flags == existing->flags ||
                    (existing->flags & incoming->flags) != existing->flags) {
                    return SP_REFUSAL_REPLAY_REJECTED;
                }
                /* Strictly higher consent at the same tick: highest-consent
                 * version wins, latest seen_at_ticks is unchanged. */
                existing->flags = incoming->flags;
                existing->rssi_i8 = incoming->rssi_i8;
                memcpy(existing->chart_summary, incoming->chart_summary, SP_LIMIT_TOP_GENRES);
                return SP_REFUSAL_NONE;
            }
            /* Newer observation: keep latest seen_at_ticks and honour consent
             * revocation by recomputing the summary from the new packet. */
            existing->seen_at_ticks = incoming->seen_at_ticks;
            existing->rssi_i8 = incoming->rssi_i8;
            existing->flags = incoming->flags;
            memcpy(existing->chart_summary, incoming->chart_summary, SP_LIMIT_TOP_GENRES);
            return SP_REFUSAL_NONE;
        }
    }
    if (engine->encounter_count >= SP_LIMIT_ENCOUNTER_CAPACITY) {
        return SP_REFUSAL_STORE_FULL;
    }
    engine->encounters[engine->encounter_count++] = *incoming;
    return SP_REFUSAL_NONE;
}

static void emit(sp_refusal_t *refusals, uint16_t cap, uint16_t *count, sp_refusal_t r) {
    if (refusals != NULL && *count < cap) {
        refusals[*count] = r;
    }
    ++*count;
}

static sp_refusal_t finish(sp_engine_t *engine, sp_refusal_t primary, uint16_t *count) {
    engine->last_refusal = (uint8_t)primary;
    engine->refusal_count = (uint8_t)(*count > 255U ? 255U : *count);
    engine->state = primary == SP_REFUSAL_NONE ? SP_STATE_ENCOUNTERED : SP_STATE_REFUSED;
    return primary;
}

sp_refusal_t sp_engine_step(sp_engine_t *engine, const sp_event_t *event,
                            sp_refusal_t *refusals, uint16_t cap, uint16_t *count) {
    if (engine == NULL || event == NULL || count == NULL || cap > SP_LIMIT_REFUSAL_QUEUE_MAX ||
        (cap > 0U && refusals == NULL)) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    *count = 0U;

    if (event->type == SP_EVT_RESET) {
        sp_engine_init(engine);
        emit(refusals, cap, count, SP_REFUSAL_NONE);
        engine->last_refusal = SP_REFUSAL_NONE;
        engine->refusal_count = 1U;
        engine->state = SP_STATE_IDLE;
        return SP_REFUSAL_NONE;
    }
    if (event->type == SP_EVT_PAWR_REQUEST) {
        emit(refusals, cap, count, SP_REFUSAL_PAWR_TRANSPORT_UNSUPPORTED);
        return finish(engine, SP_REFUSAL_PAWR_TRANSPORT_UNSUPPORTED, count);
    }
    if (event->type == SP_EVT_CHUNK_RX) {
        if (event->payload_len < SP_LIMIT_CHUNK_HEADER ||
            event->payload_len > SP_LIMIT_SUBEVENT_MAX) {
            emit(refusals, cap, count, SP_REFUSAL_MALFORMED_PACKET);
            return finish(engine, SP_REFUSAL_MALFORMED_PACKET, count);
        }
        sp_chunk_t chunk;
        sp_refusal_t refusal = sp_chunk_parse(event->payload, (uint8_t)event->payload_len,
                                              &chunk);
        if (refusal != SP_REFUSAL_NONE) {
            emit(refusals, cap, count, refusal);
            return finish(engine, refusal, count);
        }
        sp_avatar_profile_t avatar;
        uint8_t completed = 0U;
        refusal = sp_reassembler_feed(&engine->rx, &chunk, event->transport, &avatar,
                                      &completed);
        if (refusal == SP_REFUSAL_PARTIAL_PROFILE) {
            /* Legacy chunk-0-only fallback: record an identity-only partial
             * encounter while surfacing refusal 6. Never promote to complete. */
            sp_encounter_t partial;
            sp_encounter_from_avatar(&avatar, event->transport, event->seen_at_ticks,
                                     event->rssi_i8, &partial);
            const sp_refusal_t merged = sp_engine_merge(engine, &partial);
            emit(refusals, cap, count, refusal);
            if (merged != SP_REFUSAL_NONE) {
                emit(refusals, cap, count, merged);
            }
            return finish(engine, refusal, count);
        }
        if (refusal != SP_REFUSAL_NONE) {
            emit(refusals, cap, count, refusal);
            return finish(engine, refusal, count);
        }
        if (completed == 0U) {
            engine->state = SP_STATE_ASSEMBLING;
            engine->last_refusal = SP_REFUSAL_NONE;
            emit(refusals, cap, count, SP_REFUSAL_NONE);
            engine->refusal_count = 1U;
            return SP_REFUSAL_NONE;
        }
        sp_encounter_t encounter;
        sp_encounter_from_avatar(&avatar, event->transport, event->seen_at_ticks,
                                 event->rssi_i8, &encounter);
        const sp_refusal_t merged = sp_engine_merge(engine, &encounter);
        emit(refusals, cap, count, merged);
        return finish(engine, merged, count);
    }
    if (event->type == SP_EVT_AVATAR_RX || event->type == SP_EVT_OFFLINE_BUNDLE_RX) {
        if (event->transport == SP_TRANSPORT_NONE ||
            event->transport > SP_TRANSPORT_OFFLINE_FILE) {
            emit(refusals, cap, count, SP_REFUSAL_BAD_ARGUMENT);
            return finish(engine, SP_REFUSAL_BAD_ARGUMENT, count);
        }
        sp_avatar_profile_t avatar;
        sp_refusal_t refusal = sp_avatar_decode(event->payload, event->payload_len, &avatar);
        if (refusal != SP_REFUSAL_NONE) {
            emit(refusals, cap, count, refusal);
            return finish(engine, refusal, count);
        }
        sp_encounter_t encounter;
        sp_encounter_from_avatar(&avatar, event->transport, event->seen_at_ticks,
                                 event->rssi_i8, &encounter);
        refusal = sp_engine_merge(engine, &encounter);
        emit(refusals, cap, count, refusal);
        return finish(engine, refusal, count);
    }
    emit(refusals, cap, count, SP_REFUSAL_BAD_ARGUMENT);
    return finish(engine, SP_REFUSAL_BAD_ARGUMENT, count);
}

sp_refusal_t sp_engine_last_refusal(const sp_engine_t *engine) {
    return engine == NULL ? SP_REFUSAL_BAD_ARGUMENT : (sp_refusal_t)engine->last_refusal;
}
