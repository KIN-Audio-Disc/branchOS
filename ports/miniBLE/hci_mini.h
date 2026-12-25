/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef HCI_MINI_H
#define HCI_MINI_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t opcode;
    uint8_t status;
    uint8_t params[256];
    uint16_t param_len;
} hci_cmd_complete_t;

typedef void (*hci_evt_cb_t)(const uint8_t *evt, uint16_t len);
typedef void (*hci_acl_cb_t)(uint16_t conn_handle, const uint8_t *data, uint16_t len);

/* Runtime HCI diagnostics (miniBLE host). Updated on the RX path and from
 * the miniBLE event demux; consumed by the periodic [BLE-HEALTH] RTT line
 * and by tools/ble_radio_health.py via the exported g_mini_ble_health
 * symbol (resolved from the linker map, never hardcoded). All counters are
 * uint32_t so the on-wire/SRAM layout is trivial for a remote reader. */
typedef struct {
    uint32_t hci_events;         /* HCI event packets received              */
    uint32_t hci_cmd_compl;      /* command-complete events                 */
    uint32_t hci_cmd_status_err; /* command-completes with status != 0    */
    uint32_t hci_evt_dropped;    /* events the demux dropped (unknown code) */
    uint32_t hci_ltk_req;        /* LE LTK requests surfaced                */
    uint32_t conn_opens;         /* connections opened (host side)          */
    uint32_t conn_drops;         /* disconnects processed                   */
    uint32_t adv_belief;         /* 1 while the host believes adv is enabled */
    /* Recovery telemetry, mirrored from src/ble_recovery.c by the app host
     * (src/ble_mini_host.c). Appended after adv_belief so the original
     * 32-byte prefix layout is unchanged and an older reader still decodes
     * the first eight counters correctly.
     * These are the miniBLE equivalents of the Cordio s_conn_drops /
     * s_controller_resets / s_conn_stale_resets / s_hci_wedge_count statics
     * that tools/ble_radio_health.py used to resolve individually. */
    uint32_t unusable_conn_drops; /* conns closed before ever becoming usable */
    uint32_t controller_resets;   /* host-initiated recovery re-arms          */
    uint32_t conn_stale_resets;   /* the subset from the stale watchdog       */
    uint32_t hci_wedges;          /* controller went deaf to HCI (latched)    */
    uint32_t conn_drop_streak;    /* consecutive unusable connections         */
} mini_ble_health_t;

extern volatile mini_ble_health_t g_mini_ble_health;

void hci_mini_init(hci_evt_cb_t evt_cb);
void hci_mini_set_evt_cb(hci_evt_cb_t cb);
void hci_mini_set_acl_cb(hci_acl_cb_t cb);
void hci_mini_radio_rx(const uint8_t *data, uint16_t len);

int hci_send_cmd(uint16_t opcode, const uint8_t *params, uint16_t param_len);
int hci_send_cmd_sync(uint16_t opcode, const uint8_t *params, uint16_t param_len,
                      hci_cmd_complete_t *rsp, uint32_t timeout_ms);
/* Flow-control drain: bounded wait that yields to the scheduler so ipc_rx_task
 * can deliver the command-complete events for previously sent (async) HCI
 * commands, keeping the controller's small HCI command buffer from
 * overflowing. No-op under MINI_BLE_HOST_TEST (the mock never answers). */
void hci_drain_events(uint32_t ms);

/* Controller init */
int hci_reset(void);
int hci_le_set_event_mask(const uint8_t *mask);
int hci_le_read_buffer_size(uint16_t *pkt_len, uint8_t *max_pkts);
int hci_le_set_random_addr(const uint8_t *addr);

/* Advertising */
int hci_le_set_adv_params(uint16_t interval_min, uint16_t interval_max, uint8_t adv_type,
                          uint8_t own_addr_type, uint8_t peer_addr_type, const uint8_t *peer_addr,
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
                       uint8_t peer_addr_type, const uint8_t *peer_addr, uint8_t own_addr_type,
                       uint16_t min_interval, uint16_t max_interval, uint16_t latency,
                       uint16_t timeout, uint16_t min_ce, uint16_t max_ce);
int hci_le_set_phy(uint16_t conn_handle, uint8_t tx_phys, uint8_t rx_phys, uint16_t phy_opts);
int hci_le_read_remote_features(uint16_t conn_handle);
int hci_le_conn_update(uint16_t conn_handle, uint16_t min_interval, uint16_t max_interval,
                       uint16_t latency, uint16_t timeout, uint16_t min_ce, uint16_t max_ce);
/* LE Set Data Length 0x2022 (Core-4.2 form): conn_handle + tx_octets +
 * tx_time. The controller ignores rx fields. Returns -1 (and sends nothing)
 * when tx_octets is outside [27,251] or tx_time outside [328,5264]. */
int hci_le_set_data_length(uint16_t conn_handle, uint16_t tx_octets, uint16_t tx_time);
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
#define HCI_LE_SET_CIG_PARAMS 0x204B
#define HCI_LE_SET_CIG_PARAMS_TEST 0x204C
#define HCI_LE_CREATE_CIS 0x204D
#define HCI_LE_REMOVE_CIG 0x204E
#define HCI_LE_ACCEPT_CIS_REQUEST 0x204F
#define HCI_LE_REJECT_CIS_REQUEST 0x2050
#define HCI_LE_CREATE_BIS 0x2051
#define HCI_LE_SETUP_ISO_DATA_PATH 0x2052
#define HCI_LE_REMOVE_ISO_DATA_PATH 0x2053

/* -- ISO/system-table only (0x5ce50 slot dispatch / RAM requests) — NOT
 * host HCI opcodes; do NOT send these over the host HCI path. -- */
#define HCI_LE_CREATE_BIG_TEST 0x2069
#define HCI_LE_TERMINATE_BIG 0x206A
#define HCI_LE_BIG_CREATE_SYNC_SYS 0x206B
#define HCI_LE_BIG_TERMINATE_SYNC 0x206C

/* -- Param enums -- */
#define HCI_ISO_PACKING_SEQUENTIAL 0x00
#define HCI_ISO_PACKING_INTERLEAVED 0x01
#define HCI_ISO_FRAMING_UNFRAMED 0x00
#define HCI_ISO_FRAMING_FRAMED 0x01
#define HCI_ISO_PHY_1M 0x01
#define HCI_ISO_PHY_2M 0x02
#define HCI_ISO_PHY_CODED 0x03
#define HCI_ISO_PATH_DIR_INPUT 0x00
#define HCI_ISO_PATH_DIR_OUTPUT 0x01
#define HCI_ISO_PATH_HCI 0x00
#define HCI_CODING_FORMAT_LC3 0x06
#define HCI_CODING_FORMAT_VENDOR 0xFF

/* One CIS within a CIG (LE Set CIG Parameters per-CIS block, 13 bytes
 * on the wire). */
typedef struct {
    uint8_t cis_id;
    uint16_t max_sdu_c_to_p;
    uint16_t max_sdu_p_to_c;
    uint8_t max_pdu_c_to_p;
    uint8_t max_pdu_p_to_c;
    uint8_t phy_c_to_p;
    uint8_t phy_p_to_c;
    uint8_t max_burst_c_to_p;
    uint8_t max_burst_p_to_c;
} hci_cis_params_t;

/* CIG-level parameters for LE Set CIG Parameters (15-byte header on the
 * wire followed by num_cis per-CIS blocks). */
typedef struct {
    uint8_t cig_id;
    uint32_t sdu_interval_c_to_p; /* microseconds */
    uint32_t sdu_interval_p_to_c; /* microseconds */
    uint8_t worst_case_sca;
    uint8_t packing;
    uint8_t framing;
    uint16_t max_transport_latency_c_to_p;
    uint16_t max_transport_latency_p_to_c;
    uint8_t num_cis;
    const hci_cis_params_t *cis; /* num_cis entries */
} hci_cig_params_t;

/* One ACL<->CIS pairing for LE Create CIS. */
typedef struct {
    uint16_t cis_handle;
    uint16_t acl_handle;
} hci_cis_conn_t;

/* LE Create BIG parameters (31-byte fixed block on the wire). */
typedef struct {
    uint8_t big_handle;
    uint8_t adv_handle;
    uint8_t num_bis;
    uint32_t sdu_interval; /* microseconds */
    uint16_t max_sdu;
    uint16_t max_transport_latency;
    uint8_t rtn;
    uint8_t phy;
    uint8_t packing;
    uint8_t framing;
    uint8_t encryption;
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
int hci_le_big_create_sync(uint8_t big_handle, uint16_t sync_handle, uint8_t encryption,
                           const uint8_t *broadcast_code, uint8_t mse, uint16_t big_sync_timeout,
                           uint8_t num_bis, const uint8_t *bis);
int hci_le_big_terminate_sync(uint8_t big_handle);
int hci_le_setup_iso_data_path(uint16_t conn_handle, uint8_t path_dir, uint8_t path_id,
                               uint8_t coding_format, uint16_t company_id, uint16_t vendor_codec_id,
                               const uint8_t *controller_delay_3, const uint8_t *codec_cfg,
                               uint8_t codec_cfg_len);
int hci_le_remove_iso_data_path(uint16_t conn_handle, uint8_t path_dir);

/* =====================================================================
 * BLE 5.0+ features — Extended Advertising, Periodic Advertising,
 * Extended Scanning, PA List, PAwR (BT Core Spec wire formats)
 *
 * Opcodes are the standard LE OCF values verified against BTDM v1.4.0's
 * host-facing LE HCI table at 0x5bca8. Earlier comments in this header
 * were off by four for the 0x203A-0x204A block and mislabeled 0x2082-
 * 0x2084 as CTE commands; the controller's handlers at 0x22b60/0x2474c/
 * 0x247c8/0x25f8c/0x22800 are the BLE 5.4 PAwR commands below.
 * ===================================================================== */

/* -- Extended advertising -- */
#define HCI_LE_SET_EXT_ADV_PARAMS 0x2036
#define HCI_LE_SET_EXT_ADV_DATA 0x2037
#define HCI_LE_SET_EXT_SCAN_RSP_DATA 0x2038
#define HCI_LE_SET_EXT_ADV_ENABLE 0x2039

/* -- Periodic advertising -- */
#define HCI_LE_SET_PERIODIC_ADV_PARAMS 0x203E
#define HCI_LE_SET_PERIODIC_ADV_DATA 0x203F
#define HCI_LE_SET_PERIODIC_ADV_ENABLE 0x2040

/* -- Extended scanning / connection -- */
#define HCI_LE_SET_EXT_SCAN_PARAMS 0x2041
#define HCI_LE_SET_EXT_SCAN_ENABLE 0x2042
#define HCI_LE_EXT_CREATE_CONN 0x2043
#define HCI_LE_EXT_CREATE_CONN_V2 0x2085

/* -- Periodic advertising sync / PA list -- */
#define HCI_LE_PERIODIC_ADV_CREATE_SYNC 0x2044
#define HCI_LE_PERIODIC_ADV_CREATE_SYNC_CANCEL 0x2045
#define HCI_LE_PERIODIC_ADV_TERMINATE_SYNC 0x2046
#define HCI_LE_ADD_DEVICE_TO_PA_LIST 0x2047
#define HCI_LE_REMOVE_DEVICE_FROM_PA_LIST 0x2048
#define HCI_LE_CLEAR_PA_LIST 0x2049
#define HCI_LE_READ_PA_LIST_SIZE 0x204A
#define HCI_LE_READ_TX_POWER 0x204B
#define HCI_LE_READ_RF_PATH_COMP 0x204C
#define HCI_LE_WRITE_RF_PATH_COMP 0x204D
#define HCI_LE_SET_PERIODIC_ADV_RX_ENABLE 0x2059

/* -- PAwR (BLE 5.4 Periodic Advertising with Responses) --
 * BTDM v1.4.0 advertises feature bits 43 (advertiser) and 44 (scanner):
 * the installed feature bitmap byte 5 is 0x19 (bits 40, 43, 44 set).
 * Handlers verified in the controller raw image:
 *   0x2082 -> 0x22b60  Set Periodic Advertising Subevent Data
 *   0x2083 -> 0x2474c  Set Periodic Advertising Response Data
 *   0x2084 -> 0x247c8  Set Periodic Sync Subevent
 *   0x2085 -> 0x25f8c  Extended Create Connection v2
 *   0x2086 -> 0x22800  Set Periodic Advertising Parameters v2
 */
#define HCI_LE_SET_PER_ADV_SUBEVENT_DATA 0x2082
#define HCI_LE_SET_PER_ADV_RESPONSE_DATA 0x2083
#define HCI_LE_SET_PER_SYNC_SUBEVENT 0x2084
#define HCI_LE_SET_PER_ADV_PARAMS_V2 0x2086

/* -- Misc -- */
#define HCI_LE_READ_LOCAL_FEATURES 0x2003

/* -- Extended advertising structs -- */
typedef struct {
    uint8_t adv_handle;
    uint16_t adv_event_properties;     /* connectable, scannable, directed, etc. */
    uint32_t primary_adv_interval_min; /* in 0.625 ms units */
    uint32_t primary_adv_interval_max;
    uint8_t primary_adv_channel_map; /* bitmask: ch37|ch38|ch39 */
    uint8_t own_address_type;
    uint8_t peer_address_type;
    uint8_t peer_address[6];
    uint8_t adv_filter_policy;
    int8_t adv_tx_power;            /* in dBm, -127..+20 */
    uint8_t primary_adv_phy;        /* 1=1M, 3=Coded */
    uint8_t secondary_adv_max_skip; /* 0x00 = no max */
    uint8_t secondary_adv_phy;      /* 1=1M, 2=2M, 3=Coded */
    uint8_t adv_sid;
    uint8_t scan_req_notify_enable;
} hci_le_ext_adv_params_t;

/* -- Extended scan params -- */
typedef struct {
    uint8_t own_address_type;
    uint8_t scanning_filter_policy;
    uint8_t scanning_phys; /* bitmask: bit0=1M, bit1=2M */
    struct {
        uint8_t scan_type;      /* 0=passive, 1=active */
        uint16_t scan_interval; /* in 0.625 ms */
        uint16_t scan_window;   /* in 0.625 ms */
    } phy[2];                   /* index 0 = 1M, index 1 = 2M/Coded */
} hci_le_ext_scan_params_t;

/* -- Extended scan enable -- */
typedef struct {
    uint8_t enable;            /* 0=off, 1=on */
    uint8_t filter_duplicates; /* 0=off, 1=on */
    uint16_t duration;         /* in 10 ms units, 0=no limit */
    uint16_t period;           /* in 1.28 s units, 0=no periodic scan */
} hci_le_ext_scan_enable_t;

/* -- Periodic adv params -- */
typedef struct {
    uint8_t adv_handle;
    uint16_t min_interval; /* in 1.25 ms units */
    uint16_t max_interval;
    uint16_t adv_event_properties; /* bit0 = include TxPower */
} hci_le_periodic_adv_params_t;

/* -- PA list entry -- */
typedef struct {
    uint8_t adv_addr_type;
    uint8_t adv_addr[6];
    uint8_t adv_sid;
} hci_le_pa_list_entry_t;

/* -- PAwR Periodic Advertising Parameters v2 (12-byte payload) -- */
typedef struct {
    uint8_t adv_handle;
    uint16_t interval_min;         /* 1.25 ms units */
    uint16_t interval_max;         /* 1.25 ms units */
    uint16_t adv_properties;       /* bit6 = include TxPower; 0 for KIN */
    uint8_t num_subevents;         /* 0 = periodic broadcaster without responses */
    uint8_t subevent_interval;     /* 1.25 ms units, min 6 (7.5 ms) */
    uint8_t response_slot_delay;   /* 1.25 ms units */
    uint8_t response_slot_spacing; /* 0.125 ms units, min 2 (0.25 ms) */
    uint8_t num_response_slots;
} hci_le_pawr_params_t;

/* One subevent block within Set Periodic Advertising Subevent Data. */
typedef struct {
    uint8_t subevent;
    uint8_t response_slot_start;
    uint8_t response_slot_count;
    uint8_t data_len; /* <= 251 */
    const uint8_t *data;
} hci_le_pawr_subevent_data_t;

/* One set within LE Set Extended Advertising Enable. */
typedef struct {
    uint8_t adv_handle;
    uint16_t duration;  /* in 10 ms units, 0x0000 = no duration limit */
    uint8_t max_events; /* 0x00 = no maximum */
} hci_le_ext_adv_set_t;

/* Per-PHY connection parameters within LE Extended Create Connection
 * (one 16-byte block on the wire per PHY bit set in init_phys). */
typedef struct {
    uint16_t scan_interval;     /* in 0.625 ms */
    uint16_t scan_window;       /* in 0.625 ms */
    uint16_t conn_interval_min; /* in 1.25 ms */
    uint16_t conn_interval_max; /* in 1.25 ms */
    uint16_t conn_latency;
    uint16_t supervision_timeout; /* in 10 ms */
    uint16_t min_ce_length;
    uint16_t max_ce_length;
} hci_le_ext_conn_phy_t;

/* -- Function declarations -- */
int hci_le_set_ext_adv_params(const hci_le_ext_adv_params_t *p);
int hci_le_set_ext_adv_data(uint8_t adv_handle, uint8_t operation, uint8_t fragment_preference,
                            const uint8_t *data, uint8_t len);
int hci_le_set_ext_scan_rsp_data(uint8_t adv_handle, uint8_t operation, uint8_t fragment_preference,
                                 const uint8_t *data, uint8_t len);
int hci_le_set_ext_adv_enable(uint8_t enable, uint8_t num_sets, const hci_le_ext_adv_set_t *sets);
int hci_le_set_periodic_adv_params(const hci_le_periodic_adv_params_t *p);
int hci_le_set_periodic_adv_data(uint8_t adv_handle, uint8_t operation, const uint8_t *data,
                                 uint8_t len);
int hci_le_set_periodic_adv_enable(uint8_t enable, uint8_t adv_handle);
/* PAwR advertisers: params v2 + subevent data; scanners: sync subevent + response data. */
int hci_le_set_per_adv_params_v2(const hci_le_pawr_params_t *p);
int hci_le_set_per_adv_subevent_data(uint8_t adv_handle, uint8_t num_subevents,
                                     const hci_le_pawr_subevent_data_t *entries);
int hci_le_set_per_adv_response_data(uint16_t sync_handle, uint16_t request_event,
                                     uint8_t request_subevent, uint8_t response_subevent,
                                     uint8_t response_slot, const uint8_t *data, uint8_t data_len);
int hci_le_set_per_sync_subevent(uint16_t sync_handle, uint16_t per_adv_properties,
                                 uint8_t num_subevents, const uint8_t *subevents);
int hci_le_ext_create_conn_v2(uint8_t adv_handle, uint8_t subevent, uint8_t init_filter,
                              uint8_t own_addr_type, uint8_t peer_addr_type,
                              const uint8_t *peer_addr, uint8_t init_phys,
                              const hci_le_ext_conn_phy_t *phy_params);
int hci_le_set_ext_scan_params(const hci_le_ext_scan_params_t *p);
int hci_le_set_ext_scan_enable(const hci_le_ext_scan_enable_t *p);
int hci_le_ext_create_conn(uint8_t init_filter, uint8_t own_addr_type, uint8_t peer_addr_type,
                           const uint8_t *peer_addr, uint8_t init_phys,
                           const hci_le_ext_conn_phy_t *phy_params);
int hci_le_periodic_adv_create_sync(uint8_t options, uint8_t adv_sid, uint8_t adv_addr_type,
                                    const uint8_t *adv_addr, uint16_t skip, uint16_t sync_timeout,
                                    uint8_t sync_cte_type);
int hci_le_periodic_adv_create_sync_cancel(void);
int hci_le_periodic_adv_terminate_sync(uint16_t sync_handle);
int hci_le_add_device_to_pa_list(const hci_le_pa_list_entry_t *entry);
int hci_le_remove_device_from_pa_list(const hci_le_pa_list_entry_t *entry);
int hci_le_clear_pa_list(void);
int hci_le_read_pa_list_size(uint8_t *total, uint8_t *used);
int hci_le_read_tx_power(int8_t *min_tx_power, int8_t *max_tx_power);
int hci_le_read_rf_path_compensation(int16_t *tx_path_comp, int16_t *rx_path_comp);
int hci_le_write_rf_path_compensation(int16_t tx_path_comp, int16_t rx_path_comp);
int hci_le_set_periodic_adv_rx_enable(uint16_t sync_handle, uint8_t enable);
int hci_le_read_local_features(uint8_t *features);

/* =====================================================================
 * Bluetooth Classic (BR/EDR) HCI commands
 *
 * Standard HCI opcodes per BT Core Spec Vol 4 Part E.
 * The BTDM v1.4.0 controller dispatches these via hci_group_binary_search
 * (FUN_0001fac4) over 8-group descriptor table at 0x5acf8.
 * ===================================================================== */

/* -- Link Control (OGF=1, base 0x0400) -- */
#define HCI_INQUIRY 0x0401
#define HCI_INQUIRY_CANCEL 0x0402
#define HCI_CREATE_CONNECTION 0x0405
#define HCI_ACCEPT_CONNECTION_REQUEST 0x0409
#define HCI_REJECT_CONNECTION_REQUEST 0x040A
#define HCI_LINK_KEY_REQUEST_REPLY 0x040B
#define HCI_LINK_KEY_REQUEST_NEG_REPLY 0x040C
#define HCI_AUTHENTICATION_REQUESTED 0x0411
#define HCI_SET_CONNECTION_ENCRYPTION 0x0413
#define HCI_REMOTE_NAME_REQUEST 0x0417
#define HCI_REMOTE_NAME_REQUEST_CANCEL 0x0418
#define HCI_READ_REMOTE_SUPPORTED_FEATURES 0x0419
#define HCI_READ_REMOTE_VERSION_INFO 0x041B
#define HCI_SETUP_SYNCHRONOUS_CONNECTION 0x0428
#define HCI_ACCEPT_SYNCHRONOUS_CONNECTION 0x0429
#define HCI_REJECT_SYNCHRONOUS_CONNECTION 0x042A
#define HCI_IO_CAPABILITY_REQUEST_REPLY 0x042B
#define HCI_USER_CONFIRMATION_REQUEST_REPLY 0x042C
#define HCI_USER_CONFIRMATION_REQUEST_NEG 0x042D
#define HCI_USER_PASSKEY_REQUEST_REPLY 0x042E
#define HCI_USER_PASSKEY_REQUEST_NEG 0x042F

/* -- Link Policy (OGF=2, base 0x0800) -- */
#define HCI_HOLD_MODE 0x0801
#define HCI_SNIFF_MODE 0x0803
#define HCI_EXIT_SNIFF_MODE 0x0804
#define HCI_QOS_SETUP 0x0807
#define HCI_ROLE_DISCOVERY 0x0809
#define HCI_SWITCH_ROLE 0x080B
#define HCI_READ_LINK_POLICY_SETTINGS 0x080C
#define HCI_WRITE_LINK_POLICY_SETTINGS 0x080D

/* -- Controller & Baseband (OGF=3, base 0x0C00) -- */
#define HCI_WRITE_SCAN_ENABLE 0x0C1A
#define HCI_READ_SCAN_ENABLE 0x0C19
#define HCI_WRITE_PAGE_SCAN_ACTIVITY 0x0C1C
#define HCI_READ_PAGE_SCAN_ACTIVITY 0x0C1B
#define HCI_WRITE_INQUIRY_SCAN_ACTIVITY 0x0C1E
#define HCI_READ_INQUIRY_SCAN_ACTIVITY 0x0C1F
#define HCI_WRITE_CLASS_OF_DEVICE 0x0C24
#define HCI_READ_CLASS_OF_DEVICE 0x0C23
#define HCI_WRITE_LOCAL_NAME 0x0C13
#define HCI_READ_LOCAL_NAME 0x0C14
#define HCI_WRITE_PAGE_TIMEOUT 0x0C18
#define HCI_WRITE_CONNECTION_PACKET_TYPE 0x0C0F
#define HCI_WRITE_LINK_SUPERVISION_TIMEOUT 0x0C37
#define HCI_WRITE_AUTH_ENABLE 0x0C20
#define HCI_WRITE_ENCRYPTION_MODE 0x0C22
#define HCI_WRITE_VOICE_SETTINGS 0x0C1D
#define HCI_SET_EVENT_MASK 0x0C01

/* -- Informational (OGF=4, base 0x1000) -- */
#define HCI_READ_LOCAL_SUPPORTED_COMMANDS 0x1002
#define HCI_READ_LOCAL_SUPPORTED_FEATURES 0x1003
#define HCI_READ_LOCAL_EXTENDED_FEATURES 0x1004
#define HCI_READ_BUFFER_SIZE 0x1005
/* HCI_READ_BD_ADDR = 0x1009 already defined above */

/* -- Status (OGF=5, base 0x1400) -- */
#define HCI_READ_FAILED_CONTACT_COUNTER 0x1401
#define HCI_READ_LINK_QUALITY 0x1403
#define HCI_READ_RSSI 0x1405
#define HCI_READ_AFH_CHANNEL_MAP 0x1406
#define HCI_READ_CLOCK 0x1407

/* -- Scan enable bits (Write Scan Enable parameter) -- */
#define HCI_SCAN_DISABLED 0x00
#define HCI_SCAN_INQUIRY 0x01
#define HCI_SCAN_PAGE 0x02
#define HCI_SCAN_BOTH 0x03

/* -- IO Capabilities values -- */
#define HCI_IO_DISPLAY_ONLY 0x00
#define HCI_IO_DISPLAY_YESNO 0x01
#define HCI_IO_KEYBOARD_ONLY 0x02
#define HCI_IO_NO_INPUT_OUTPUT 0x03

/* -- Function declarations -- */
int hci_inquiry(uint8_t lap[3], uint8_t length, uint8_t num_responses);
int hci_inquiry_cancel(void);
int hci_create_connection(const uint8_t bd_addr[6], uint16_t packet_type,
                          uint8_t page_scan_rep_mode, uint8_t page_scan_mode, uint16_t clock_offset,
                          uint8_t allow_role_switch);
int hci_accept_connection_request(const uint8_t bd_addr[6], uint8_t role);
int hci_reject_connection_request(const uint8_t bd_addr[6], uint8_t reason);
int hci_link_key_request_reply(const uint8_t bd_addr[6], const uint8_t link_key[16]);
int hci_link_key_request_neg_reply(const uint8_t bd_addr[6]);
int hci_authentication_requested(uint16_t handle);
int hci_set_connection_encryption(uint16_t handle, uint8_t enable);
int hci_remote_name_request(const uint8_t bd_addr[6], uint8_t page_scan_rep_mode,
                            uint8_t page_scan_mode, uint16_t clock_offset);
int hci_remote_name_request_cancel(const uint8_t bd_addr[6]);
int hci_read_remote_supported_features(uint16_t handle);
int hci_read_remote_version_info(uint16_t handle);
int hci_setup_synchronous_connection(uint16_t handle, uint32_t transmit_bandwidth,
                                     uint32_t receive_bandwidth, uint16_t max_latency,
                                     uint16_t voice_settings, uint8_t retransmission_effort,
                                     uint16_t packet_type);
int hci_accept_synchronous_connection(const uint8_t bd_addr[6], uint32_t transmit_bandwidth,
                                      uint32_t receive_bandwidth, uint16_t max_latency,
                                      uint16_t content_format, uint8_t retransmission_effort,
                                      uint16_t packet_type);
int hci_reject_synchronous_connection(const uint8_t bd_addr[6], uint8_t reason);
int hci_io_capability_request_reply(const uint8_t bd_addr[6], uint8_t io_capability,
                                    uint8_t oob_data, uint8_t auth_req);
int hci_user_confirmation_request_reply(const uint8_t bd_addr[6]);
int hci_user_confirmation_request_neg_reply(const uint8_t bd_addr[6]);
int hci_user_passkey_request_reply(const uint8_t bd_addr[6], uint32_t passkey);
int hci_user_passkey_request_neg_reply(const uint8_t bd_addr[6]);
int hci_hold_mode(uint16_t handle, uint16_t max_hold_period, uint16_t min_hold_period);
int hci_sniff_mode(uint16_t handle, uint16_t max_sniff_period, uint16_t min_sniff_period,
                   uint16_t sniff_attempt, uint16_t sniff_timeout);
int hci_exit_sniff_mode(uint16_t handle);
int hci_qos_setup(uint16_t handle, uint8_t flags, uint8_t service_type, uint32_t token_rate,
                  uint32_t peak_bandwidth, uint32_t latency, uint32_t delay_variation);
int hci_switch_role(const uint8_t bd_addr[6], uint8_t role);
int hci_write_scan_enable(uint8_t scan_enable);
int hci_read_scan_enable(uint8_t *scan_enable);
int hci_write_page_scan_activity(uint16_t interval, uint16_t window);
int hci_write_inquiry_scan_activity(uint16_t interval, uint16_t window);
int hci_write_class_of_device(uint32_t class_of_device);
int hci_read_class_of_device(uint32_t *class_of_device);
int hci_write_local_name(const char *name);
int hci_read_local_name(char *name, uint8_t max_len);
int hci_write_page_timeout(uint16_t timeout);
int hci_write_connection_packet_type(uint16_t packet_type);
int hci_write_link_supervision_timeout(uint16_t handle, uint16_t timeout);
int hci_write_auth_enable(uint8_t enable);
int hci_write_voice_settings(uint16_t settings);

#endif
