/* SPDX-License-Identifier: BSD-3-Clause */
#include "streetpass_pawr.h"

#include <string.h>

#define PAWR_ADV_DATA_FLAGS_LEN 3U

static bool profile_chunks(const sp_avatar_profile_t *profile, streetpass_pawr_t *p) {
    sp_chunk_t chunks[SP_LIMIT_CHUNK_COUNT_MAX];
    uint16_t count = 0U;
    if (streetpass_adapter_encode_chunks(profile, chunks, SP_LIMIT_CHUNK_COUNT_MAX, &count) !=
        SP_REFUSAL_NONE) {
        return false;
    }
    if (count == 0U || count > STREETPASS_PAWR_MAX_OWN_CHUNKS) {
        return false;
    }
    memset(p->own_chunks, 0, sizeof(p->own_chunks));
    memset(p->own_chunk_len, 0, sizeof(p->own_chunk_len));
    for (uint16_t i = 0U; i < count; ++i) {
        uint8_t len = 0U;
        if (sp_chunk_serialize(&chunks[i], p->own_chunks[i], &len) != SP_REFUSAL_NONE ||
            len == 0U || len > SP_LIMIT_SUBEVENT_MAX) {
            return false;
        }
        p->own_chunk_len[i] = len;
    }
    p->own_chunk_count = (uint8_t)count;
    return true;
}

void streetpass_pawr_default_config(streetpass_pawr_config_t *cfg) {
    if (cfg == NULL) {
        return;
    }
    memset(cfg, 0, sizeof(*cfg));
    cfg->adv_handle = 0U;
    cfg->adv_sid = 1U;
    cfg->num_subevents = STREETPASS_PAWR_MAX_OWN_CHUNKS;
    cfg->subevent_interval = 240U;   /* 300 ms (1.25 ms units): must exceed the
                                      * 250 ms BLE housekeeping poll so each
                                      * Subevent Data Request is answered before
                                      * the controller advances to the next. */
    cfg->response_slot_delay = 1U;   /* 1.25 ms */
    cfg->response_slot_spacing = 2U; /* 0.25 ms */
    cfg->num_response_slots = 4U;
    cfg->own_address_type = 0U;
    cfg->secondary_phy = 2U;      /* LE 2M */
    cfg->ext_interval_min = 160U; /* 100 ms (0.625 ms units) */
    cfg->ext_interval_max = 160U;
    /* 200 ms: eight 15 ms subevents need >= 120 ms; 160 * 1.25 ms = 200 ms. */
    cfg->periodic_interval_min = 1100U; /* 1375 ms >= 4 * 300 ms subevents */
    cfg->periodic_interval_max = 1100U;
    cfg->skip = 0U;
    cfg->sync_timeout = 1000U; /* 10 s (10 ms units) */
}

void streetpass_pawr_init(streetpass_pawr_t *p, streetpass_adapter_t *adapter,
                          const streetpass_pawr_ops_t *ops) {
    if (p == NULL) {
        return;
    }
    memset(p, 0, sizeof(*p));
    p->adapter = adapter;
    p->ops = ops;
    p->last_refusal = SP_REFUSAL_NONE;
    if (adapter != NULL) {
        streetpass_adapter_set_pawr_available(adapter, true);
    }
}

void streetpass_pawr_deinit(streetpass_pawr_t *p) {
    if (p == NULL) {
        return;
    }
    if (p->adapter != NULL) {
        streetpass_adapter_set_pawr_available(p->adapter, false);
    }
    p->mode = STREETPASS_PAWR_IDLE;
    p->synced = false;
}

mini_ble_err_t streetpass_pawr_broadcast_start(streetpass_pawr_t *p,
                                               const sp_avatar_profile_t *profile,
                                               const streetpass_pawr_config_t *cfg) {
    if (p == NULL || profile == NULL || cfg == NULL || p->adapter == NULL || p->ops == NULL ||
        p->ops->advertise_start == NULL || p->ops->set_subevent_data == NULL) {
        return MINI_BLE_ERR_PARAM;
    }
    streetpass_pawr_config_t local = *cfg;
    if (!profile_chunks(profile, p) || local.num_subevents == 0U ||
        local.num_subevents < p->own_chunk_count ||
        local.num_subevents > STREETPASS_PAWR_MAX_OWN_CHUNKS) {
        return MINI_BLE_ERR_PARAM;
    }
    if (local.num_response_slots == 0U) {
        local.num_response_slots = 4U;
    }
    /* Configure exactly as many subevents as this avatar has chunks: the
     * controller asks for data for every configured subevent, and a subevent
     * with no chunk stalls the train on that index. */
    local.num_subevents = p->own_chunk_count;
    p->cfg = local;

    mini_ble_pawr_config_t hci;
    memset(&hci, 0, sizeof(hci));
    hci.adv_handle = local.adv_handle;
    hci.adv_sid = local.adv_sid;
    hci.ext_interval_min = local.ext_interval_min;
    hci.ext_interval_max = local.ext_interval_max;
    hci.periodic_interval_min = local.periodic_interval_min;
    hci.periodic_interval_max = local.periodic_interval_max;
    hci.periodic_properties = 0U;
    hci.num_subevents = local.num_subevents;
    hci.subevent_interval = local.subevent_interval;
    hci.response_slot_delay = local.response_slot_delay;
    hci.response_slot_spacing = local.response_slot_spacing;
    hci.num_response_slots = local.num_response_slots;
    hci.own_address_type = local.own_address_type;
    hci.secondary_phy = local.secondary_phy;

    const uint8_t adv_data[PAWR_ADV_DATA_FLAGS_LEN] = {0x02U, 0x01U, 0x04U};
    const mini_ble_err_t err = p->ops->advertise_start(&hci, adv_data, sizeof(adv_data));
    if (err != MINI_BLE_OK) {
        return err;
    }
    p->mode = STREETPASS_PAWR_BROADCAST;
    p->synced = false;
    p->data_requests = 0U;
    p->responses = 0U;
    p->reports = 0U;
    p->sent = 0U;
    p->last_refusal = SP_REFUSAL_NONE;
    return MINI_BLE_OK;
}

mini_ble_err_t streetpass_pawr_broadcast_stop(streetpass_pawr_t *p) {
    if (p == NULL || p->ops == NULL || p->ops->advertise_stop == NULL) {
        return MINI_BLE_ERR_PARAM;
    }
    if (p->mode == STREETPASS_PAWR_BROADCAST) {
        const mini_ble_err_t err = p->ops->advertise_stop(p->cfg.adv_handle);
        if (err != MINI_BLE_OK) {
            return err;
        }
    }
    p->mode = STREETPASS_PAWR_IDLE;
    return MINI_BLE_OK;
}

mini_ble_err_t streetpass_pawr_scan_start(streetpass_pawr_t *p, const sp_avatar_profile_t *profile,
                                          const streetpass_pawr_config_t *cfg,
                                          const uint8_t peer_addr[6], uint8_t peer_addr_type) {
    if (p == NULL || profile == NULL || cfg == NULL || peer_addr == NULL || p->adapter == NULL ||
        p->ops == NULL || p->ops->sync_start == NULL || cfg->num_subevents == 0U ||
        cfg->num_subevents > STREETPASS_PAWR_MAX_OWN_CHUNKS) {
        return MINI_BLE_ERR_PARAM;
    }
    if (!profile_chunks(profile, p)) {
        return MINI_BLE_ERR_PARAM;
    }
    p->cfg = *cfg;
    uint8_t subevents[STREETPASS_PAWR_MAX_OWN_CHUNKS];
    for (uint8_t i = 0U; i < cfg->num_subevents; ++i) {
        subevents[i] = i;
    }
    const mini_ble_err_t err =
        p->ops->sync_start(0U, cfg->adv_sid, peer_addr_type, peer_addr, cfg->skip,
                           cfg->sync_timeout, 0U, subevents, cfg->num_subevents);
    if (err != MINI_BLE_OK) {
        return err;
    }
    p->mode = STREETPASS_PAWR_SCAN;
    p->synced = false;
    p->sync_handle = 0U;
    p->data_requests = 0U;
    p->responses = 0U;
    p->reports = 0U;
    p->sent = 0U;
    p->last_refusal = SP_REFUSAL_NONE;
    return MINI_BLE_OK;
}

mini_ble_err_t streetpass_pawr_scan_stop(streetpass_pawr_t *p) {
    if (p == NULL || p->ops == NULL || p->ops->sync_stop == NULL) {
        return MINI_BLE_ERR_PARAM;
    }
    if (p->mode == STREETPASS_PAWR_SCAN && p->synced) {
        const mini_ble_err_t err = p->ops->sync_stop(p->sync_handle);
        if (err != MINI_BLE_OK) {
            return err;
        }
    }
    p->mode = STREETPASS_PAWR_IDLE;
    p->synced = false;
    p->sync_handle = 0U;
    return MINI_BLE_OK;
}

static mini_ble_err_t deliver(streetpass_pawr_t *p, const mini_ble_evt_t *evt) {
    sp_refusal_t refusals[SP_LIMIT_REFUSAL_QUEUE_MAX];
    uint16_t count = 0U;
    p->last_refusal = streetpass_adapter_submit(
        p->adapter, evt->value, evt->value_len, SP_TRANSPORT_PAW_R, evt->pawr_event_counter,
        evt->pawr_rssi, refusals, SP_LIMIT_REFUSAL_QUEUE_MAX, &count);
    return MINI_BLE_OK;
}

mini_ble_err_t streetpass_pawr_on_event(streetpass_pawr_t *p, const mini_ble_evt_t *evt) {
    if (p == NULL || evt == NULL) {
        return MINI_BLE_ERR_PARAM;
    }
    switch (evt->type) {
    case MINI_BLE_EVT_PAWR_DATA_REQUEST: {
        if (p->mode != STREETPASS_PAWR_BROADCAST || p->ops == NULL ||
            p->ops->set_subevent_data == NULL) {
            return MINI_BLE_OK;
        }
        mini_ble_pawr_subevent_t entries[STREETPASS_PAWR_MAX_OWN_CHUNKS];
        uint8_t n = 0U;
        const uint16_t start = evt->pawr_subevent_start;
        const uint16_t count = evt->pawr_subevent_count;
        for (uint16_t i = 0U; i < count && i < STREETPASS_PAWR_MAX_OWN_CHUNKS; ++i) {
            const uint16_t idx = (uint16_t)(start + i);
            if (idx >= p->own_chunk_count || idx >= p->cfg.num_subevents) {
                continue;
            }
            entries[n].subevent = (uint8_t)idx;
            entries[n].response_slot_start = 0U;
            entries[n].response_slot_count = p->cfg.num_response_slots;
            entries[n].data_len = p->own_chunk_len[idx];
            entries[n].data = p->own_chunks[idx];
            ++n;
        }
        if (n > 0U) {
            const mini_ble_err_t err = p->ops->set_subevent_data(p->cfg.adv_handle, n, entries);
            if (err != MINI_BLE_OK) {
                return err;
            }
        }
        ++p->data_requests;
        return MINI_BLE_OK;
    }
    case MINI_BLE_EVT_PAWR_RESPONSE:
        if (p->mode != STREETPASS_PAWR_BROADCAST) {
            return MINI_BLE_OK;
        }
        ++p->responses;
        return deliver(p, evt);
    case MINI_BLE_EVT_PAWR_SYNC_ESTABLISHED:
        if (p->mode != STREETPASS_PAWR_SCAN) {
            return MINI_BLE_OK;
        }
        if (evt->status == 0U) {
            p->synced = true;
            p->sync_handle = evt->pawr_sync_handle;
        }
        return MINI_BLE_OK;
    case MINI_BLE_EVT_PAWR_REPORT:
        if (p->mode != STREETPASS_PAWR_SCAN || !p->synced) {
            return MINI_BLE_OK;
        }
        ++p->reports;
        (void)deliver(p, evt);
        if (p->own_chunk_count > 0U && p->ops != NULL && p->ops->respond != NULL) {
            const uint8_t idx = (uint8_t)(evt->pawr_subevent % p->own_chunk_count);
            const mini_ble_err_t err =
                p->ops->respond(p->sync_handle, evt->pawr_event_counter, evt->pawr_subevent,
                                evt->pawr_subevent, 0U, p->own_chunks[idx], p->own_chunk_len[idx]);
            if (err != MINI_BLE_OK) {
                return err;
            }
            ++p->sent;
        }
        return MINI_BLE_OK;
    case MINI_BLE_EVT_PAWR_SYNC_LOST:
        p->synced = false;
        p->sync_handle = 0U;
        return MINI_BLE_OK;
    default:
        return MINI_BLE_OK;
    }
}
