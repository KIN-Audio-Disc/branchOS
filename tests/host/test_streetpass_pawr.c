/* SPDX-License-Identifier: BSD-3-Clause */
/* Host proof for the StreetPass PAwR transport core (src/streetpass_pawr.c):
 * fake miniBLE ops assert the HCI-facing calls for broadcaster and scanner,
 * and the portable encounter state machine sees a complete Avatar on
 * transport=1 (SP_TRANSPORT_PAW_R). No RF/HIL claim. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "streetpass_pawr.h"

static mini_ble_pawr_config_t s_adv_cfg;
static uint8_t s_adv_data[64];
static uint8_t s_adv_len;
static int s_adv_start_calls;
static int s_adv_stop_calls;
static uint8_t s_stop_handle;

static uint8_t s_se_count;
static mini_ble_pawr_subevent_t s_se[STREETPASS_PAWR_MAX_OWN_CHUNKS];
static uint8_t s_se_data[STREETPASS_PAWR_MAX_OWN_CHUNKS][SP_LIMIT_SUBEVENT_MAX];
static uint8_t s_se_handle;
static int s_set_se_calls;

static uint8_t s_sync_options, s_sync_sid, s_sync_addr_type;
static uint8_t s_sync_addr[6];
static uint16_t s_sync_skip, s_sync_timeout, s_sync_props;
static uint8_t s_sync_subevents[128];
static uint8_t s_sync_num_subevents;
static int s_sync_start_calls;
static int s_sync_stop_calls;
static uint16_t s_sync_stop_handle;

static uint16_t s_resp_sync_handle, s_resp_request_event;
static uint8_t s_resp_req_sub, s_resp_rsp_sub, s_resp_slot;
static uint8_t s_resp_data[SP_LIMIT_SUBEVENT_MAX];
static uint8_t s_resp_len;
static int s_respond_calls;

static mini_ble_err_t fake_advertise_start(const mini_ble_pawr_config_t *cfg, const uint8_t *data,
                                           uint8_t len) {
    s_adv_cfg = *cfg;
    s_adv_len = len;
    memcpy(s_adv_data, data, len);
    s_adv_start_calls++;
    return MINI_BLE_OK;
}

static mini_ble_err_t fake_advertise_stop(uint8_t adv_handle) {
    s_adv_stop_calls++;
    s_stop_handle = adv_handle;
    return MINI_BLE_OK;
}

static mini_ble_err_t fake_set_subevent_data(uint8_t adv_handle, uint8_t num_subevents,
                                             const mini_ble_pawr_subevent_t *entries) {
    s_set_se_calls++;
    s_se_handle = adv_handle;
    s_se_count = num_subevents;
    for (uint8_t i = 0; i < num_subevents && i < STREETPASS_PAWR_MAX_OWN_CHUNKS; i++) {
        s_se[i] = entries[i];
        memcpy(s_se_data[i], entries[i].data, entries[i].data_len);
        s_se[i].data = s_se_data[i];
    }
    return MINI_BLE_OK;
}

static mini_ble_err_t fake_sync_start(uint8_t options, uint8_t adv_sid, uint8_t adv_addr_type,
                                      const uint8_t *adv_addr, uint16_t skip, uint16_t sync_timeout,
                                      uint16_t per_adv_properties, const uint8_t *subevents,
                                      uint8_t num_subevents) {
    s_sync_start_calls++;
    s_sync_options = options;
    s_sync_sid = adv_sid;
    s_sync_addr_type = adv_addr_type;
    memcpy(s_sync_addr, adv_addr, 6);
    s_sync_skip = skip;
    s_sync_timeout = sync_timeout;
    s_sync_props = per_adv_properties;
    s_sync_num_subevents = num_subevents;
    memcpy(s_sync_subevents, subevents, num_subevents);
    return MINI_BLE_OK;
}

static mini_ble_err_t fake_sync_stop(uint16_t sync_handle) {
    s_sync_stop_calls++;
    s_sync_stop_handle = sync_handle;
    return MINI_BLE_OK;
}

static mini_ble_err_t fake_respond(uint16_t sync_handle, uint16_t request_event,
                                   uint8_t request_subevent, uint8_t response_subevent,
                                   uint8_t response_slot, const uint8_t *data, uint8_t data_len) {
    s_respond_calls++;
    s_resp_sync_handle = sync_handle;
    s_resp_request_event = request_event;
    s_resp_req_sub = request_subevent;
    s_resp_rsp_sub = response_subevent;
    s_resp_slot = response_slot;
    s_resp_len = data_len;
    memcpy(s_resp_data, data, data_len);
    return MINI_BLE_OK;
}

static const streetpass_pawr_ops_t s_fake_ops = {
    .advertise_start = fake_advertise_start,
    .advertise_stop = fake_advertise_stop,
    .set_subevent_data = fake_set_subevent_data,
    .sync_start = fake_sync_start,
    .sync_stop = fake_sync_stop,
    .respond = fake_respond,
};

static void make_profile(sp_avatar_profile_t *p, uint8_t tag) {
    memset(p, 0, sizeof(*p));
    p->flags =
        SP_LIMIT_CONSENT_USERNAME | SP_LIMIT_CONSENT_NOW_PLAYING | SP_LIMIT_CONSENT_TOP_GENRES;
    p->username_len = 3U;
    memcpy(p->username, "KIN", 3U);
    p->release_id = 66051U;
    p->track_no = tag;
    p->top_genres[0] = 3U;
    p->top_genres[1] = 5U;
    p->top_genres[2] = 8U;
    for (uint8_t i = 0; i < 8U; i++) {
        p->avatar_digest[i] = (uint8_t)(tag + i);
        p->pubkey_hash[i] = (uint8_t)(0x10U + i);
    }
}

static void reset_capture(void) {
    memset(&s_adv_cfg, 0, sizeof(s_adv_cfg));
    memset(s_adv_data, 0, sizeof(s_adv_data));
    s_adv_len = 0;
    s_adv_start_calls = 0;
    s_adv_stop_calls = 0;
    s_stop_handle = 0;
    s_se_count = 0;
    memset(s_se, 0, sizeof(s_se));
    memset(s_se_data, 0, sizeof(s_se_data));
    s_se_handle = 0;
    s_set_se_calls = 0;
    memset(&s_sync_options, 0, sizeof(s_sync_options));
    s_sync_start_calls = 0;
    s_sync_stop_calls = 0;
    s_sync_stop_handle = 0;
    s_respond_calls = 0;
    s_resp_len = 0;
}

static void test_binding_and_broadcast(void) {
    reset_capture();
    streetpass_adapter_t adapter;
    streetpass_adapter_init(&adapter);
    assert(streetpass_adapter_pawr_open(&adapter) == SP_REFUSAL_PAWR_TRANSPORT_UNSUPPORTED);
    streetpass_pawr_t pawr;
    streetpass_pawr_init(&pawr, &adapter, &s_fake_ops);
    assert(streetpass_adapter_pawr_open(&adapter) == SP_REFUSAL_NONE);

    sp_avatar_profile_t profile;
    make_profile(&profile, 7U);
    streetpass_pawr_config_t cfg;
    streetpass_pawr_default_config(&cfg);
    assert(streetpass_pawr_broadcast_start(&pawr, &profile, &cfg) == MINI_BLE_OK);
    assert(s_adv_start_calls == 1);
    assert(s_adv_cfg.adv_handle == cfg.adv_handle);
    assert(s_adv_cfg.adv_sid == cfg.adv_sid);
    assert(s_adv_cfg.num_subevents == pawr.own_chunk_count);
    assert(s_adv_cfg.subevent_interval == 240U);
    assert(s_adv_cfg.response_slot_spacing == 2U);
    assert(s_adv_cfg.secondary_phy == 2U);
    assert(s_adv_len == 3U && s_adv_data[0] == 0x02U && s_adv_data[2] == 0x04U);
    assert(pawr.mode == STREETPASS_PAWR_BROADCAST);
    assert(pawr.own_chunk_count >= 2U && pawr.own_chunk_count <= STREETPASS_PAWR_MAX_OWN_CHUNKS);

    /* Controller asks for subevents 0..N-1: reply with each own chunk. */
    mini_ble_evt_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.type = MINI_BLE_EVT_PAWR_DATA_REQUEST;
    evt.pawr_adv_handle = cfg.adv_handle;
    evt.pawr_subevent_start = 0U;
    evt.pawr_subevent_count = cfg.num_subevents;
    assert(streetpass_pawr_on_event(&pawr, &evt) == MINI_BLE_OK);
    assert(s_set_se_calls == 1);
    assert(s_se_handle == cfg.adv_handle);
    assert(s_se_count == pawr.own_chunk_count);
    assert(pawr.data_requests == 1U);
    for (uint8_t i = 0; i < s_se_count; i++) {
        assert(s_se[i].subevent == i);
        assert(s_se[i].response_slot_start == 0U);
        assert(s_se[i].response_slot_count == cfg.num_response_slots);
        assert(s_se[i].data_len == pawr.own_chunk_len[i]);
        assert(memcmp(s_se[i].data, pawr.own_chunks[i], s_se[i].data_len) == 0);
    }

    /* A bounded request (subevents 1..2) answers only those chunks. */
    evt.pawr_subevent_start = 1U;
    evt.pawr_subevent_count = 2U;
    assert(streetpass_pawr_on_event(&pawr, &evt) == MINI_BLE_OK);
    assert(s_set_se_calls == 2);
    assert(s_se_count == 2U);
    assert(s_se[0].subevent == 1U && s_se[1].subevent == 2U);

    /* Response slots carry a peer chunk; delivering all chunks assembles a
     * complete encounter on transport=1 (PAwR). */
    for (uint8_t i = 0; i < pawr.own_chunk_count; i++) {
        memset(&evt, 0, sizeof(evt));
        evt.type = MINI_BLE_EVT_PAWR_RESPONSE;
        evt.pawr_event_counter = (uint16_t)(10U + i);
        evt.pawr_subevent = i;
        evt.pawr_rssi = -42;
        evt.value_len = pawr.own_chunk_len[i];
        memcpy(evt.value, pawr.own_chunks[i], evt.value_len);
        assert(streetpass_pawr_on_event(&pawr, &evt) == MINI_BLE_OK);
    }
    assert(pawr.responses == pawr.own_chunk_count);
    assert(adapter.engine.encounter_count == 1U);
    assert(adapter.engine.encounters[0].transport == SP_TRANSPORT_PAW_R);
    assert(adapter.engine.encounters[0].rssi_i8 == -42);

    assert(streetpass_pawr_broadcast_stop(&pawr) == MINI_BLE_OK);
    assert(s_adv_stop_calls == 1 && s_stop_handle == cfg.adv_handle);
    assert(pawr.mode == STREETPASS_PAWR_IDLE);
    streetpass_pawr_deinit(&pawr);
    assert(streetpass_adapter_pawr_open(&adapter) == SP_REFUSAL_PAWR_TRANSPORT_UNSUPPORTED);
}

static void test_scanner_sync_and_response(void) {
    reset_capture();
    streetpass_adapter_t adapter;
    streetpass_adapter_init(&adapter);
    streetpass_pawr_t pawr;
    streetpass_pawr_init(&pawr, &adapter, &s_fake_ops);

    sp_avatar_profile_t profile;
    make_profile(&profile, 9U);
    streetpass_pawr_config_t cfg;
    streetpass_pawr_default_config(&cfg);
    cfg.num_subevents = STREETPASS_PAWR_MAX_OWN_CHUNKS;
    const uint8_t peer[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    assert(streetpass_pawr_scan_start(&pawr, &profile, &cfg, peer, 1U) == MINI_BLE_OK);
    assert(s_sync_start_calls == 1);
    assert(s_sync_options == 0U && s_sync_sid == cfg.adv_sid && s_sync_addr_type == 1U);
    assert(memcmp(s_sync_addr, peer, 6) == 0);
    assert(s_sync_skip == cfg.skip && s_sync_timeout == cfg.sync_timeout);
    assert(s_sync_props == 0U);
    assert(s_sync_num_subevents == STREETPASS_PAWR_MAX_OWN_CHUNKS);
    for (uint8_t i = 0; i < STREETPASS_PAWR_MAX_OWN_CHUNKS; i++) {
        assert(s_sync_subevents[i] == i);
    }
    assert(pawr.mode == STREETPASS_PAWR_SCAN && !pawr.synced);

    mini_ble_evt_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.type = MINI_BLE_EVT_PAWR_SYNC_ESTABLISHED;
    evt.status = 0U;
    evt.pawr_sync_handle = 0x0234U;
    assert(streetpass_pawr_on_event(&pawr, &evt) == MINI_BLE_OK);
    assert(pawr.synced && pawr.sync_handle == 0x0234U);

    /* One report per Avatar chunk; each report is answered in the matching
     * response subevent with one of our chunks. */
    assert(pawr.own_chunk_count >= 2U && pawr.own_chunk_count <= STREETPASS_PAWR_MAX_OWN_CHUNKS);
    for (uint8_t i = 0; i < pawr.own_chunk_count; i++) {
        memset(&evt, 0, sizeof(evt));
        evt.type = MINI_BLE_EVT_PAWR_REPORT;
        evt.pawr_sync_handle = 0x0234U;
        evt.pawr_event_counter = (uint16_t)(20U + i);
        evt.pawr_subevent = i;
        evt.pawr_rssi = -33;
        evt.value_len = pawr.own_chunk_len[i];
        memcpy(evt.value, pawr.own_chunks[i], evt.value_len);
        assert(streetpass_pawr_on_event(&pawr, &evt) == MINI_BLE_OK);
    }
    const uint8_t last = (uint8_t)(pawr.own_chunk_count - 1U);
    assert(pawr.reports == pawr.own_chunk_count);
    assert(pawr.sent == pawr.own_chunk_count);
    assert(s_respond_calls == (int)pawr.own_chunk_count);
    assert(s_resp_sync_handle == 0x0234U);
    assert(s_resp_request_event == (uint16_t)(20U + last));
    assert(s_resp_req_sub == last && s_resp_rsp_sub == last && s_resp_slot == 0U);
    assert(s_resp_len == pawr.own_chunk_len[last % pawr.own_chunk_count]);
    assert(adapter.engine.encounter_count == 1U);
    assert(adapter.engine.encounters[0].transport == SP_TRANSPORT_PAW_R);

    memset(&evt, 0, sizeof(evt));
    evt.type = MINI_BLE_EVT_PAWR_SYNC_LOST;
    evt.pawr_sync_handle = 0x0234U;
    assert(streetpass_pawr_on_event(&pawr, &evt) == MINI_BLE_OK);
    assert(!pawr.synced);
    assert(streetpass_pawr_scan_stop(&pawr) == MINI_BLE_OK);
    assert(pawr.mode == STREETPASS_PAWR_IDLE);
}

int main(void) {
    test_binding_and_broadcast();
    test_scanner_sync_and_response();
    printf("streetpass_pawr: broadcaster/scanner HCI surfaces + transport=1 reassembly OK\n");
    return 0;
}
