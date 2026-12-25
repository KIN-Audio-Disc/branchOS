/* SPDX-License-Identifier: BSD-3-Clause */
/* Transport-neutral adapter over the portable kin-streetpass/1 engine.
 * No radio, HCI, pin or wire access: PaWr is accepted only when a concrete
 * binding (src/streetpass_pawr.c) marks it available; otherwise refusal 2.
 * The offline file path (transport=3) needs no binding. */
#include "streetpass_adapter.h"

#include <string.h>

#define SP_JSON_KEY "\"streetpass_avatar_hex\""

void streetpass_adapter_init(streetpass_adapter_t *adapter) {
    if (adapter == NULL) {
        return;
    }
    memset(adapter, 0, sizeof(*adapter));
    sp_engine_init(&adapter->engine);
    sp_store_init(&adapter->store);
    adapter->last_refusal = SP_REFUSAL_NONE;
}

void streetpass_adapter_set_pawr_available(streetpass_adapter_t *adapter, bool available) {
    if (adapter != NULL) {
        adapter->pawr_available = available;
    }
}

sp_refusal_t streetpass_adapter_pawr_open(streetpass_adapter_t *adapter) {
    if (adapter == NULL) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    if (!adapter->pawr_available) {
        adapter->last_refusal = SP_REFUSAL_PAWR_TRANSPORT_UNSUPPORTED;
        return SP_REFUSAL_PAWR_TRANSPORT_UNSUPPORTED;
    }
    adapter->last_refusal = SP_REFUSAL_NONE;
    return SP_REFUSAL_NONE;
}

sp_refusal_t streetpass_adapter_encode_avatar(const sp_avatar_profile_t *profile, uint8_t *frame,
                                              uint16_t cap, uint16_t *len) {
    return sp_avatar_encode(profile, frame, cap, len);
}

sp_refusal_t streetpass_adapter_decode_avatar(const uint8_t *frame, uint16_t len,
                                              sp_avatar_profile_t *out) {
    return sp_avatar_decode(frame, len, out);
}

sp_refusal_t streetpass_adapter_encode_chunks(const sp_avatar_profile_t *profile,
                                              sp_chunk_t *chunks, uint16_t cap, uint16_t *count) {
    if (profile == NULL || chunks == NULL || count == NULL) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    uint8_t frame[SP_LIMIT_FRAME_MAX];
    uint16_t frame_len = 0U;
    const sp_refusal_t encoded = sp_avatar_encode(profile, frame, sizeof(frame), &frame_len);
    if (encoded != SP_REFUSAL_NONE) {
        return encoded;
    }
    return sp_fragment_avatar(frame, frame_len, profile->pubkey_hash, profile->avatar_digest,
                              chunks, cap, count);
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

/* Extract "streetpass_avatar_hex": "<hex>" from a user.delta.json slice.
 * No JSON parser, no new metadata, no PII logged. Returns NONE with
 * *key_found=true on a good hex frame, MALFORMED_PACKET with *key_found=true
 * when the key is present but broken, or NONE with *key_found=false when the
 * key is absent. */
static sp_refusal_t extract_json_avatar(const uint8_t *bundle, uint16_t len, uint8_t *frame,
                                        uint16_t cap, uint16_t *frame_len, bool *key_found) {
    *key_found = false;
    const size_t key_len = sizeof(SP_JSON_KEY) - 1U;
    if (bundle == NULL || len < key_len) {
        return SP_REFUSAL_MALFORMED_PACKET;
    }
    for (uint16_t at = 0U; (uint16_t)(at + key_len) <= len; ++at) {
        if (memcmp(bundle + at, SP_JSON_KEY, key_len) != 0) {
            continue;
        }
        *key_found = true;
        uint16_t cursor = (uint16_t)(at + key_len);
        while (cursor < len && bundle[cursor] != ':') {
            ++cursor;
        }
        if (cursor >= len) {
            return SP_REFUSAL_MALFORMED_PACKET;
        }
        ++cursor;
        while (cursor < len && bundle[cursor] != '"') {
            ++cursor;
        }
        if (cursor >= len) {
            return SP_REFUSAL_MALFORMED_PACKET;
        }
        ++cursor;
        uint16_t out_len = 0U;
        int high = -1;
        while (cursor < len && bundle[cursor] != '"') {
            const int nibble = hex_nibble((char)bundle[cursor]);
            if (nibble < 0) {
                return SP_REFUSAL_MALFORMED_PACKET;
            }
            if (high < 0) {
                high = nibble;
            } else {
                if (out_len >= cap) {
                    return SP_REFUSAL_MALFORMED_PACKET;
                }
                frame[out_len++] = (uint8_t)((high << 4) | nibble);
                high = -1;
            }
            ++cursor;
        }
        if (cursor >= len || high >= 0 || out_len == 0U) {
            return SP_REFUSAL_MALFORMED_PACKET;
        }
        *frame_len = out_len;
        return SP_REFUSAL_NONE;
    }
    return SP_REFUSAL_NONE;
}

bool streetpass_adapter_is_offline_frame(const uint8_t *bundle, uint16_t len, uint8_t *frame,
                                         uint16_t cap, uint16_t *frame_len) {
    if (bundle == NULL || frame == NULL || frame_len == NULL || len == 0U) {
        return false;
    }
    bool key_found = false;
    const sp_refusal_t extracted =
        extract_json_avatar(bundle, len, frame, cap, frame_len, &key_found);
    if (key_found) {
        return extracted == SP_REFUSAL_NONE;
    }
    /* Raw COBS Avatar frame bytes: validated by the engine on delivery. */
    if (len > cap) {
        return false;
    }
    memcpy(frame, bundle, len);
    *frame_len = len;
    return true;
}

sp_refusal_t streetpass_adapter_submit(streetpass_adapter_t *adapter, const uint8_t *bytes,
                                       uint16_t len, uint8_t transport, uint32_t seen_at_ticks,
                                       int8_t rssi_i8, sp_refusal_t *refusals, uint16_t cap,
                                       uint16_t *count) {
    if (adapter == NULL || count == NULL || cap > SP_LIMIT_REFUSAL_QUEUE_MAX ||
        (cap > 0U && refusals == NULL)) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    sp_refusal_t primary = SP_REFUSAL_NONE;
    bool short_circuit = false;
    if (transport == SP_TRANSPORT_PAW_R && !adapter->pawr_available) {
        primary = SP_REFUSAL_PAWR_TRANSPORT_UNSUPPORTED;
        short_circuit = true;
    } else if (transport == SP_TRANSPORT_NONE || transport > SP_TRANSPORT_OFFLINE_FILE ||
               bytes == NULL || len == 0U) {
        primary = SP_REFUSAL_BAD_ARGUMENT;
        short_circuit = true;
    } else {
        sp_event_t event;
        memset(&event, 0, sizeof(event));
        event.transport = transport;
        event.seen_at_ticks = seen_at_ticks;
        event.rssi_i8 = rssi_i8;
        sp_chunk_t probe;
        if (transport == SP_TRANSPORT_OFFLINE_FILE) {
            event.type = SP_EVT_OFFLINE_BUNDLE_RX;
        } else if (len <= SP_LIMIT_SUBEVENT_MAX &&
                   sp_chunk_parse(bytes, (uint8_t)len, &probe) == SP_REFUSAL_NONE) {
            event.type = SP_EVT_CHUNK_RX;
        } else {
            event.type = SP_EVT_AVATAR_RX;
        }
        if ((event.type == SP_EVT_CHUNK_RX && len > SP_LIMIT_SUBEVENT_MAX) ||
            (event.type != SP_EVT_CHUNK_RX && len > SP_LIMIT_FRAME_MAX)) {
            primary = SP_REFUSAL_MALFORMED_PACKET;
            short_circuit = true;
        } else {
            event.payload_len = len;
            memcpy(event.payload, bytes, len);
            primary = sp_engine_step(&adapter->engine, &event, refusals, cap, count);
        }
    }
    /* Every refusal is surfaced in refusals[], never swallowed. */
    if (short_circuit) {
        *count = 0U;
        if (cap > 0U && refusals != NULL) {
            refusals[0] = primary;
            *count = 1U;
        }
    }
    adapter->last_refusal = primary;
    return primary;
}

sp_refusal_t streetpass_adapter_offline_file_deliver(streetpass_adapter_t *adapter,
                                                     const uint8_t *bundle, uint16_t len,
                                                     uint32_t seen_at_ticks, int8_t rssi_i8,
                                                     sp_refusal_t *refusals, uint16_t cap,
                                                     uint16_t *count) {
    if (adapter == NULL || bundle == NULL || count == NULL || len == 0U) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    uint8_t frame[SP_LIMIT_FRAME_MAX];
    uint16_t frame_len = 0U;
    bool key_found = false;
    const sp_refusal_t extracted =
        extract_json_avatar(bundle, len, frame, sizeof(frame), &frame_len, &key_found);
    if (key_found && extracted != SP_REFUSAL_NONE) {
        adapter->last_refusal = extracted;
        if (count != NULL && cap > 0U) {
            refusals[0] = extracted;
            *count = 1U;
        }
        return extracted;
    }
    if (!key_found &&
        !streetpass_adapter_is_offline_frame(bundle, len, frame, sizeof(frame), &frame_len)) {
        adapter->last_refusal = SP_REFUSAL_MALFORMED_PACKET;
        if (count != NULL && cap > 0U) {
            refusals[0] = SP_REFUSAL_MALFORMED_PACKET;
            *count = 1U;
        }
        return SP_REFUSAL_MALFORMED_PACKET;
    }
    /* Extraction never overrides a refusal from the state machine. */
    return streetpass_adapter_submit(adapter, frame, frame_len, SP_TRANSPORT_OFFLINE_FILE,
                                     seen_at_ticks, rssi_i8, refusals, cap, count);
}

sp_refusal_t streetpass_adapter_commit(streetpass_adapter_t *adapter, uint32_t *generation_out) {
    if (adapter == NULL || generation_out == NULL) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    if (adapter->engine.encounter_count > SP_LIMIT_ENCOUNTER_CAPACITY) {
        adapter->last_refusal = SP_REFUSAL_STORE_FULL;
        return SP_REFUSAL_STORE_FULL;
    }
    uint32_t generation = 0U;
    const sp_refusal_t refusal = sp_store_commit_guarded(
        &adapter->store, adapter->engine.encounters, adapter->engine.encounter_count,
        adapter->seen_generation, &generation);
    adapter->last_refusal = refusal;
    if (refusal == SP_REFUSAL_NONE) {
        adapter->seen_generation = generation;
        *generation_out = generation;
    }
    return refusal;
}

sp_refusal_t streetpass_adapter_load(streetpass_adapter_t *adapter, uint32_t *generation_out) {
    if (adapter == NULL || generation_out == NULL) {
        return SP_REFUSAL_BAD_ARGUMENT;
    }
    sp_encounter_t records[SP_LIMIT_ENCOUNTER_CAPACITY];
    uint16_t count = 0U;
    uint32_t generation = 0U;
    const sp_refusal_t loaded =
        sp_store_load(&adapter->store, records, SP_LIMIT_ENCOUNTER_CAPACITY, &count, &generation);
    adapter->last_refusal = loaded;
    if (loaded != SP_REFUSAL_NONE) {
        return loaded;
    }
    for (uint16_t i = 0U; i < count; ++i) {
        const sp_refusal_t merged = sp_engine_merge(&adapter->engine, &records[i]);
        if (merged != SP_REFUSAL_NONE) {
            adapter->last_refusal = merged;
            return merged;
        }
    }
    adapter->seen_generation = generation;
    *generation_out = generation;
    return SP_REFUSAL_NONE;
}

sp_refusal_t streetpass_adapter_last_refusal(const streetpass_adapter_t *adapter) {
    return adapter == NULL ? SP_REFUSAL_BAD_ARGUMENT : adapter->last_refusal;
}

const char *streetpass_adapter_refusal_name(sp_refusal_t refusal) {
    return sp_refusal_name(refusal);
}

const char *streetpass_adapter_transport_name(uint8_t transport) {
    return sp_transport_name((sp_transport_t)transport);
}
