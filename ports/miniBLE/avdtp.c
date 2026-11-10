/* SPDX-License-Identifier: BSD-3-Clause */
/* AVDTP transport for miniBLE A2DP sink — implementation. */
#include "avdtp.h"
#include "l2cap_classic.h"
#include "radio_mini.h"
#include <string.h>

static avdtp_state_t s_state;
static uint16_t s_handle;
static uint8_t s_local_seid;
static uint8_t s_remote_seid;
static avdtp_sep_info_t s_seps[AVDTP_MAX_SEPS];
static int s_sep_count;

void avdtp_init(void) {
    s_state = AVDTP_STATE_IDLE;
    s_handle = 0;
    s_local_seid = 0;
    s_remote_seid = 0;
    s_sep_count = 0;
    memset(s_seps, 0, sizeof(s_seps));
}

/* Send an AVDTP signaling packet */
static int avdtp_send_signal(uint16_t handle, uint8_t sig_id, uint8_t msg_type,
                             const uint8_t *payload, uint16_t len) {
    /* AVDTP header: Transaction Label(4) | Packet Type(2) | Message Type(2) */
    /* For single packet: tx_label=0, packet_type=0 (single), msg_type */
    uint8_t hdr = (0 << 4) | (AVDTP_TYPE_SINGLE << 2) | (msg_type & 0x03);
    uint8_t pkt[4 + len];
    pkt[0] = hdr;
    pkt[1] = sig_id;
    if (len > 0)
        memcpy(pkt + 2, payload, len);

    /* Wrap in L2CAP */
    uint8_t acl[8 + 2 + len];
    uint16_t l2cap_len = 2 + len;
    acl[0] = handle & 0xFF;
    acl[1] = ((handle >> 8) & 0x0F) | 0x20;
    uint16_t acl_len = 4 + l2cap_len;
    acl[2] = acl_len & 0xFF;
    acl[3] = (acl_len >> 8) & 0xFF;
    /* L2CAP header: length(2) + CID(2) for AVDTP (0x0019) */
    acl[4] = l2cap_len & 0xFF;
    acl[5] = (l2cap_len >> 8) & 0xFF;
    acl[6] = 0x19;
    acl[7] = 0x00; /* AVDTP CID */
    memcpy(acl + 8, pkt, 2 + len);
    radio_mini_acl_send(handle, acl + 4, acl_len);
    return 0;
}

int avdtp_send_discover(uint16_t handle) {
    s_handle = handle;
    return avdtp_send_signal(handle, AVDTP_SIG_DISCOVER, 0x00, NULL, 0);
}

int avdtp_send_get_capabilities(uint16_t handle, uint8_t seid) {
    uint8_t payload[1] = {seid};
    return avdtp_send_signal(handle, AVDTP_SIG_GET_CAP, 0x00, payload, 1);
}

int avdtp_send_set_configuration(uint16_t handle, uint8_t int_seid, uint8_t acc_seid,
                                 const avdtp_sbc_config_t *sbc) {
    s_local_seid = int_seid;
    s_remote_seid = acc_seid;

    uint8_t payload[32];
    int n = 0;
    /* ACP SEID (7 bits) + INT SEID (7 bits) in 2 bytes */
    payload[n++] = (acc_seid << 2) | ((int_seid >> 5) & 0x03);
    payload[n++] = (int_seid << 3);

    /* Service Category: Media Transport (always present) */
    payload[n++] = (AVDTP_CAT_MEDIA_TRANSPORT << 4) | 0x00; /* length=0 */

    /* Service Category: Media Codec */
    payload[n++] = (AVDTP_CAT_CODEC_SPECIFIC << 4) | 0x06; /* length=6 */
    payload[n++] = (AVDTP_MEDIA_TYPE_AUDIO << 4) | AVDTP_CODEC_SBC;
    /* SBC codec info elements */
    payload[n++] = sbc->sampling_freq | sbc->channel_mode;
    payload[n++] = sbc->block_length | sbc->subbands | sbc->alloc_method;
    payload[n++] = sbc->min_bitpool;
    payload[n++] = sbc->max_bitpool;

    s_state = AVDTP_STATE_CONFIGURED;
    return avdtp_send_signal(handle, AVDTP_SIG_SET_CONFIG, 0x00, payload, n);
}

int avdtp_send_open(uint16_t handle, uint8_t seid) {
    uint8_t payload[1] = {seid};
    s_state = AVDTP_STATE_OPEN;
    return avdtp_send_signal(handle, AVDTP_SIG_OPEN, 0x00, payload, 1);
}

int avdtp_send_start(uint16_t handle) {
    /* Start requires at least one SEID */
    uint8_t payload[1] = {s_remote_seid};
    s_state = AVDTP_STATE_STREAMING;
    return avdtp_send_signal(handle, AVDTP_SIG_START, 0x00, payload, 1);
}

int avdtp_send_suspend(uint16_t handle) {
    uint8_t payload[1] = {s_remote_seid};
    s_state = AVDTP_STATE_OPEN;
    return avdtp_send_signal(handle, AVDTP_SIG_SUSPEND, 0x00, payload, 1);
}

int avdtp_send_close(uint16_t handle) {
    uint8_t payload[1] = {s_remote_seid};
    s_state = AVDTP_STATE_CLOSING;
    return avdtp_send_signal(handle, AVDTP_SIG_CLOSE, 0x00, payload, 1);
}

int avdtp_send_abort(uint16_t handle) {
    uint8_t payload[1] = {s_remote_seid};
    s_state = AVDTP_STATE_IDLE;
    return avdtp_send_signal(handle, AVDTP_SIG_ABORT, 0x00, payload, 1);
}

/* ---- Incoming AVDTP processing ---- */
void avdtp_process_data(uint16_t handle, const uint8_t *data, uint16_t len) {
    if (len < 2)
        return;
    uint8_t hdr = data[0];
    uint8_t sig_id = data[1] & 0x3F;
    uint8_t msg_type = hdr & 0x03;
    uint8_t pkt_type = (hdr >> 2) & 0x03;
    (void)pkt_type;
    (void)handle;

    if (msg_type == 0x02) {
        /* Response — Accept */
        switch (sig_id) {
        case AVDTP_SIG_DISCOVER: {
            /* Parse SEP list */
            s_sep_count = 0;
            for (int i = 2; i + 1 < len && s_sep_count < AVDTP_MAX_SEPS; i += 2) {
                s_seps[s_sep_count].seid = (data[i] >> 2) & 0x3F;
                s_seps[s_sep_count].in_use = (data[i] >> 1) & 0x01;
                s_seps[s_sep_count].tsep = (data[i] >> 0) & 0x01;
                s_seps[s_sep_count].media_type = (data[i + 1] >> 4) & 0x0F;
                s_sep_count++;
            }
            break;
        }
        case AVDTP_SIG_GET_CAP:
        case AVDTP_SIG_GET_ALL_CAP:
        case AVDTP_SIG_SET_CONFIG:
        case AVDTP_SIG_OPEN:
        case AVDTP_SIG_START:
        case AVDTP_SIG_SUSPEND:
        case AVDTP_SIG_CLOSE:
        case AVDTP_SIG_ABORT:
        default:
            /* Exploration stub: every signalling command is accepted. The
             * real work is future scope — GET_CAP/GET_ALL_CAP capability
             * parsing, SET_CONFIG acceptance, and the sender-side state
             * transitions. */
            break;
        }
    } else {
        /* Response (msg_type 0x03, Reject) or Command (0x00, sink config) —
         * both exploration stubs: reject handling (sig_id + error code) and
         * accept-command-as-sink configuration are future work. */
    }
}
