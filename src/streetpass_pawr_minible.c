/* SPDX-License-Identifier: BSD-3-Clause */
/* Concrete streetpass_pawr_ops_t binding to the installed BTDM v1.4.0 PAwR
 * HCI commands in ports/miniBLE. Host tests use fake ops and do not link this
 * object unless they exercise the real miniBLE command path. */
#include "streetpass_pawr.h"

static mini_ble_err_t op_advertise_start(const mini_ble_pawr_config_t *cfg, const uint8_t *data,
                                         uint8_t len) {
    return mini_ble_pawr_advertise_start(cfg, data, len);
}

static mini_ble_err_t op_set_subevent_data(uint8_t adv_handle, uint8_t num_subevents,
                                           const mini_ble_pawr_subevent_t *entries) {
    return mini_ble_pawr_set_subevent_data(adv_handle, num_subevents, entries);
}

static const streetpass_pawr_ops_t s_ops = {
    .advertise_start = op_advertise_start,
    .advertise_stop = mini_ble_pawr_advertise_stop,
    .set_subevent_data = op_set_subevent_data,
    .sync_start = mini_ble_pawr_sync_start,
    .sync_stop = mini_ble_pawr_sync_stop,
    .respond = mini_ble_pawr_respond,
};

const streetpass_pawr_ops_t *streetpass_pawr_minible_ops(void) {
    return &s_ops;
}
