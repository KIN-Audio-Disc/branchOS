/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef HCI_MINI_H
#define HCI_MINI_H

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    uint16_t opcode;
    uint8_t  status;
    uint8_t  params[256];
    uint16_t param_len;
} hci_cmd_complete_t;

typedef void (*hci_evt_cb_t)(const uint8_t *evt, uint16_t len);
typedef void (*hci_acl_cb_t)(uint16_t conn_handle, const uint8_t *data, uint16_t len);

void   hci_mini_init(hci_evt_cb_t evt_cb);
void   hci_mini_set_evt_cb(hci_evt_cb_t cb);
void   hci_mini_set_acl_cb(hci_acl_cb_t cb);
void   hci_mini_radio_rx(const uint8_t *data, uint16_t len);

int    hci_send_cmd(uint16_t opcode, const uint8_t *params, uint16_t param_len);
int    hci_send_cmd_sync(uint16_t opcode, const uint8_t *params, uint16_t param_len,
                         hci_cmd_complete_t *rsp, uint32_t timeout_ms);

/* Controller init */
int hci_reset(void);
int hci_le_set_event_mask(const uint8_t *mask);
int hci_le_read_buffer_size(uint16_t *pkt_len, uint8_t *max_pkts);
int hci_le_set_random_addr(const uint8_t *addr);

/* Advertising */
int hci_le_set_adv_params(uint16_t interval_min, uint16_t interval_max,
                          uint8_t adv_type, uint8_t own_addr_type,
                          uint8_t peer_addr_type, const uint8_t *peer_addr,
                          uint8_t channel_map, uint8_t filter_policy);
int hci_le_set_adv_data(const uint8_t *data, uint8_t len);
int hci_le_set_scan_rsp_data(const uint8_t *data, uint8_t len);
int hci_le_set_adv_enable(bool enable);

/* Scanning */
int hci_le_set_scan_params(uint8_t scan_type, uint16_t interval, uint16_t window,
                           uint8_t own_addr_type, uint8_t filter_policy);
int hci_le_set_scan_enable(bool enable, bool filter_duplicates);

/* Connection */
int hci_le_create_conn(uint16_t interval, uint16_t window, uint8_t initiator_filter,
                       uint8_t peer_addr_type, const uint8_t *peer_addr,
                       uint8_t own_addr_type, uint16_t min_interval, uint16_t max_interval,
                       uint16_t latency, uint16_t timeout, uint16_t min_ce, uint16_t max_ce);
int hci_le_set_phy(uint16_t conn_handle, uint8_t tx_phys, uint8_t rx_phys, uint16_t phy_opts);
int hci_le_read_remote_features(uint16_t conn_handle);
int hci_le_conn_update(uint16_t conn_handle, uint16_t min_interval, uint16_t max_interval,
                       uint16_t latency, uint16_t timeout, uint16_t min_ce, uint16_t max_ce);
int hci_disconnect(uint16_t conn_handle, uint8_t reason);

/* Security */
int hci_le_rand(uint8_t *random_buf);
int hci_le_encrypt(const uint8_t *key, const uint8_t *plaintext, uint8_t *ciphertext);
int hci_le_ltk_reply(uint16_t conn_handle, const uint8_t *ltk);
int hci_le_ltk_neg_reply(uint16_t conn_handle);

/* Information */
int hci_read_local_version(uint8_t *version);
int hci_read_bd_addr(uint8_t *addr);

#endif
