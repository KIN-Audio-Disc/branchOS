/* SPDX-License-Identifier: BSD-3-Clause */
/* AVRCP Target for miniBLE — implementation. */
#include "avrcp_target.h"
#include "l2cap_classic.h"
#include "radio_mini.h"
#include <string.h>

static uint8_t s_playback_status;
static uint8_t s_volume;

void avrcp_target_init(void) {
    s_playback_status = AVRCP_STATUS_STOPPED;
    s_volume = 0x40; /* 50% default */
}

static void avrcp_send_response(uint16_t handle, uint8_t pdu_id, uint8_t packet_type, uint8_t bt_id,
                                const uint8_t *payload, uint16_t len) {
    /* AVCTP header: transaction_label(4) | packet_type(2) | C/R(1) | IPID(1) */
    /* Response: C/R = 0 (response), IPID = 0 */
    uint8_t avctp_hdr[3];
    avctp_hdr[0] = (0 << 4) | (packet_type << 2) | 0x00; /* tx_label=0, C/R=0=response */
    avctp_hdr[1] = 0x11;                                 /* AV/C type: response, subunit=panel */
    avctp_hdr[2] = bt_id;                                /* AV/C opcode */

    /* AVRCP PDU: pdu_id(1) | packet_type(2) | length(2) */
    uint8_t avrcp_hdr2[4];
    avrcp_hdr2[0] = pdu_id;
    avrcp_hdr2[1] = 0x00; /* single packet */
    avrcp_hdr2[2] = (len >> 8) & 0xFF;
    avrcp_hdr2[3] = len & 0xFF;

    /* Wrap in AVCTP + L2CAP */
    uint8_t pkt[3 + 4 + len];
    memcpy(pkt, avctp_hdr, 3);
    memcpy(pkt + 3, avrcp_hdr2, 4);
    if (len > 0)
        memcpy(pkt + 7, payload, len);

    uint8_t acl[4 + 4 + sizeof(pkt)];
    uint16_t l2cap_len = sizeof(pkt);
    uint16_t acl_len = 4 + l2cap_len;
    acl[0] = handle & 0xFF;
    acl[1] = ((handle >> 8) & 0x0F) | 0x20;
    acl[2] = acl_len & 0xFF;
    acl[3] = (acl_len >> 8) & 0xFF;
    acl[4] = l2cap_len & 0xFF;
    acl[5] = (l2cap_len >> 8) & 0xFF;
    acl[6] = 0x17;
    acl[7] = 0x00; /* AVCTP CID */
    memcpy(acl + 8, pkt, sizeof(pkt));
    radio_mini_acl_send(handle, acl + 4, acl_len);
}

void avrcp_target_process_data(uint16_t handle, const uint8_t *data, uint16_t len) {
    if (len < 7)
        return;
    /* AVCTP header (3 bytes) + AV/C frame */
    uint8_t avc_pdu_id = data[3];
    uint8_t avc_pkt_type = (data[4] >> 6) & 0x03;
    (void)avc_pkt_type;

    switch (avc_pdu_id) {
    case AVRCP_PDU_GET_CAPABILITIES: {
        if (len < 8)
            break;
        uint8_t cap_id = data[7];
        if (cap_id == AVRCP_CAP_EVENTS_SUPPORTED) {
            /* Reply with supported events: volume changed, playback status */
            uint8_t rsp[6];
            rsp[0] = 0x02; /* number of events */
            rsp[1] = AVRCP_EVT_PLAYBACK_STATUS_CHANGED;
            rsp[2] = AVRCP_EVT_VOLUME_CHANGED;
            rsp[3] = 0;
            rsp[4] = 0;
            rsp[5] = 0;
            avrcp_send_response(handle, AVRCP_PDU_GET_CAPABILITIES, 0x00, 0x0C, rsp, 3);
        } else if (cap_id == AVRCP_CAP_COMPANY_ID) {
            uint8_t rsp[3] = {0x00, 0x19, 0x58}; /* Bluetooth SIG company ID */
            avrcp_send_response(handle, AVRCP_PDU_GET_CAPABILITIES, 0x00, 0x0C, rsp, 3);
        }
        break;
    }
    case AVRCP_PDU_GET_PLAYER_STATUS: {
        uint8_t rsp[9];
        rsp[0] = s_playback_status;
        rsp[1] = 0xFF;
        rsp[2] = 0xFF;
        rsp[3] = 0xFF;
        rsp[4] = 0xFF; /* song length */
        rsp[5] = 0x00;
        rsp[6] = 0x00;
        rsp[7] = 0x00;
        rsp[8] = 0x00; /* song position */
        avrcp_send_response(handle, AVRCP_PDU_GET_PLAYER_STATUS, 0x00, 0x0C, rsp, 9);
        break;
    }
    case AVRCP_PDU_REGISTER_NOTIFICATION: {
        if (len < 8)
            break;
        uint8_t event_id = data[7];
        /* Store registration, will send notification when event occurs */
        (void)event_id;
        /* For now, respond immediately for volume changed */
        if (event_id == AVRCP_EVT_VOLUME_CHANGED) {
            uint8_t rsp[1] = {s_volume};
            avrcp_send_response(handle, AVRCP_PDU_NOTIFICATION, 0x00, 0x0C, rsp, 1);
        }
        break;
    }
    case AVRCP_PDU_SET_ABSOLUTE_VOLUME: {
        if (len < 8)
            break;
        s_volume = data[7] & 0x7F;
        uint8_t rsp[1] = {s_volume};
        avrcp_send_response(handle, AVRCP_PDU_SET_ABSOLUTE_VOLUME, 0x00, 0x0C, rsp, 1);
        break;
    }
    default:
        /* Reject unknown PDUs */
        avrcp_send_response(handle, avc_pdu_id, 0x01, 0x0C, NULL, 0);
        break;
    }
}

int avrcp_target_send_playback_status(uint16_t handle, uint8_t status) {
    s_playback_status = status;
    uint8_t rsp[1] = {status};
    avrcp_send_response(handle, AVRCP_PDU_NOTIFICATION, 0x00, 0x0C, rsp, 1);
    return 0;
}

int avrcp_target_send_volume_changed(uint16_t handle, uint8_t volume) {
    s_volume = volume;
    uint8_t rsp[1] = {volume};
    avrcp_send_response(handle, AVRCP_PDU_NOTIFICATION, 0x00, 0x0C, rsp, 1);
    return 0;
}

int avrcp_target_register_playback_status(uint16_t handle) {
    /* Registration handled in process_data */
    (void)handle;
    return 0;
}

int avrcp_target_register_volume_changed(uint16_t handle) {
    (void)handle;
    return 0;
}
