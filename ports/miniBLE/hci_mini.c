/* SPDX-License-Identifier: BSD-3-Clause */
#include "hci_mini.h"
#include "radio_mini.h"

#include <stddef.h>
#include <string.h>
#include <stdbool.h>

#if defined(MINI_BLE_HOST_TEST)
#include <unistd.h>
__attribute__((always_inline)) static inline void delay_us(uint32_t us) { usleep(us); }
#else
/* Tight delay loop — ~3 cycles per iteration at 48 MHz */
__attribute__((always_inline)) static inline void delay_us(uint32_t us) {
    for (uint32_t i = 0; i < us * 16; i++) { __asm volatile(""); }
}
#endif

#define HCI_EVT_CODE(evt)     ((evt)[0])
#define LE_SUBEVT(evt)        ((evt)[1])

#define HCI_PKT_CMD   0x01
#define HCI_PKT_ACL   0x02
#define HCI_PKT_EVT   0x04

#define HCI_EVT_CMD_COMPLETE    0x0E
#define HCI_EVT_CMD_STATUS      0x0F
#define HCI_EVT_LE_META         0x3E
#define HCI_EVT_DISCONNECT      0x05
#define HCI_EVT_NUM_COMP_PKTS   0x13

#define HCI_LE_CONN_COMPLETE    0x01
#define HCI_LE_ADV_REPORT       0x02
#define HCI_LE_CONN_UPDATE      0x03
#define HCI_LE_READ_REMOTE_FEAT 0x04
#define HCI_LE_PHY_UPDATE       0x06
#define HCI_LE_ENHANCED_CONN    0x0A
#define HCI_LE_DATA_LEN_CHANGE  0x07
#define HCI_LE_LTK_REQUEST      0x09

static hci_evt_cb_t s_evt_cb;
static hci_acl_cb_t s_acl_cb;

static struct {
    volatile bool pending;
    uint16_t opcode;
    uint8_t  status;
    uint8_t  params[256];
    uint16_t param_len;
    volatile bool done;
} s_sync;

void hci_mini_radio_rx(const uint8_t *data, uint16_t len) {
    if (len == 0) return;
    uint8_t pkt_type = data[0];

    if (pkt_type == HCI_PKT_ACL && len >= 5 && s_acl_cb) {
        uint16_t conn_handle = data[1] | ((data[2] & 0x0F) << 8);
        uint16_t acl_len = data[3] | (data[4] << 8);
        uint16_t data_len = len - 5;
        if (data_len > acl_len) data_len = acl_len;
        s_acl_cb(conn_handle, data + 5, data_len);
        return;
    }

    if (pkt_type == HCI_PKT_EVT) {
        const uint8_t *evt = data + 1;
        uint16_t evt_len = len - 1;

        if (evt_len < 1) return;
        uint8_t code = HCI_EVT_CODE(evt);

        if (code == HCI_EVT_CMD_COMPLETE && evt_len >= 5) {
            uint16_t rsp_opcode = evt[3] | (evt[4] << 8);
            if (s_sync.pending && rsp_opcode == s_sync.opcode) {
                s_sync.status = evt[5];
                s_sync.param_len = evt_len - 6;
                if (s_sync.param_len > sizeof(s_sync.params))
                    s_sync.param_len = sizeof(s_sync.params);
                memcpy(s_sync.params, evt + 6, s_sync.param_len);
                s_sync.done = true;
            }
        }

        if (s_evt_cb) s_evt_cb(evt, evt_len);
    }
}

void hci_mini_init(hci_evt_cb_t evt_cb) {
    s_evt_cb = evt_cb;
    s_sync.pending = false;
    s_sync.done = false;
}

void hci_mini_set_evt_cb(hci_evt_cb_t cb) {
    s_evt_cb = cb;
}

void hci_mini_set_acl_cb(hci_acl_cb_t cb) {
    s_acl_cb = cb;
}

int hci_send_cmd(uint16_t opcode, const uint8_t *params, uint16_t param_len) {
    uint8_t buf[2 + param_len];
    buf[0] = opcode & 0xFF;
    buf[1] = (opcode >> 8) & 0xFF;
    if (param_len > 0) memcpy(buf + 2, params, param_len);
    return radio_mini_hci_send(buf, sizeof(buf));
}

int hci_send_cmd_sync(uint16_t opcode, const uint8_t *params, uint16_t param_len,
                       hci_cmd_complete_t *rsp, uint32_t timeout_ms) {
    s_sync.pending = true;
    s_sync.opcode = opcode;
    s_sync.done = false;

    int ret = hci_send_cmd(opcode, params, param_len);
    if (ret != 0) { s_sync.pending = false; return ret; }

    uint32_t elapsed = 0;
    while (!s_sync.done && elapsed < timeout_ms) {
        radio_mini_poll();
        delay_us(1000);
        elapsed++;
    }
    s_sync.pending = false;

    if (!s_sync.done) return -4;
    if (rsp) {
        rsp->opcode = opcode;
        rsp->status = s_sync.status;
        rsp->param_len = s_sync.param_len;
        memcpy(rsp->params, s_sync.params, s_sync.param_len);
    }
    return 0;
}

int hci_le_set_adv_params(uint16_t min_int, uint16_t max_int, uint8_t type,
                          uint8_t own_addr, uint8_t peer_addr_type,
                          const uint8_t *peer_addr, uint8_t chan_map, uint8_t filter) {
    uint8_t p[15];
    p[0] = min_int & 0xFF; p[1] = min_int >> 8;
    p[2] = max_int & 0xFF; p[3] = max_int >> 8;
    p[4] = type; p[5] = own_addr; p[6] = peer_addr_type;
    if (peer_addr) memcpy(p + 7, peer_addr, 6); else memset(p + 7, 0, 6);
    p[13] = chan_map; p[14] = filter;
    return hci_send_cmd(0x2006, p, 15);
}

int hci_le_set_adv_data(const uint8_t *data, uint8_t len) {
    if (len > 31) len = 31;
    uint8_t p[32];
    p[0] = len;
    if (len > 0) memcpy(p + 1, data, len);
    return hci_send_cmd(0x2008, p, len + 1);
}

int hci_le_set_scan_rsp_data(const uint8_t *data, uint8_t len) {
    if (len > 31) len = 31;
    uint8_t p[32];
    p[0] = len;
    if (len > 0) memcpy(p + 1, data, len);
    return hci_send_cmd(0x2009, p, len + 1);
}

int hci_le_set_adv_enable(bool enable) {
    uint8_t p = enable ? 1 : 0;
    return hci_send_cmd(0x200A, &p, 1);
}

int hci_le_set_scan_params(uint8_t type, uint16_t interval, uint16_t window,
                           uint8_t own_addr, uint8_t filter) {
    uint8_t p[7];
    p[0] = type; p[1] = interval & 0xFF; p[2] = interval >> 8;
    p[3] = window & 0xFF; p[4] = window >> 8;
    p[5] = own_addr; p[6] = filter;
    return hci_send_cmd(0x200B, p, 7);
}

int hci_le_set_scan_enable(bool enable, bool filter_dups) {
    uint8_t p[2] = {enable ? 1 : 0, filter_dups ? 1 : 0};
    return hci_send_cmd(0x200C, p, 2);
}

int hci_le_create_conn(uint16_t interval, uint16_t window, uint8_t init_filter,
                       uint8_t peer_type, const uint8_t *peer, uint8_t own_type,
                       uint16_t min_int, uint16_t max_int, uint16_t latency,
                       uint16_t timeout, uint16_t min_ce, uint16_t max_ce) {
    uint8_t p[25];
    p[0] = interval & 0xFF; p[1] = interval >> 8;
    p[2] = window & 0xFF; p[3] = window >> 8;
    p[4] = init_filter; p[5] = peer_type;
    if (peer) memcpy(p + 6, peer, 6); else memset(p + 6, 0, 6);
    p[12] = own_type;
    p[13] = min_int & 0xFF; p[14] = min_int >> 8;
    p[15] = max_int & 0xFF; p[16] = max_int >> 8;
    p[17] = latency & 0xFF; p[18] = latency >> 8;
    p[19] = timeout & 0xFF; p[20] = timeout >> 8;
    p[21] = min_ce & 0xFF; p[22] = min_ce >> 8;
    p[23] = max_ce & 0xFF; p[24] = max_ce >> 8;
    return hci_send_cmd(0x200D, p, 25);
}

int hci_le_set_phy(uint16_t conn, uint8_t tx, uint8_t rx, uint16_t opts) {
    uint8_t p[6];
    p[0] = conn & 0xFF; p[1] = conn >> 8;
    p[2] = tx; p[3] = rx; p[4] = opts & 0xFF; p[5] = opts >> 8;
    return hci_send_cmd(0x2032, p, 6);
}

int hci_le_read_remote_features(uint16_t conn) {
    uint8_t p[2] = {conn & 0xFF, conn >> 8};
    return hci_send_cmd(0x2016, p, 2);
}

int hci_le_conn_update(uint16_t conn, uint16_t min_int, uint16_t max_int,
                       uint16_t latency, uint16_t timeout, uint16_t min_ce, uint16_t max_ce) {
    uint8_t p[14];
    p[0] = conn & 0xFF; p[1] = conn >> 8;
    p[2] = min_int & 0xFF; p[3] = min_int >> 8;
    p[4] = max_int & 0xFF; p[5] = max_int >> 8;
    p[6] = latency & 0xFF; p[7] = latency >> 8;
    p[8] = timeout & 0xFF; p[9] = timeout >> 8;
    p[10] = min_ce & 0xFF; p[11] = min_ce >> 8;
    p[12] = max_ce & 0xFF; p[13] = max_ce >> 8;
    return hci_send_cmd(0x2013, p, 14);
}

int hci_le_rand(uint8_t *random_buf) {
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(0x2017, NULL, 0, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 8) memcpy(random_buf, rsp.params, 8);
    return ret;
}

int hci_le_encrypt(const uint8_t *key, const uint8_t *plain, uint8_t *cipher) {
    uint8_t p[32];
    memcpy(p, key, 16); memcpy(p + 16, plain, 16);
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(0x2018, p, 32, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 16) memcpy(cipher, rsp.params, 16);
    return ret;
}

int hci_le_ltk_reply(uint16_t conn, const uint8_t *ltk) {
    uint8_t p[18];
    p[0] = conn & 0xFF; p[1] = conn >> 8;
    memcpy(p + 2, ltk, 16);
    return hci_send_cmd(0x201A, p, 18);
}

int hci_le_ltk_neg_reply(uint16_t conn) {
    uint8_t p[2] = {conn & 0xFF, conn >> 8};
    return hci_send_cmd(0x201B, p, 2);
}

int hci_read_local_version(uint8_t *version) {
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(0x1001, NULL, 0, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 8 && version) memcpy(version, rsp.params, 8);
    return ret;
}

int hci_read_bd_addr(uint8_t *addr) {
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(0x1009, NULL, 0, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 6 && addr) memcpy(addr, rsp.params, 6);
    return ret;
}

int hci_disconnect(uint16_t conn, uint8_t reason) {
    uint8_t p[3] = {conn & 0xFF, conn >> 8, reason};
    return hci_send_cmd(0x0406, p, 3);
}

int hci_reset(void) {
    return hci_send_cmd_sync(0x0C03, NULL, 0, NULL, 2000);
}

int hci_le_set_event_mask(const uint8_t *mask) {
    return hci_send_cmd(0x2001, mask, 8);
}

int hci_le_read_buffer_size(uint16_t *pkt_len, uint8_t *max_pkts) {
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(0x2002, NULL, 0, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 3) {
        if (pkt_len) *pkt_len = rsp.params[0] | (rsp.params[1] << 8);
        if (max_pkts) *max_pkts = rsp.params[2];
    }
    return ret;
}

int hci_le_set_random_addr(const uint8_t *addr) {
    return hci_send_cmd(0x2005, addr, 6);
}

/* =====================================================================
 * ISO (LE Audio) commands — wire format per BT Core Spec v5.4 Vol 4
 * Part E, using the BTDM v1.4.0 controller's HOST HCI table opcodes
 * (hci_cmd_handler_table @ 0x5bca8): 0x204B/0x204D/0x2051/0x2052/0x2053.
 * The 0x2060–0x206F range is the ISO/system table, NOT host-reachable;
 * the terminate_big / big_create_sync / big_terminate_sync encoders
 * below are kept for reference only and must not be sent to the host.
 * ===================================================================== */

/* 3-byte little-endian helper for microsecond SDU intervals. */
static void put_u24(uint8_t *dst, uint32_t v) {
    dst[0] = v & 0xFF;
    dst[1] = (v >> 8) & 0xFF;
    dst[2] = (v >> 16) & 0xFF;
}

int hci_le_set_cig_params(const hci_cig_params_t *p) {
    if (p == NULL || p->num_cis == 0 || p->cis == NULL)
        return -1;
    /* 15-byte header + 11 bytes per CIS (final spec layout). */
    uint8_t buf[15 + 11 * 8]; /* support up to 8 CIS in a CIG */
    uint16_t n = 0;

    buf[n++] = p->cig_id;
    put_u24(&buf[n], p->sdu_interval_c_to_p);
    n += 3;
    put_u24(&buf[n], p->sdu_interval_p_to_c);
    n += 3;
    buf[n++] = p->worst_case_sca;
    buf[n++] = p->packing;
    buf[n++] = p->framing;
    buf[n++] = p->max_transport_latency_c_to_p & 0xFF;
    buf[n++] = (p->max_transport_latency_c_to_p >> 8) & 0xFF;
    buf[n++] = p->max_transport_latency_p_to_c & 0xFF;
    buf[n++] = (p->max_transport_latency_p_to_c >> 8) & 0xFF;
    buf[n++] = p->num_cis;

    for (uint8_t i = 0; i < p->num_cis && i < 8; i++) {
        const hci_cis_params_t *c = &p->cis[i];
        buf[n++] = c->cis_id;
        buf[n++] = c->max_sdu_c_to_p & 0xFF;
        buf[n++] = (c->max_sdu_c_to_p >> 8) & 0xFF;
        buf[n++] = c->max_sdu_p_to_c & 0xFF;
        buf[n++] = (c->max_sdu_p_to_c >> 8) & 0xFF;
        buf[n++] = c->max_pdu_c_to_p;
        buf[n++] = c->max_pdu_p_to_c;
        buf[n++] = c->phy_c_to_p;
        buf[n++] = c->phy_p_to_c;
        buf[n++] = c->max_burst_c_to_p;
        buf[n++] = c->max_burst_p_to_c;
    }
    return hci_send_cmd(HCI_LE_SET_CIG_PARAMS, buf, n);
}

int hci_le_create_cis(uint8_t num_cis, const hci_cis_conn_t *cis) {
    if (num_cis == 0 || cis == NULL || num_cis > 16)
        return -1;
    uint8_t buf[1 + 4 * 16];
    uint16_t n = 0;
    buf[n++] = num_cis;
    for (uint8_t i = 0; i < num_cis; i++) {
        buf[n++] = cis[i].cis_handle & 0xFF;
        buf[n++] = (cis[i].cis_handle >> 8) & 0xFF;
        buf[n++] = cis[i].acl_handle & 0xFF;
        buf[n++] = (cis[i].acl_handle >> 8) & 0xFF;
    }
    return hci_send_cmd(HCI_LE_CREATE_CIS, buf, n);
}

int hci_le_remove_cig(uint8_t cig_id) {
    return hci_send_cmd(HCI_LE_REMOVE_CIG, &cig_id, 1);
}

int hci_le_accept_cis_request(uint16_t cis_handle) {
    uint8_t p[2] = {cis_handle & 0xFF, (cis_handle >> 8) & 0xFF};
    return hci_send_cmd(HCI_LE_ACCEPT_CIS_REQUEST, p, 2);
}

int hci_le_reject_cis_request(uint16_t cis_handle, uint8_t reason) {
    uint8_t p[3] = {cis_handle & 0xFF, (cis_handle >> 8) & 0xFF, reason};
    return hci_send_cmd(HCI_LE_REJECT_CIS_REQUEST, p, 3);
}

int hci_le_create_bis(const hci_big_params_t *p) {
    if (p == NULL || (p->encryption && p->broadcast_code == NULL))
        return -1;
    uint8_t buf[31];
    uint16_t n = 0;
    buf[n++] = p->big_handle;
    buf[n++] = p->adv_handle;
    buf[n++] = p->num_bis;
    put_u24(&buf[n], p->sdu_interval);
    n += 3;
    buf[n++] = p->max_sdu & 0xFF;
    buf[n++] = (p->max_sdu >> 8) & 0xFF;
    buf[n++] = p->max_transport_latency & 0xFF;
    buf[n++] = (p->max_transport_latency >> 8) & 0xFF;
    buf[n++] = p->rtn;
    buf[n++] = p->phy;
    buf[n++] = p->packing;
    buf[n++] = p->framing;
    buf[n++] = p->encryption;
    if (p->encryption)
        memcpy(&buf[n], p->broadcast_code, 16);
    else
        memset(&buf[n], 0, 16);
    n += 16;
    return hci_send_cmd(HCI_LE_CREATE_BIS, buf, n);
}

int hci_le_terminate_big(uint8_t big_handle, uint8_t reason) {
    uint8_t p[2] = {big_handle, reason};
    return hci_send_cmd(HCI_LE_TERMINATE_BIG, p, 2);
}

/* NOTE: BIG Create Sync (0x206B) is an ISO/system-table command, not a
 * host HCI opcode — this encoder is kept for reference only and must not
 * be sent to the host HCI path. */
int hci_le_big_create_sync(uint8_t big_handle, uint16_t sync_handle,
                           uint8_t encryption, const uint8_t *broadcast_code,
                           uint8_t mse, uint16_t big_sync_timeout,
                           uint8_t num_bis, const uint8_t *bis) {
    if (num_bis == 0 || bis == NULL || num_bis > 31)
        return -1;
    if (encryption && broadcast_code == NULL)
        return -1;
    uint8_t buf[24 + 31];
    uint16_t n = 0;
    buf[n++] = big_handle;
    buf[n++] = sync_handle & 0xFF;
    buf[n++] = (sync_handle >> 8) & 0xFF;
    buf[n++] = encryption;
    if (encryption)
        memcpy(&buf[n], broadcast_code, 16);
    else
        memset(&buf[n], 0, 16);
    n += 16;
    buf[n++] = mse;
    buf[n++] = big_sync_timeout & 0xFF;
    buf[n++] = (big_sync_timeout >> 8) & 0xFF;
    buf[n++] = num_bis;
    memcpy(&buf[n], bis, num_bis);
    n += num_bis;
    return hci_send_cmd(HCI_LE_BIG_CREATE_SYNC_SYS, buf, n);
}

int hci_le_big_terminate_sync(uint8_t big_handle) {
    return hci_send_cmd(HCI_LE_BIG_TERMINATE_SYNC, &big_handle, 1);
}

int hci_le_setup_iso_data_path(uint16_t conn_handle, uint8_t path_dir,
                               uint8_t path_id, uint8_t coding_format,
                               uint16_t company_id, uint16_t vendor_codec_id,
                               const uint8_t *controller_delay_3,
                               const uint8_t *codec_cfg, uint8_t codec_cfg_len) {
    uint8_t buf[16 + 255];
    uint16_t n = 0;
    buf[n++] = conn_handle & 0xFF;
    buf[n++] = (conn_handle >> 8) & 0xFF;
    buf[n++] = path_dir;
    buf[n++] = path_id;
    buf[n++] = coding_format;
    buf[n++] = company_id & 0xFF;
    buf[n++] = (company_id >> 8) & 0xFF;
    buf[n++] = vendor_codec_id & 0xFF;
    buf[n++] = (vendor_codec_id >> 8) & 0xFF;
    if (controller_delay_3) {
        memcpy(&buf[n], controller_delay_3, 3);
    } else {
        buf[n] = 0;
        buf[n + 1] = 0;
        buf[n + 2] = 0;
    }
    n += 3;
    buf[n++] = codec_cfg_len;
    if (codec_cfg_len > 0 && codec_cfg)
        memcpy(&buf[n], codec_cfg, codec_cfg_len);
    n += codec_cfg_len;
    return hci_send_cmd(HCI_LE_SETUP_ISO_DATA_PATH, buf, n);
}

int hci_le_remove_iso_data_path(uint16_t conn_handle, uint8_t path_dir) {
    uint8_t p[3] = {conn_handle & 0xFF, (conn_handle >> 8) & 0xFF, path_dir};
    return hci_send_cmd(HCI_LE_REMOVE_ISO_DATA_PATH, p, 3);
}
