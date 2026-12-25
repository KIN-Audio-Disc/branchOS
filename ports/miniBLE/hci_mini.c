/* SPDX-License-Identifier: BSD-3-Clause */
#include "hci_mini.h"
#include "mini_iso.h"
#include "radio_mini.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#if defined(MINI_BLE_HOST_TEST)
#include <unistd.h>
__attribute__((always_inline)) static inline void sync_delay_ms(uint32_t ms) {
    usleep(ms * 1000);
}
#else
#include "nsx_core.h"
/* Bare metal: poll the radio driver between bounded hardware waits. The D2M
 * mailbox ISR sets pending work; radio_mini_poll() drains it before each
 * delay so the HCI command-complete path cannot be starved by a task that
 * does not exist in this image (see hci_send_cmd_sync). */
#define SYNC_DELAY_MAX_MS 10U
__attribute__((always_inline)) static inline void sync_delay_ms(uint32_t ms) {
    const uint32_t bounded = (ms > SYNC_DELAY_MAX_MS) ? SYNC_DELAY_MAX_MS : ms;
    if (bounded != 0U) {
        nsx_delay_us(bounded * 1000U);
    }
}
#endif

#define HCI_EVT_CODE(evt) ((evt)[0])
#define LE_SUBEVT(evt) ((evt)[1])

#define HCI_PKT_CMD 0x01
#define HCI_PKT_ACL 0x02
#define HCI_PKT_EVT 0x04
#define HCI_PKT_ISO 0x05

#define HCI_EVT_CMD_COMPLETE 0x0E
#define HCI_EVT_CMD_STATUS 0x0F
#define HCI_EVT_LE_META 0x3E
#define HCI_EVT_DISCONNECT 0x05
#define HCI_EVT_NUM_COMP_PKTS 0x13

#define HCI_LE_CONN_COMPLETE 0x01
#define HCI_LE_ADV_REPORT 0x02
#define HCI_LE_CONN_UPDATE 0x03
#define HCI_LE_READ_REMOTE_FEAT 0x04
#define HCI_LE_PHY_UPDATE 0x06
#define HCI_LE_ENHANCED_CONN 0x0A
#define HCI_LE_DATA_LEN_CHANGE 0x07
#define HCI_LE_LTK_REQUEST 0x09

static hci_evt_cb_t s_evt_cb;
static hci_acl_cb_t s_acl_cb;

volatile mini_ble_health_t g_mini_ble_health;

static struct {
    volatile bool pending;
    uint16_t opcode;
    uint8_t status;
    uint8_t params[256];
    uint16_t param_len;
    volatile bool done;
} s_sync;

void hci_mini_radio_rx(const uint8_t *data, uint16_t len) {
    if (len == 0)
        return;
    uint8_t pkt_type = data[0];

    if (pkt_type == HCI_PKT_ACL && len >= 5 && s_acl_cb) {
        uint16_t conn_handle = data[1] | ((data[2] & 0x0F) << 8);
        uint16_t acl_len = data[3] | (data[4] << 8);
        uint16_t data_len = len - 5;
        if (data_len > acl_len)
            data_len = acl_len;
        /* The callback chain (miniBLE.c process_acl_data) strips the 4-byte
         * L2CAP header and demuxes by CID — pass the full L2CAP frame. */
        s_acl_cb(conn_handle, data + 5, data_len);
        return;
    }

    /* HCI ISO data packets (BT Core Spec v5.x Vol 4 Part E §5.4.5) carry
     * LE Audio SDUs on a CIS handle: Connection_Handle (2, bits 12-13 = PB
     * flag — masked like the ACL branch), Data_Total_Length (2), then the
     * ISO data load. Route the payload straight to the ISO SDU ring — ISO
     * is not L2CAP, so it must NOT go through the ACL callback. */
    if (pkt_type == HCI_PKT_ISO && len >= 5) {
        uint16_t conn_handle = data[1] | ((data[2] & 0x0F) << 8);
        uint16_t iso_len = data[3] | (data[4] << 8);
        uint16_t data_len = len - 5;
        if (data_len > iso_len)
            data_len = iso_len;
        mini_iso_handle_acl_iso(conn_handle, data + 5, data_len);
        return;
    }

    if (pkt_type == HCI_PKT_EVT) {
        const uint8_t *evt = data + 1;
        uint16_t evt_len = len - 1;

        if (evt_len < 1)
            return;
        uint8_t code = HCI_EVT_CODE(evt);

        g_mini_ble_health.hci_events++;
        if (code == HCI_EVT_CMD_COMPLETE) {
            g_mini_ble_health.hci_cmd_compl++;
            if (evt_len >= 5 && evt[5] != 0U)
                g_mini_ble_health.hci_cmd_status_err++;
        }

        if (code == HCI_EVT_CMD_COMPLETE && evt_len >= 5) {
            uint16_t rsp_opcode = evt[3] | (evt[4] << 8);
#ifndef MINI_BLE_HOST_TEST
            printf("[HCI] cmd-complete 0x%04X status=0x%02X\n", rsp_opcode, evt[5]);
#endif
            if (s_sync.pending && rsp_opcode == s_sync.opcode) {
                s_sync.status = evt[5];
                s_sync.param_len = evt_len - 6;
                if (s_sync.param_len > sizeof(s_sync.params))
                    s_sync.param_len = sizeof(s_sync.params);
                memcpy(s_sync.params, evt + 6, s_sync.param_len);
                s_sync.done = true;
            }
        }

        if (s_evt_cb)
            s_evt_cb(evt, evt_len);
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
    if (param_len > 0)
        memcpy(buf + 2, params, param_len);
    return radio_mini_hci_send(buf, sizeof(buf));
}

int hci_send_cmd_sync(uint16_t opcode, const uint8_t *params, uint16_t param_len,
                      hci_cmd_complete_t *rsp, uint32_t timeout_ms) {
    s_sync.pending = true;
    s_sync.opcode = opcode;
    s_sync.done = false;

    int ret = hci_send_cmd(opcode, params, param_len);
    if (ret != 0) {
        s_sync.pending = false;
        return ret;
    }

    uint32_t elapsed = 0;
    while (!s_sync.done && elapsed < timeout_ms) {
        radio_mini_poll();
        sync_delay_ms(1);
        elapsed++;
    }
    s_sync.pending = false;

    if (!s_sync.done)
        return -4;
    if (rsp) {
        rsp->opcode = opcode;
        rsp->status = s_sync.status;
        rsp->param_len = s_sync.param_len;
        memcpy(rsp->params, s_sync.params, s_sync.param_len);
    }
    return 0;
}

/* Bounded HCI event drain (flow control): yield to the scheduler so the
 * deferred D2M RX event bit reaches ipc_rx_task (pri 4) and the controller's
 * command-complete events for previously sent commands are consumed. The
 * BTDM v1.4.0 controller holds only 1-3 HCI commands in its buffer; a
 * fire-and-forget burst overflows it and the trailing commands (the
 * advertising ones) are silently dropped. Draining between commands keeps the
 * controller's command buffer under the limit (parity with Cordio, which
 * waits for every command-complete before sending the next command). No-op
 * in host tests: the mock radio never answers and has no controller state. */
void hci_drain_events(uint32_t ms) {
#if defined(MINI_BLE_HOST_TEST)
    (void)ms;
#else
    uint32_t elapsed = 0;
    while (elapsed < ms) {
        radio_mini_poll();
        sync_delay_ms(1);
        elapsed++;
    }
#endif
}

int hci_le_set_adv_params(uint16_t min_int, uint16_t max_int, uint8_t type, uint8_t own_addr,
                          uint8_t peer_addr_type, const uint8_t *peer_addr, uint8_t chan_map,
                          uint8_t filter) {
    uint8_t p[15];
    p[0] = min_int & 0xFF;
    p[1] = min_int >> 8;
    p[2] = max_int & 0xFF;
    p[3] = max_int >> 8;
    p[4] = type;
    p[5] = own_addr;
    p[6] = peer_addr_type;
    if (peer_addr)
        memcpy(p + 7, peer_addr, 6);
    else
        memset(p + 7, 0, 6);
    p[13] = chan_map;
    p[14] = filter;
    return hci_send_cmd(0x2006, p, 15);
}

int hci_le_set_adv_data(const uint8_t *data, uint8_t len) {
    if (len > 31)
        len = 31;
    uint8_t p[32];
    p[0] = len;
    if (len > 0)
        memcpy(p + 1, data, len);
    return hci_send_cmd(0x2008, p, len + 1);
}

int hci_le_set_scan_rsp_data(const uint8_t *data, uint8_t len) {
    if (len > 31)
        len = 31;
    uint8_t p[32];
    p[0] = len;
    if (len > 0)
        memcpy(p + 1, data, len);
    return hci_send_cmd(0x2009, p, len + 1);
}

int hci_le_set_adv_enable(bool enable) {
    uint8_t p = enable ? 1 : 0;
    return hci_send_cmd(0x200A, &p, 1);
}

int hci_le_set_scan_params(uint8_t type, uint16_t interval, uint16_t window, uint8_t own_addr,
                           uint8_t filter) {
    uint8_t p[7];
    p[0] = type;
    p[1] = interval & 0xFF;
    p[2] = interval >> 8;
    p[3] = window & 0xFF;
    p[4] = window >> 8;
    p[5] = own_addr;
    p[6] = filter;
    return hci_send_cmd(0x200B, p, 7);
}

int hci_le_set_scan_enable(bool enable, bool filter_dups) {
    uint8_t p[2] = {enable ? 1 : 0, filter_dups ? 1 : 0};
    return hci_send_cmd(0x200C, p, 2);
}

int hci_le_create_conn(uint16_t interval, uint16_t window, uint8_t init_filter, uint8_t peer_type,
                       const uint8_t *peer, uint8_t own_type, uint16_t min_int, uint16_t max_int,
                       uint16_t latency, uint16_t timeout, uint16_t min_ce, uint16_t max_ce) {
    uint8_t p[25];
    p[0] = interval & 0xFF;
    p[1] = interval >> 8;
    p[2] = window & 0xFF;
    p[3] = window >> 8;
    p[4] = init_filter;
    p[5] = peer_type;
    if (peer)
        memcpy(p + 6, peer, 6);
    else
        memset(p + 6, 0, 6);
    p[12] = own_type;
    p[13] = min_int & 0xFF;
    p[14] = min_int >> 8;
    p[15] = max_int & 0xFF;
    p[16] = max_int >> 8;
    p[17] = latency & 0xFF;
    p[18] = latency >> 8;
    p[19] = timeout & 0xFF;
    p[20] = timeout >> 8;
    p[21] = min_ce & 0xFF;
    p[22] = min_ce >> 8;
    p[23] = max_ce & 0xFF;
    p[24] = max_ce >> 8;
    return hci_send_cmd(0x200D, p, 25);
}

int hci_le_set_phy(uint16_t conn, uint8_t tx, uint8_t rx, uint16_t opts) {
    uint8_t p[6];
    p[0] = conn & 0xFF;
    p[1] = conn >> 8;
    p[2] = tx;
    p[3] = rx;
    p[4] = opts & 0xFF;
    p[5] = opts >> 8;
    return hci_send_cmd(0x2032, p, 6);
}

int hci_le_read_remote_features(uint16_t conn) {
    uint8_t p[2] = {conn & 0xFF, conn >> 8};
    return hci_send_cmd(0x2016, p, 2);
}

int hci_le_conn_update(uint16_t conn, uint16_t min_int, uint16_t max_int, uint16_t latency,
                       uint16_t timeout, uint16_t min_ce, uint16_t max_ce) {
    uint8_t p[14];
    p[0] = conn & 0xFF;
    p[1] = conn >> 8;
    p[2] = min_int & 0xFF;
    p[3] = min_int >> 8;
    p[4] = max_int & 0xFF;
    p[5] = max_int >> 8;
    p[6] = latency & 0xFF;
    p[7] = latency >> 8;
    p[8] = timeout & 0xFF;
    p[9] = timeout >> 8;
    p[10] = min_ce & 0xFF;
    p[11] = min_ce >> 8;
    p[12] = max_ce & 0xFF;
    p[13] = max_ce >> 8;
    return hci_send_cmd(0x2013, p, 14);
}

int hci_le_set_data_length(uint16_t conn, uint16_t tx_octets, uint16_t tx_time) {
    /* Core-4.2 payload: conn_handle + tx_octets + tx_time (the controller
     * ignores rx fields). Validate the host-side ranges before sending. */
    if (tx_octets < 27 || tx_octets > 251)
        return -1;
    if (tx_time < 328 || tx_time > 5264)
        return -1;
    uint8_t p[6];
    p[0] = conn & 0xFF;
    p[1] = conn >> 8;
    p[2] = tx_octets & 0xFF;
    p[3] = tx_octets >> 8;
    p[4] = tx_time & 0xFF;
    p[5] = tx_time >> 8;
    return hci_send_cmd(0x2022, p, 6);
}

int hci_le_rand(uint8_t *random_buf) {
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(0x2017, NULL, 0, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 8)
        memcpy(random_buf, rsp.params, 8);
    return ret;
}

int hci_le_encrypt(const uint8_t *key, const uint8_t *plain, uint8_t *cipher) {
    uint8_t p[32];
    memcpy(p, key, 16);
    memcpy(p + 16, plain, 16);
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(0x2018, p, 32, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 16)
        memcpy(cipher, rsp.params, 16);
    return ret;
}

int hci_le_ltk_reply(uint16_t conn, const uint8_t *ltk) {
    uint8_t p[18];
    p[0] = conn & 0xFF;
    p[1] = conn >> 8;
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
    if (ret == 0 && rsp.param_len >= 8 && version)
        memcpy(version, rsp.params, 8);
    return ret;
}

int hci_read_bd_addr(uint8_t *addr) {
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(0x1009, NULL, 0, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 6 && addr)
        memcpy(addr, rsp.params, 6);
    return ret;
}

int hci_disconnect(uint16_t conn, uint8_t reason) {
    uint8_t p[3] = {conn & 0xFF, conn >> 8, reason};
    return hci_send_cmd(0x0406, p, 3);
}

int hci_reset(void) {
    return hci_send_cmd_sync(0x0C03, NULL, 0, NULL, 9000);
}

int hci_le_set_event_mask(const uint8_t *mask) {
    return hci_send_cmd(0x2001, mask, 8);
}

int hci_le_read_buffer_size(uint16_t *pkt_len, uint8_t *max_pkts) {
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(0x2002, NULL, 0, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 3) {
        if (pkt_len)
            *pkt_len = rsp.params[0] | (rsp.params[1] << 8);
        if (max_pkts)
            *max_pkts = rsp.params[2];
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
int hci_le_big_create_sync(uint8_t big_handle, uint16_t sync_handle, uint8_t encryption,
                           const uint8_t *broadcast_code, uint8_t mse, uint16_t big_sync_timeout,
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

int hci_le_setup_iso_data_path(uint16_t conn_handle, uint8_t path_dir, uint8_t path_id,
                               uint8_t coding_format, uint16_t company_id, uint16_t vendor_codec_id,
                               const uint8_t *controller_delay_3, const uint8_t *codec_cfg,
                               uint8_t codec_cfg_len) {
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

/* =====================================================================
 * BLE 5.0+ HCI command encoders — Extended Advertising, Periodic
 * Advertising, PAwR, Extended Scanning and PA list.
 *
 * Wire formats follow the BT Core Spec v5.4 command parameter layouts
 * and the standard LE OCF opcodes verified against BTDM v1.4.0's host
 * command table (hci_cmd_handler_table @ 0x5bca8).
 * ===================================================================== */

#define HCI_EXT_ADV_DATA_MAX_LEN 251

int hci_le_set_ext_adv_params(const hci_le_ext_adv_params_t *p) {
    if (p == NULL)
        return -1;
    uint8_t buf[25];
    uint16_t n = 0;
    buf[n++] = p->adv_handle;
    buf[n++] = p->adv_event_properties & 0xFF;
    buf[n++] = (p->adv_event_properties >> 8) & 0xFF;
    buf[n++] = p->primary_adv_interval_min & 0xFF;
    buf[n++] = (p->primary_adv_interval_min >> 8) & 0xFF;
    buf[n++] = (p->primary_adv_interval_min >> 16) & 0xFF;
    buf[n++] = p->primary_adv_interval_max & 0xFF;
    buf[n++] = (p->primary_adv_interval_max >> 8) & 0xFF;
    buf[n++] = (p->primary_adv_interval_max >> 16) & 0xFF;
    buf[n++] = p->primary_adv_channel_map;
    buf[n++] = p->own_address_type;
    buf[n++] = p->peer_address_type;
    memcpy(&buf[n], p->peer_address, 6);
    n += 6;
    buf[n++] = p->adv_filter_policy;
    buf[n++] = (uint8_t)p->adv_tx_power;
    buf[n++] = p->primary_adv_phy;
    buf[n++] = p->secondary_adv_max_skip;
    buf[n++] = p->secondary_adv_phy;
    buf[n++] = p->adv_sid;
    buf[n++] = p->scan_req_notify_enable;
    return hci_send_cmd(HCI_LE_SET_EXT_ADV_PARAMS, buf, n);
}

int hci_le_set_ext_adv_data(uint8_t adv_handle, uint8_t operation, uint8_t fragment_preference,
                            const uint8_t *data, uint8_t len) {
    if (len > HCI_EXT_ADV_DATA_MAX_LEN)
        len = HCI_EXT_ADV_DATA_MAX_LEN;
    uint8_t buf[4 + HCI_EXT_ADV_DATA_MAX_LEN];
    uint16_t n = 0;
    buf[n++] = adv_handle;
    buf[n++] = operation;
    buf[n++] = fragment_preference;
    buf[n++] = len;
    if (len > 0 && data)
        memcpy(&buf[n], data, len);
    n += len;
    return hci_send_cmd(HCI_LE_SET_EXT_ADV_DATA, buf, n);
}

int hci_le_set_ext_scan_rsp_data(uint8_t adv_handle, uint8_t operation, uint8_t fragment_preference,
                                 const uint8_t *data, uint8_t len) {
    if (len > HCI_EXT_ADV_DATA_MAX_LEN)
        len = HCI_EXT_ADV_DATA_MAX_LEN;
    uint8_t buf[4 + HCI_EXT_ADV_DATA_MAX_LEN];
    uint16_t n = 0;
    buf[n++] = adv_handle;
    buf[n++] = operation;
    buf[n++] = fragment_preference;
    buf[n++] = len;
    if (len > 0 && data)
        memcpy(&buf[n], data, len);
    n += len;
    return hci_send_cmd(HCI_LE_SET_EXT_SCAN_RSP_DATA, buf, n);
}

int hci_le_set_ext_adv_enable(uint8_t enable, uint8_t num_sets, const hci_le_ext_adv_set_t *sets) {
    if (num_sets > 63)
        num_sets = 63;
    if (num_sets > 0 && sets == NULL)
        return -1;
    uint8_t buf[2 + 4 * 63];
    uint16_t n = 0;
    buf[n++] = enable;
    buf[n++] = num_sets;
    for (uint8_t i = 0; i < num_sets; i++) {
        buf[n++] = sets[i].adv_handle;
        buf[n++] = sets[i].duration & 0xFF;
        buf[n++] = (sets[i].duration >> 8) & 0xFF;
        buf[n++] = sets[i].max_events;
    }
    return hci_send_cmd(HCI_LE_SET_EXT_ADV_ENABLE, buf, n);
}

int hci_le_set_periodic_adv_params(const hci_le_periodic_adv_params_t *p) {
    if (p == NULL)
        return -1;
    uint8_t buf[7];
    uint16_t n = 0;
    buf[n++] = p->adv_handle;
    buf[n++] = p->min_interval & 0xFF;
    buf[n++] = (p->min_interval >> 8) & 0xFF;
    buf[n++] = p->max_interval & 0xFF;
    buf[n++] = (p->max_interval >> 8) & 0xFF;
    buf[n++] = p->adv_event_properties & 0xFF;
    buf[n++] = (p->adv_event_properties >> 8) & 0xFF;
    return hci_send_cmd(HCI_LE_SET_PERIODIC_ADV_PARAMS, buf, n);
}

int hci_le_set_periodic_adv_data(uint8_t adv_handle, uint8_t operation, const uint8_t *data,
                                 uint8_t len) {
    if (len > HCI_EXT_ADV_DATA_MAX_LEN)
        len = HCI_EXT_ADV_DATA_MAX_LEN;
    uint8_t buf[3 + HCI_EXT_ADV_DATA_MAX_LEN];
    uint16_t n = 0;
    buf[n++] = adv_handle;
    buf[n++] = operation;
    buf[n++] = len;
    if (len > 0 && data)
        memcpy(&buf[n], data, len);
    n += len;
    return hci_send_cmd(HCI_LE_SET_PERIODIC_ADV_DATA, buf, n);
}

int hci_le_set_periodic_adv_enable(uint8_t enable, uint8_t adv_handle) {
    uint8_t p[2] = {enable, adv_handle};
    return hci_send_cmd(HCI_LE_SET_PERIODIC_ADV_ENABLE, p, 2);
}

int hci_le_set_per_adv_params_v2(const hci_le_pawr_params_t *p) {
    /* num_response_slots is uint8_t (0..255), so an upper-bound check against
     * 0xFF would be vacuous and fails -Werror=type-limits on Linux GCC. */
    if (p == NULL || p->adv_handle > 0xEFU || p->num_subevents > 0x80U) {
        return -1;
    }
    if (p->num_subevents != 0U) {
        if (p->subevent_interval < 6U || p->response_slot_delay < 1U ||
            p->response_slot_spacing < 2U) {
            return -1;
        }
    }
    uint8_t buf[12];
    uint16_t n = 0;
    buf[n++] = p->adv_handle;
    buf[n++] = p->interval_min & 0xFF;
    buf[n++] = (p->interval_min >> 8) & 0xFF;
    buf[n++] = p->interval_max & 0xFF;
    buf[n++] = (p->interval_max >> 8) & 0xFF;
    buf[n++] = p->adv_properties & 0xFF;
    buf[n++] = (p->adv_properties >> 8) & 0xFF;
    buf[n++] = p->num_subevents;
    buf[n++] = p->subevent_interval;
    buf[n++] = p->response_slot_delay;
    buf[n++] = p->response_slot_spacing;
    buf[n++] = p->num_response_slots;
    return hci_send_cmd(HCI_LE_SET_PER_ADV_PARAMS_V2, buf, n);
}

static int encode_per_adv_subevent_data(uint8_t *buf, uint16_t *out_len, uint8_t adv_handle,
                                        uint8_t num_subevents,
                                        const hci_le_pawr_subevent_data_t *entries) {
    if (num_subevents == 0U || num_subevents > 15U || entries == NULL) {
        return -1;
    }
    uint16_t n = 0;
    buf[n++] = adv_handle;
    buf[n++] = num_subevents;
    for (uint8_t i = 0; i < num_subevents; i++) {
        const hci_le_pawr_subevent_data_t *e = &entries[i];
        if (e->data_len > 251U || (e->data_len > 0U && e->data == NULL)) {
            return -1;
        }
        if ((uint16_t)n + 4U + e->data_len > 255U) {
            return -1;
        }
        buf[n++] = e->subevent;
        buf[n++] = e->response_slot_start;
        buf[n++] = e->response_slot_count;
        buf[n++] = e->data_len;
        if (e->data_len > 0U) {
            memcpy(&buf[n], e->data, e->data_len);
            n = (uint16_t)(n + e->data_len);
        }
    }
    *out_len = n;
    return 0;
}

int hci_le_set_per_adv_subevent_data(uint8_t adv_handle, uint8_t num_subevents,
                                     const hci_le_pawr_subevent_data_t *entries) {
    uint8_t buf[255];
    uint16_t n = 0;
    if (encode_per_adv_subevent_data(buf, &n, adv_handle, num_subevents, entries) != 0)
        return -1;
    return hci_send_cmd(HCI_LE_SET_PER_ADV_SUBEVENT_DATA, buf, n);
}

int hci_le_set_per_adv_response_data(uint16_t sync_handle, uint16_t request_event,
                                     uint8_t request_subevent, uint8_t response_subevent,
                                     uint8_t response_slot, const uint8_t *data, uint8_t data_len) {
    if (sync_handle > 0x0EFFU || data_len > 251U || (data_len > 0U && data == NULL)) {
        return -1;
    }
    if ((unsigned)8U + (unsigned)data_len > 255U) {
        return -1;
    }
    uint8_t buf[255];
    uint16_t n = 0;
    buf[n++] = sync_handle & 0xFF;
    buf[n++] = (sync_handle >> 8) & 0xFF;
    buf[n++] = request_event & 0xFF;
    buf[n++] = (request_event >> 8) & 0xFF;
    buf[n++] = request_subevent;
    buf[n++] = response_subevent;
    buf[n++] = response_slot;
    buf[n++] = data_len;
    if (data_len > 0U) {
        memcpy(&buf[n], data, data_len);
        n = (uint16_t)(n + data_len);
    }
    return hci_send_cmd(HCI_LE_SET_PER_ADV_RESPONSE_DATA, buf, n);
}

int hci_le_set_per_sync_subevent(uint16_t sync_handle, uint16_t per_adv_properties,
                                 uint8_t num_subevents, const uint8_t *subevents) {
    if (sync_handle > 0x0EFFU || num_subevents == 0U || num_subevents > 127U || subevents == NULL) {
        return -1;
    }
    uint8_t buf[132];
    uint16_t n = 0;
    buf[n++] = sync_handle & 0xFF;
    buf[n++] = (sync_handle >> 8) & 0xFF;
    buf[n++] = per_adv_properties & 0xFF;
    buf[n++] = (per_adv_properties >> 8) & 0xFF;
    buf[n++] = num_subevents;
    memcpy(&buf[n], subevents, num_subevents);
    n = (uint16_t)(n + num_subevents);
    return hci_send_cmd(HCI_LE_SET_PER_SYNC_SUBEVENT, buf, n);
}

int hci_le_set_ext_scan_params(const hci_le_ext_scan_params_t *p) {
    if (p == NULL)
        return -1;
    uint8_t buf[3 + 2 * 5]; /* header + one 5-byte block per PHY bit */
    uint16_t n = 0;
    buf[n++] = p->own_address_type;
    buf[n++] = p->scanning_filter_policy;
    buf[n++] = p->scanning_phys;
    for (uint8_t i = 0; i < 2; i++) {
        if (!(p->scanning_phys & (1u << i)))
            continue;
        buf[n++] = p->phy[i].scan_type;
        buf[n++] = p->phy[i].scan_interval & 0xFF;
        buf[n++] = (p->phy[i].scan_interval >> 8) & 0xFF;
        buf[n++] = p->phy[i].scan_window & 0xFF;
        buf[n++] = (p->phy[i].scan_window >> 8) & 0xFF;
    }
    return hci_send_cmd(HCI_LE_SET_EXT_SCAN_PARAMS, buf, n);
}

int hci_le_set_ext_scan_enable(const hci_le_ext_scan_enable_t *p) {
    if (p == NULL)
        return -1;
    uint8_t buf[6];
    uint16_t n = 0;
    buf[n++] = p->enable;
    buf[n++] = p->filter_duplicates;
    buf[n++] = p->duration & 0xFF;
    buf[n++] = (p->duration >> 8) & 0xFF;
    buf[n++] = p->period & 0xFF;
    buf[n++] = (p->period >> 8) & 0xFF;
    return hci_send_cmd(HCI_LE_SET_EXT_SCAN_ENABLE, buf, n);
}

int hci_le_ext_create_conn(uint8_t init_filter, uint8_t own_addr_type, uint8_t peer_addr_type,
                           const uint8_t *peer_addr, uint8_t init_phys,
                           const hci_le_ext_conn_phy_t *phy_params) {
    if (phy_params == NULL)
        return -1;
    uint8_t buf[10 + 3 * 16]; /* header + one 16-byte block per PHY bit */
    uint16_t n = 0;
    buf[n++] = init_filter;
    buf[n++] = own_addr_type;
    buf[n++] = peer_addr_type;
    if (peer_addr)
        memcpy(&buf[n], peer_addr, 6);
    else
        memset(&buf[n], 0, 6);
    n += 6;
    buf[n++] = init_phys;
    for (uint8_t i = 0; i < 3; i++) {
        if (!(init_phys & (1u << i)))
            continue;
        buf[n++] = phy_params->scan_interval & 0xFF;
        buf[n++] = (phy_params->scan_interval >> 8) & 0xFF;
        buf[n++] = phy_params->scan_window & 0xFF;
        buf[n++] = (phy_params->scan_window >> 8) & 0xFF;
        buf[n++] = phy_params->conn_interval_min & 0xFF;
        buf[n++] = (phy_params->conn_interval_min >> 8) & 0xFF;
        buf[n++] = phy_params->conn_interval_max & 0xFF;
        buf[n++] = (phy_params->conn_interval_max >> 8) & 0xFF;
        buf[n++] = phy_params->conn_latency & 0xFF;
        buf[n++] = (phy_params->conn_latency >> 8) & 0xFF;
        buf[n++] = phy_params->supervision_timeout & 0xFF;
        buf[n++] = (phy_params->supervision_timeout >> 8) & 0xFF;
        buf[n++] = phy_params->min_ce_length & 0xFF;
        buf[n++] = (phy_params->min_ce_length >> 8) & 0xFF;
        buf[n++] = phy_params->max_ce_length & 0xFF;
        buf[n++] = (phy_params->max_ce_length >> 8) & 0xFF;
    }
    return hci_send_cmd(HCI_LE_EXT_CREATE_CONN, buf, n);
}

int hci_le_ext_create_conn_v2(uint8_t adv_handle, uint8_t subevent, uint8_t init_filter,
                              uint8_t own_addr_type, uint8_t peer_addr_type,
                              const uint8_t *peer_addr, uint8_t init_phys,
                              const hci_le_ext_conn_phy_t *phy_params) {
    if (phy_params == NULL || adv_handle > 0xEFU || subevent > 0x7FU) {
        return -1;
    }
    uint8_t buf[12 + 3 * 16];
    uint16_t n = 0;
    buf[n++] = adv_handle;
    buf[n++] = subevent;
    buf[n++] = init_filter;
    buf[n++] = own_addr_type;
    buf[n++] = peer_addr_type;
    if (peer_addr)
        memcpy(&buf[n], peer_addr, 6);
    else
        memset(&buf[n], 0, 6);
    n = (uint16_t)(n + 6U);
    buf[n++] = init_phys;
    for (uint8_t i = 0; i < 3; i++) {
        if (!(init_phys & (1u << i)))
            continue;
        buf[n++] = phy_params->scan_interval & 0xFF;
        buf[n++] = (phy_params->scan_interval >> 8) & 0xFF;
        buf[n++] = phy_params->scan_window & 0xFF;
        buf[n++] = (phy_params->scan_window >> 8) & 0xFF;
        buf[n++] = phy_params->conn_interval_min & 0xFF;
        buf[n++] = (phy_params->conn_interval_min >> 8) & 0xFF;
        buf[n++] = phy_params->conn_interval_max & 0xFF;
        buf[n++] = (phy_params->conn_interval_max >> 8) & 0xFF;
        buf[n++] = phy_params->conn_latency & 0xFF;
        buf[n++] = (phy_params->conn_latency >> 8) & 0xFF;
        buf[n++] = phy_params->supervision_timeout & 0xFF;
        buf[n++] = (phy_params->supervision_timeout >> 8) & 0xFF;
        buf[n++] = phy_params->min_ce_length & 0xFF;
        buf[n++] = (phy_params->min_ce_length >> 8) & 0xFF;
        buf[n++] = phy_params->max_ce_length & 0xFF;
        buf[n++] = (phy_params->max_ce_length >> 8) & 0xFF;
    }
    return hci_send_cmd(HCI_LE_EXT_CREATE_CONN_V2, buf, n);
}

int hci_le_periodic_adv_create_sync(uint8_t options, uint8_t adv_sid, uint8_t adv_addr_type,
                                    const uint8_t *adv_addr, uint16_t skip, uint16_t sync_timeout,
                                    uint8_t sync_cte_type) {
    uint8_t buf[14];
    uint16_t n = 0;
    buf[n++] = options;
    buf[n++] = adv_sid;
    buf[n++] = adv_addr_type;
    if (adv_addr)
        memcpy(&buf[n], adv_addr, 6);
    else
        memset(&buf[n], 0, 6);
    n += 6;
    buf[n++] = skip & 0xFF;
    buf[n++] = (skip >> 8) & 0xFF;
    buf[n++] = sync_timeout & 0xFF;
    buf[n++] = (sync_timeout >> 8) & 0xFF;
    buf[n++] = sync_cte_type;
    return hci_send_cmd(HCI_LE_PERIODIC_ADV_CREATE_SYNC, buf, n);
}

int hci_le_periodic_adv_create_sync_cancel(void) {
    return hci_send_cmd(HCI_LE_PERIODIC_ADV_CREATE_SYNC_CANCEL, NULL, 0);
}

int hci_le_periodic_adv_terminate_sync(uint16_t sync_handle) {
    uint8_t p[2] = {sync_handle & 0xFF, (sync_handle >> 8) & 0xFF};
    return hci_send_cmd(HCI_LE_PERIODIC_ADV_TERMINATE_SYNC, p, 2);
}

static int pa_list_entry_cmd(uint16_t opcode, const hci_le_pa_list_entry_t *entry) {
    if (entry == NULL)
        return -1;
    uint8_t buf[8];
    uint16_t n = 0;
    buf[n++] = entry->adv_addr_type;
    memcpy(&buf[n], entry->adv_addr, 6);
    n += 6;
    buf[n++] = entry->adv_sid;
    return hci_send_cmd(opcode, buf, n);
}

int hci_le_add_device_to_pa_list(const hci_le_pa_list_entry_t *entry) {
    return pa_list_entry_cmd(HCI_LE_ADD_DEVICE_TO_PA_LIST, entry);
}

int hci_le_remove_device_from_pa_list(const hci_le_pa_list_entry_t *entry) {
    return pa_list_entry_cmd(HCI_LE_REMOVE_DEVICE_FROM_PA_LIST, entry);
}

int hci_le_clear_pa_list(void) {
    return hci_send_cmd(HCI_LE_CLEAR_PA_LIST, NULL, 0);
}

int hci_le_read_pa_list_size(uint8_t *total, uint8_t *used) {
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(HCI_LE_READ_PA_LIST_SIZE, NULL, 0, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 1) {
        if (total)
            *total = rsp.params[0];
        if (used)
            *used = rsp.params[0];
    }
    return ret;
}

int hci_le_read_tx_power(int8_t *min_tx_power, int8_t *max_tx_power) {
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(HCI_LE_READ_TX_POWER, NULL, 0, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 2) {
        if (min_tx_power)
            *min_tx_power = (int8_t)rsp.params[0];
        if (max_tx_power)
            *max_tx_power = (int8_t)rsp.params[1];
    }
    return ret;
}

int hci_le_read_rf_path_compensation(int16_t *tx_path_comp, int16_t *rx_path_comp) {
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(HCI_LE_READ_RF_PATH_COMP, NULL, 0, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 4) {
        if (tx_path_comp)
            *tx_path_comp = (int16_t)(rsp.params[0] | (rsp.params[1] << 8));
        if (rx_path_comp)
            *rx_path_comp = (int16_t)(rsp.params[2] | (rsp.params[3] << 8));
    }
    return ret;
}

int hci_le_write_rf_path_compensation(int16_t tx_path_comp, int16_t rx_path_comp) {
    uint8_t p[4];
    p[0] = tx_path_comp & 0xFF;
    p[1] = (tx_path_comp >> 8) & 0xFF;
    p[2] = rx_path_comp & 0xFF;
    p[3] = (rx_path_comp >> 8) & 0xFF;
    return hci_send_cmd(HCI_LE_WRITE_RF_PATH_COMP, p, 4);
}

int hci_le_set_periodic_adv_rx_enable(uint16_t sync_handle, uint8_t enable) {
    uint8_t p[3] = {sync_handle & 0xFF, (sync_handle >> 8) & 0xFF, enable};
    return hci_send_cmd(HCI_LE_SET_PERIODIC_ADV_RX_ENABLE, p, 3);
}

int hci_le_read_local_features(uint8_t *features) {
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(HCI_LE_READ_LOCAL_FEATURES, NULL, 0, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 8 && features)
        memcpy(features, rsp.params, 8);
    return ret;
}

/* =====================================================================
 * Bluetooth Classic (BR/EDR) HCI command encoders
 * Standard Core Spec Vol 4 Part E wire formats.
 * ===================================================================== */

int hci_inquiry(uint8_t lap[3], uint8_t length, uint8_t num_responses) {
    uint8_t p[5];
    memcpy(p, lap, 3);
    p[3] = length;
    p[4] = num_responses;
    return hci_send_cmd(HCI_INQUIRY, p, 5);
}

int hci_inquiry_cancel(void) {
    return hci_send_cmd(HCI_INQUIRY_CANCEL, NULL, 0);
}

int hci_create_connection(const uint8_t bd_addr[6], uint16_t packet_type,
                          uint8_t page_scan_rep_mode, uint8_t page_scan_mode, uint16_t clock_offset,
                          uint8_t allow_role_switch) {
    uint8_t p[13];
    memcpy(p, bd_addr, 6);
    p[6] = packet_type & 0xFF;
    p[7] = (packet_type >> 8) & 0xFF;
    p[8] = page_scan_rep_mode;
    p[9] = page_scan_mode;
    p[10] = clock_offset & 0xFF;
    p[11] = (clock_offset >> 8) & 0xFF;
    p[12] = allow_role_switch;
    return hci_send_cmd(HCI_CREATE_CONNECTION, p, 13);
}

int hci_accept_connection_request(const uint8_t bd_addr[6], uint8_t role) {
    uint8_t p[7];
    memcpy(p, bd_addr, 6);
    p[6] = role;
    return hci_send_cmd(HCI_ACCEPT_CONNECTION_REQUEST, p, 7);
}

int hci_reject_connection_request(const uint8_t bd_addr[6], uint8_t reason) {
    uint8_t p[7];
    memcpy(p, bd_addr, 6);
    p[6] = reason;
    return hci_send_cmd(HCI_REJECT_CONNECTION_REQUEST, p, 7);
}

int hci_link_key_request_reply(const uint8_t bd_addr[6], const uint8_t link_key[16]) {
    uint8_t p[22];
    memcpy(p, bd_addr, 6);
    memcpy(p + 6, link_key, 16);
    return hci_send_cmd(HCI_LINK_KEY_REQUEST_REPLY, p, 22);
}

int hci_link_key_request_neg_reply(const uint8_t bd_addr[6]) {
    return hci_send_cmd(HCI_LINK_KEY_REQUEST_NEG_REPLY, bd_addr, 6);
}

int hci_authentication_requested(uint16_t handle) {
    uint8_t p[2] = {handle & 0xFF, (handle >> 8) & 0xFF};
    return hci_send_cmd(HCI_AUTHENTICATION_REQUESTED, p, 2);
}

int hci_set_connection_encryption(uint16_t handle, uint8_t enable) {
    uint8_t p[3] = {handle & 0xFF, (handle >> 8) & 0xFF, enable};
    return hci_send_cmd(HCI_SET_CONNECTION_ENCRYPTION, p, 3);
}

int hci_remote_name_request(const uint8_t bd_addr[6], uint8_t page_scan_rep_mode,
                            uint8_t page_scan_mode, uint16_t clock_offset) {
    uint8_t p[10];
    memcpy(p, bd_addr, 6);
    p[6] = page_scan_rep_mode;
    p[7] = page_scan_mode;
    p[8] = clock_offset & 0xFF;
    p[9] = (clock_offset >> 8) & 0xFF;
    return hci_send_cmd(HCI_REMOTE_NAME_REQUEST, p, 10);
}

int hci_remote_name_request_cancel(const uint8_t bd_addr[6]) {
    return hci_send_cmd(HCI_REMOTE_NAME_REQUEST_CANCEL, bd_addr, 6);
}

int hci_read_remote_supported_features(uint16_t handle) {
    uint8_t p[2] = {handle & 0xFF, (handle >> 8) & 0xFF};
    return hci_send_cmd(HCI_READ_REMOTE_SUPPORTED_FEATURES, p, 2);
}

int hci_read_remote_version_info(uint16_t handle) {
    uint8_t p[2] = {handle & 0xFF, (handle >> 8) & 0xFF};
    return hci_send_cmd(HCI_READ_REMOTE_VERSION_INFO, p, 2);
}

int hci_setup_synchronous_connection(uint16_t handle, uint32_t transmit_bandwidth,
                                     uint32_t receive_bandwidth, uint16_t max_latency,
                                     uint16_t voice_settings, uint8_t retransmission_effort,
                                     uint16_t packet_type) {
    uint8_t p[17];
    p[0] = handle & 0xFF;
    p[1] = (handle >> 8) & 0xFF;
    memcpy(p + 2, &transmit_bandwidth, 4);
    memcpy(p + 6, &receive_bandwidth, 4);
    p[10] = max_latency & 0xFF;
    p[11] = (max_latency >> 8) & 0xFF;
    p[12] = voice_settings & 0xFF;
    p[13] = (voice_settings >> 8) & 0xFF;
    p[14] = retransmission_effort;
    p[15] = packet_type & 0xFF;
    p[16] = (packet_type >> 8) & 0xFF;
    return hci_send_cmd(HCI_SETUP_SYNCHRONOUS_CONNECTION, p, 17);
}

int hci_accept_synchronous_connection(const uint8_t bd_addr[6], uint32_t transmit_bandwidth,
                                      uint32_t receive_bandwidth, uint16_t max_latency,
                                      uint16_t content_format, uint8_t retransmission_effort,
                                      uint16_t packet_type) {
    uint8_t p[23];
    memcpy(p, bd_addr, 6);
    memcpy(p + 6, &transmit_bandwidth, 4);
    memcpy(p + 10, &receive_bandwidth, 4);
    p[14] = max_latency & 0xFF;
    p[15] = (max_latency >> 8) & 0xFF;
    p[16] = content_format & 0xFF;
    p[17] = (content_format >> 8) & 0xFF;
    p[18] = retransmission_effort;
    p[19] = packet_type & 0xFF;
    p[20] = (packet_type >> 8) & 0xFF;
    p[21] = 0;
    p[22] = 0; /* air coding format: linear */
    return hci_send_cmd(HCI_ACCEPT_SYNCHRONOUS_CONNECTION, p, 23);
}

int hci_reject_synchronous_connection(const uint8_t bd_addr[6], uint8_t reason) {
    uint8_t p[7];
    memcpy(p, bd_addr, 6);
    p[6] = reason;
    return hci_send_cmd(HCI_REJECT_SYNCHRONOUS_CONNECTION, p, 7);
}

int hci_io_capability_request_reply(const uint8_t bd_addr[6], uint8_t io_capability,
                                    uint8_t oob_data, uint8_t auth_req) {
    uint8_t p[9];
    memcpy(p, bd_addr, 6);
    p[6] = io_capability;
    p[7] = oob_data;
    p[8] = auth_req;
    return hci_send_cmd(HCI_IO_CAPABILITY_REQUEST_REPLY, p, 9);
}

int hci_user_confirmation_request_reply(const uint8_t bd_addr[6]) {
    return hci_send_cmd(HCI_USER_CONFIRMATION_REQUEST_REPLY, bd_addr, 6);
}

int hci_user_confirmation_request_neg_reply(const uint8_t bd_addr[6]) {
    return hci_send_cmd(HCI_USER_CONFIRMATION_REQUEST_NEG, bd_addr, 6);
}

int hci_user_passkey_request_reply(const uint8_t bd_addr[6], uint32_t passkey) {
    uint8_t p[10];
    memcpy(p, bd_addr, 6);
    memcpy(p + 6, &passkey, 4);
    return hci_send_cmd(HCI_USER_PASSKEY_REQUEST_REPLY, p, 10);
}

int hci_user_passkey_request_neg_reply(const uint8_t bd_addr[6]) {
    return hci_send_cmd(HCI_USER_PASSKEY_REQUEST_NEG, bd_addr, 6);
}

int hci_hold_mode(uint16_t handle, uint16_t max_hold_period, uint16_t min_hold_period) {
    uint8_t p[6];
    p[0] = handle & 0xFF;
    p[1] = (handle >> 8) & 0xFF;
    p[2] = max_hold_period & 0xFF;
    p[3] = (max_hold_period >> 8) & 0xFF;
    p[4] = min_hold_period & 0xFF;
    p[5] = (min_hold_period >> 8) & 0xFF;
    return hci_send_cmd(HCI_HOLD_MODE, p, 6);
}

int hci_sniff_mode(uint16_t handle, uint16_t max_sniff_period, uint16_t min_sniff_period,
                   uint16_t sniff_attempt, uint16_t sniff_timeout) {
    uint8_t p[10];
    p[0] = handle & 0xFF;
    p[1] = (handle >> 8) & 0xFF;
    p[2] = max_sniff_period & 0xFF;
    p[3] = (max_sniff_period >> 8) & 0xFF;
    p[4] = min_sniff_period & 0xFF;
    p[5] = (min_sniff_period >> 8) & 0xFF;
    p[6] = sniff_attempt & 0xFF;
    p[7] = (sniff_attempt >> 8) & 0xFF;
    p[8] = sniff_timeout & 0xFF;
    p[9] = (sniff_timeout >> 8) & 0xFF;
    return hci_send_cmd(HCI_SNIFF_MODE, p, 10);
}

int hci_exit_sniff_mode(uint16_t handle) {
    uint8_t p[2] = {handle & 0xFF, (handle >> 8) & 0xFF};
    return hci_send_cmd(HCI_EXIT_SNIFF_MODE, p, 2);
}

int hci_qos_setup(uint16_t handle, uint8_t flags, uint8_t service_type, uint32_t token_rate,
                  uint32_t peak_bandwidth, uint32_t latency, uint32_t delay_variation) {
    uint8_t p[20];
    p[0] = handle & 0xFF;
    p[1] = (handle >> 8) & 0xFF;
    p[2] = flags;
    p[3] = service_type;
    memcpy(p + 4, &token_rate, 4);
    memcpy(p + 8, &peak_bandwidth, 4);
    memcpy(p + 12, &latency, 4);
    memcpy(p + 16, &delay_variation, 4);
    return hci_send_cmd(HCI_QOS_SETUP, p, 20);
}

int hci_switch_role(const uint8_t bd_addr[6], uint8_t role) {
    uint8_t p[7];
    memcpy(p, bd_addr, 6);
    p[6] = role;
    return hci_send_cmd(HCI_SWITCH_ROLE, p, 7);
}

int hci_write_scan_enable(uint8_t scan_enable) {
    return hci_send_cmd(HCI_WRITE_SCAN_ENABLE, &scan_enable, 1);
}

int hci_read_scan_enable(uint8_t *scan_enable) {
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(HCI_READ_SCAN_ENABLE, NULL, 0, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 1 && scan_enable)
        *scan_enable = rsp.params[0];
    return ret;
}

int hci_write_page_scan_activity(uint16_t interval, uint16_t window) {
    uint8_t p[4];
    p[0] = interval & 0xFF;
    p[1] = (interval >> 8) & 0xFF;
    p[2] = window & 0xFF;
    p[3] = (window >> 8) & 0xFF;
    return hci_send_cmd(HCI_WRITE_PAGE_SCAN_ACTIVITY, p, 4);
}

int hci_write_inquiry_scan_activity(uint16_t interval, uint16_t window) {
    uint8_t p[4];
    p[0] = interval & 0xFF;
    p[1] = (interval >> 8) & 0xFF;
    p[2] = window & 0xFF;
    p[3] = (window >> 8) & 0xFF;
    return hci_send_cmd(HCI_WRITE_INQUIRY_SCAN_ACTIVITY, p, 4);
}

int hci_write_class_of_device(uint32_t class_of_device) {
    uint8_t p[3];
    p[0] = class_of_device & 0xFF;
    p[1] = (class_of_device >> 8) & 0xFF;
    p[2] = (class_of_device >> 16) & 0xFF;
    return hci_send_cmd(HCI_WRITE_CLASS_OF_DEVICE, p, 3);
}

int hci_read_class_of_device(uint32_t *class_of_device) {
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(HCI_READ_CLASS_OF_DEVICE, NULL, 0, &rsp, 1000);
    if (ret == 0 && rsp.param_len >= 3 && class_of_device)
        *class_of_device = rsp.params[0] | (rsp.params[1] << 8) | (rsp.params[2] << 16);
    return ret;
}

int hci_write_local_name(const char *name) {
    uint8_t p[248];
    memset(p, 0, sizeof(p));
    size_t nlen = strlen(name);
    if (nlen >= sizeof(p))
        nlen = sizeof(p) - 1;
    memcpy(p, name, nlen);
    return hci_send_cmd(HCI_WRITE_LOCAL_NAME, p, sizeof(p));
}

int hci_read_local_name(char *name, uint8_t max_len) {
    hci_cmd_complete_t rsp;
    int ret = hci_send_cmd_sync(HCI_READ_LOCAL_NAME, NULL, 0, &rsp, 2000);
    if (ret == 0 && rsp.param_len > 0 && name) {
        uint8_t copy = rsp.param_len < max_len ? rsp.param_len : max_len - 1;
        memcpy(name, rsp.params, copy);
        name[copy] = 0;
    }
    return ret;
}

int hci_write_page_timeout(uint16_t timeout) {
    uint8_t p[2] = {timeout & 0xFF, (timeout >> 8) & 0xFF};
    return hci_send_cmd(HCI_WRITE_PAGE_TIMEOUT, p, 2);
}

int hci_write_connection_packet_type(uint16_t packet_type) {
    uint8_t p[2] = {packet_type & 0xFF, (packet_type >> 8) & 0xFF};
    return hci_send_cmd(HCI_WRITE_CONNECTION_PACKET_TYPE, p, 2);
}

int hci_write_link_supervision_timeout(uint16_t handle, uint16_t timeout) {
    uint8_t p[4];
    p[0] = handle & 0xFF;
    p[1] = (handle >> 8) & 0xFF;
    p[2] = timeout & 0xFF;
    p[3] = (timeout >> 8) & 0xFF;
    return hci_send_cmd(HCI_WRITE_LINK_SUPERVISION_TIMEOUT, p, 4);
}

int hci_write_auth_enable(uint8_t enable) {
    return hci_send_cmd(HCI_WRITE_AUTH_ENABLE, &enable, 1);
}

int hci_write_voice_settings(uint16_t settings) {
    uint8_t p[2] = {settings & 0xFF, (settings >> 8) & 0xFF};
    return hci_send_cmd(HCI_WRITE_VOICE_SETTINGS, p, 2);
}
