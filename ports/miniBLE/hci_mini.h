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

/* =====================================================================
 * ISO (LE Audio: CIS unicast + BIG broadcast)
 *
 * The opcodes below are the BTDM v1.4.0 controller's HOST HCI opcodes,
 * verified against its host-facing HCI command dispatch table
 * (hci_cmd_handler @ 0x20f74 linear-scans hci_cmd_handler_table @
 * 0x5bca8, 89 x {opcode u16, pad, handler|1}): le_set_cig_params 0x204B,
 * le_create_cis 0x204D, le_create_bis 0x2051, le_setup_iso_data_path
 * 0x2052, le_remove_iso_data_path 0x2053, le_read_iso_tx_sync 0x204A,
 * le_read_iso_link_quality 0x2059.
 *
 * WARNING: the 0x2060–0x206F range is the controller's ISO/system table
 * (0x5ce50 slot dispatch / RAM system requests — a DIFFERENT dispatch
 * path from host HCI): 0x2068 le_create_big, 0x2069 le_setup_big,
 * 0x206A le_terminate_big, 0x206B le_big_sync_create, 0x206C
 * radio_system_request_handler, 0x206E le_big_terminate_sync, 0x206F
 * le_request_peer_sca. Those are NOT host HCI opcodes and must NOT be
 * sent by the host stack via hci_send_cmd()/hci_send_cmd_sync().
 * This CEVA/RW controller does NOT use the Core Spec standard opcodes
 * (LE Set CIG Parameters = 0x2062, LE Create CIS = 0x2064, LE Create
 * BIG = 0x2068...), and the vendored Cordio hci_defs.h OCF numbering
 * (0x62/0x63/0x64...) is stale/fork-specific — do NOT use either for
 * miniBLE.
 * ===================================================================== */

/* -- Host HCI opcodes (hci_cmd_handler_table @ 0x5bca8) -- */
#define HCI_LE_SET_CIG_PARAMS        0x204B
#define HCI_LE_SET_CIG_PARAMS_TEST   0x204C
#define HCI_LE_CREATE_CIS            0x204D
#define HCI_LE_REMOVE_CIG            0x204E
#define HCI_LE_ACCEPT_CIS_REQUEST    0x204F
#define HCI_LE_REJECT_CIS_REQUEST    0x2050
#define HCI_LE_CREATE_BIS            0x2051
#define HCI_LE_SETUP_ISO_DATA_PATH   0x2052
#define HCI_LE_REMOVE_ISO_DATA_PATH  0x2053

/* -- ISO/system-table only (0x5ce50 slot dispatch / RAM requests) — NOT
 * host HCI opcodes; do NOT send these over the host HCI path. -- */
#define HCI_LE_CREATE_BIG_TEST       0x2069
#define HCI_LE_TERMINATE_BIG         0x206A
#define HCI_LE_BIG_CREATE_SYNC_SYS   0x206B
#define HCI_LE_BIG_TERMINATE_SYNC    0x206C

/* -- Param enums -- */
#define HCI_ISO_PACKING_SEQUENTIAL   0x00
#define HCI_ISO_PACKING_INTERLEAVED  0x01
#define HCI_ISO_FRAMING_UNFRAMED     0x00
#define HCI_ISO_FRAMING_FRAMED       0x01
#define HCI_ISO_PHY_1M               0x01
#define HCI_ISO_PHY_2M               0x02
#define HCI_ISO_PHY_CODED            0x03
#define HCI_ISO_PATH_DIR_INPUT       0x00
#define HCI_ISO_PATH_DIR_OUTPUT      0x01
#define HCI_ISO_PATH_HCI             0x00
#define HCI_CODING_FORMAT_LC3        0x06
#define HCI_CODING_FORMAT_VENDOR     0xFF

/* One CIS within a CIG (LE Set CIG Parameters per-CIS block, 13 bytes
 * on the wire). */
typedef struct {
    uint8_t  cis_id;
    uint16_t max_sdu_c_to_p;
    uint16_t max_sdu_p_to_c;
    uint8_t  max_pdu_c_to_p;
    uint8_t  max_pdu_p_to_c;
    uint8_t  phy_c_to_p;
    uint8_t  phy_p_to_c;
    uint8_t  max_burst_c_to_p;
    uint8_t  max_burst_p_to_c;
} hci_cis_params_t;

/* CIG-level parameters for LE Set CIG Parameters (15-byte header on the
 * wire followed by num_cis per-CIS blocks). */
typedef struct {
    uint8_t  cig_id;
    uint32_t sdu_interval_c_to_p; /* microseconds */
    uint32_t sdu_interval_p_to_c; /* microseconds */
    uint8_t  worst_case_sca;
    uint8_t  packing;
    uint8_t  framing;
    uint16_t max_transport_latency_c_to_p;
    uint16_t max_transport_latency_p_to_c;
    uint8_t  num_cis;
    const hci_cis_params_t *cis; /* num_cis entries */
} hci_cig_params_t;

/* One ACL<->CIS pairing for LE Create CIS. */
typedef struct {
    uint16_t cis_handle;
    uint16_t acl_handle;
} hci_cis_conn_t;

/* LE Create BIG parameters (31-byte fixed block on the wire). */
typedef struct {
    uint8_t  big_handle;
    uint8_t  adv_handle;
    uint8_t  num_bis;
    uint32_t sdu_interval;   /* microseconds */
    uint16_t max_sdu;
    uint16_t max_transport_latency;
    uint8_t  rtn;
    uint8_t  phy;
    uint8_t  packing;
    uint8_t  framing;
    uint8_t  encryption;
    const uint8_t *broadcast_code; /* 16 bytes, may be NULL if !encryption */
} hci_big_params_t;

/* -- ISO commands -- */
int hci_le_set_cig_params(const hci_cig_params_t *params);
int hci_le_create_cis(uint8_t num_cis, const hci_cis_conn_t *cis);
int hci_le_remove_cig(uint8_t cig_id);
int hci_le_accept_cis_request(uint16_t cis_handle);
int hci_le_reject_cis_request(uint16_t cis_handle, uint8_t reason);
int hci_le_create_bis(const hci_big_params_t *params);
int hci_le_terminate_big(uint8_t big_handle, uint8_t reason);
/* BIG Create Sync is a 0x5ce50 ISO/system-table command (0x206B), NOT a
 * host HCI opcode — the encoder is kept for reference only and must not
 * be sent to the host HCI path. */
int hci_le_big_create_sync(uint8_t big_handle, uint16_t sync_handle,
                           uint8_t encryption, const uint8_t *broadcast_code,
                           uint8_t mse, uint16_t big_sync_timeout,
                           uint8_t num_bis, const uint8_t *bis);
int hci_le_big_terminate_sync(uint8_t big_handle);
int hci_le_setup_iso_data_path(uint16_t conn_handle, uint8_t path_dir,
                               uint8_t path_id, uint8_t coding_format,
                               uint16_t company_id, uint16_t vendor_codec_id,
                               const uint8_t *controller_delay_3,
                               const uint8_t *codec_cfg, uint8_t codec_cfg_len);
int hci_le_remove_iso_data_path(uint16_t conn_handle, uint8_t path_dir);

#endif
