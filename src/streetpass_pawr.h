/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * branchOS StreetPass PAwR transport (BLE 5.4 Periodic Advertising with
 * Responses) over a small injectable ops table.
 *
 * The core is host-testable and radio-free: it encodes the local Avatar into
 * kin-streetpass/1 chunks, runs a PAwR broadcaster (subevent data answers) or
 * scanner (sync + response slot), and feeds received bytes into the portable
 * encounter state machine through streetpass_adapter_submit(transport=1).
 * src/streetpass_pawr_minible.c is the concrete miniBLE binding; tests inject
 * fake ops and assert exact HCI-facing calls.
 */
#ifndef AP510_STREETPASS_PAWR_H
#define AP510_STREETPASS_PAWR_H

#include <stdbool.h>
#include <stdint.h>

#include "miniBLE.h"
#include "streetpass_adapter.h"

#ifdef __cplusplus
extern "C" {
#endif

#define STREETPASS_PAWR_MAX_OWN_CHUNKS SP_LIMIT_CHUNK_COUNT_MAX

typedef struct {
    uint8_t adv_handle;
    uint8_t adv_sid;
    uint8_t num_subevents;
    uint8_t subevent_interval;
    uint8_t response_slot_delay;
    uint8_t response_slot_spacing;
    uint8_t num_response_slots;
    uint8_t own_address_type;
    uint8_t secondary_phy;
    uint16_t ext_interval_min; /* 0.625 ms units */
    uint16_t ext_interval_max;
    uint16_t periodic_interval_min; /* 1.25 ms units */
    uint16_t periodic_interval_max;
    uint16_t skip;
    uint16_t sync_timeout;
} streetpass_pawr_config_t;

typedef struct {
    mini_ble_err_t (*advertise_start)(const mini_ble_pawr_config_t *cfg, const uint8_t *adv_data,
                                      uint8_t adv_len);
    mini_ble_err_t (*advertise_stop)(uint8_t adv_handle);
    mini_ble_err_t (*set_subevent_data)(uint8_t adv_handle, uint8_t num_subevents,
                                        const mini_ble_pawr_subevent_t *entries);
    mini_ble_err_t (*sync_start)(uint8_t options, uint8_t adv_sid, uint8_t adv_addr_type,
                                 const uint8_t *adv_addr, uint16_t skip, uint16_t sync_timeout,
                                 uint16_t per_adv_properties, const uint8_t *subevents,
                                 uint8_t num_subevents);
    mini_ble_err_t (*sync_stop)(uint16_t sync_handle);
    mini_ble_err_t (*respond)(uint16_t sync_handle, uint16_t request_event,
                              uint8_t request_subevent, uint8_t response_subevent,
                              uint8_t response_slot, const uint8_t *data, uint8_t data_len);
} streetpass_pawr_ops_t;

typedef enum {
    STREETPASS_PAWR_IDLE = 0,
    STREETPASS_PAWR_BROADCAST = 1,
    STREETPASS_PAWR_SCAN = 2,
} streetpass_pawr_mode_t;

typedef struct {
    streetpass_adapter_t *adapter;
    const streetpass_pawr_ops_t *ops;
    streetpass_pawr_mode_t mode;
    streetpass_pawr_config_t cfg;
    uint8_t own_chunks[STREETPASS_PAWR_MAX_OWN_CHUNKS][SP_LIMIT_SUBEVENT_MAX];
    uint8_t own_chunk_len[STREETPASS_PAWR_MAX_OWN_CHUNKS];
    uint8_t own_chunk_count;
    bool synced;
    uint16_t sync_handle;
    uint16_t data_requests;
    uint16_t responses;
    uint16_t reports;
    uint16_t sent;
    sp_refusal_t last_refusal;
} streetpass_pawr_t;

void streetpass_pawr_default_config(streetpass_pawr_config_t *cfg);

/* Bind the transport to an adapter and ops table. Marks PaWr available on the
 * adapter; streetpass_pawr_deinit clears the binding. */
void streetpass_pawr_init(streetpass_pawr_t *p, streetpass_adapter_t *adapter,
                          const streetpass_pawr_ops_t *ops);
void streetpass_pawr_deinit(streetpass_pawr_t *p);

/* Broadcaster: advertise the local Avatar chunks in PAwR subevents and answer
 * MINI_BLE_EVT_PAWR_DATA_REQUEST. */
mini_ble_err_t streetpass_pawr_broadcast_start(streetpass_pawr_t *p,
                                               const sp_avatar_profile_t *profile,
                                               const streetpass_pawr_config_t *cfg);
mini_ble_err_t streetpass_pawr_broadcast_stop(streetpass_pawr_t *p);

/* Scanner: sync to a peer's PAwR train, receive subevent reports, and answer
 * one response slot with the local Avatar chunks. */
mini_ble_err_t streetpass_pawr_scan_start(streetpass_pawr_t *p, const sp_avatar_profile_t *profile,
                                          const streetpass_pawr_config_t *cfg,
                                          const uint8_t peer_addr[6], uint8_t peer_addr_type);
mini_ble_err_t streetpass_pawr_scan_stop(streetpass_pawr_t *p);

/* Feed a miniBLE PAwR event. Returns MINI_BLE_OK for handled events. */
mini_ble_err_t streetpass_pawr_on_event(streetpass_pawr_t *p, const mini_ble_evt_t *evt);

/* Concrete miniBLE ops (src/streetpass_pawr_minible.c). */
const streetpass_pawr_ops_t *streetpass_pawr_minible_ops(void);

#ifdef __cplusplus
}
#endif

#endif /* AP510_STREETPASS_PAWR_H */
