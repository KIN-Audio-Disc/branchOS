/* SPDX-License-Identifier: BSD-3-Clause */
/* L2CAP Classic for miniBLE BR/EDR. */
#include "l2cap_classic.h"
#include "hci_mini.h"
#include "radio_mini.h"
#include <string.h>

static l2cap_channel_t s_channels[L2CAP_MAX_CHANNELS];
static uint16_t s_next_local_cid = 0x0040; /* dynamic CID range starts at 0x0040 */

void l2cap_classic_init(void) {
    memset(s_channels, 0, sizeof(s_channels));
    s_next_local_cid = 0x0040;
}

static void l2cap_send_signaling(uint16_t handle, uint8_t code, uint8_t ident, const uint8_t *data,
                                 uint16_t len) {
    /* L2CAP signaling: length(2) + CID(2) + code(1) + ident(1) + sig_length(2) + data */
    uint8_t hdr[8];
    uint16_t sig_len = len;
    hdr[0] = sig_len & 0xFF;
    hdr[1] = (sig_len >> 8) & 0xFF;
    hdr[2] = 0x01;
    hdr[3] = 0x00; /* signaling CID */
    hdr[4] = code;
    hdr[5] = ident;
    hdr[6] = sig_len & 0xFF;
    hdr[7] = (sig_len >> 8) & 0xFF;

    /* Build ACL+L2CAP packet */
    uint8_t pkt[8 + len];
    /* ACL header: handle(2) + length(2) */
    pkt[0] = handle & 0xFF;
    pkt[1] = ((handle >> 8) & 0x0F) | 0x20; /* PB=10 (first auto-flush) */
    uint16_t acl_len = 4 + 4 + len;         /* ACL header + L2CAP header + payload */
    pkt[2] = acl_len & 0xFF;
    pkt[3] = (acl_len >> 8) & 0xFF;
    memcpy(pkt + 4, hdr, 8);
    memcpy(pkt + 12, data, len);
    radio_mini_acl_send(handle, pkt + 4, acl_len); /* radio expects L2CAP payload */
}

l2cap_channel_t *l2cap_classic_find_by_psm(uint16_t handle, uint16_t psm) {
    for (int i = 0; i < L2CAP_MAX_CHANNELS; i++) {
        if (s_channels[i].in_use && s_channels[i].handle == handle && s_channels[i].psm == psm)
            return &s_channels[i];
    }
    return NULL;
}

int l2cap_classic_connect(uint16_t handle, uint16_t psm) {
    /* Find free channel slot */
    l2cap_channel_t *ch = NULL;
    for (int i = 0; i < L2CAP_MAX_CHANNELS; i++) {
        if (!s_channels[i].in_use) {
            ch = &s_channels[i];
            break;
        }
    }
    if (!ch)
        return -1;

    ch->handle = handle;
    ch->psm = psm;
    ch->local_cid = s_next_local_cid++;
    ch->remote_cid = 0;
    ch->in_use = true;
    ch->configured = false;

    /* Send Connection Request: PSM(2) + Source CID(2) */
    uint8_t req[4];
    req[0] = psm & 0xFF;
    req[1] = (psm >> 8) & 0xFF;
    req[2] = ch->local_cid & 0xFF;
    req[3] = (ch->local_cid >> 8) & 0xFF;
    l2cap_send_signaling(handle, L2CAP_CMD_CONN_REQ, 0x01, req, 4);
    return 0;
}

int l2cap_classic_disconnect(uint16_t handle, uint16_t local_cid) {
    for (int i = 0; i < L2CAP_MAX_CHANNELS; i++) {
        if (s_channels[i].in_use && s_channels[i].handle == handle &&
            s_channels[i].local_cid == local_cid) {
            uint8_t req[4];
            req[0] = local_cid & 0xFF;
            req[1] = (local_cid >> 8) & 0xFF;
            req[2] = s_channels[i].remote_cid & 0xFF;
            req[3] = (s_channels[i].remote_cid >> 8) & 0xFF;
            l2cap_send_signaling(handle, L2CAP_CMD_DISCON_REQ, 0x02, req, 4);
            s_channels[i].in_use = false;
            return 0;
        }
    }
    return -1;
}

int l2cap_classic_send(uint16_t handle, uint16_t local_cid, const uint8_t *data, uint16_t len) {
    l2cap_channel_t *ch = NULL;
    for (int i = 0; i < L2CAP_MAX_CHANNELS; i++) {
        if (s_channels[i].in_use && s_channels[i].handle == handle &&
            s_channels[i].local_cid == local_cid) {
            ch = &s_channels[i];
            break;
        }
    }
    if (!ch || !ch->configured)
        return -1;

    /* L2CAP data: length(2) + CID(2) + payload */
    uint8_t pkt[4 + len];
    pkt[0] = len & 0xFF;
    pkt[1] = (len >> 8) & 0xFF;
    pkt[2] = ch->remote_cid & 0xFF;
    pkt[3] = (ch->remote_cid >> 8) & 0xFF;
    memcpy(pkt + 4, data, len);

    /* Wrap in ACL header */
    uint8_t acl[4 + 4 + len];
    uint16_t acl_len = 4 + len;
    acl[0] = handle & 0xFF;
    acl[1] = ((handle >> 8) & 0x0F) | 0x20;
    acl[2] = acl_len & 0xFF;
    acl[3] = (acl_len >> 8) & 0xFF;
    memcpy(acl + 4, pkt, 4 + len);
    radio_mini_acl_send(handle, acl + 4, acl_len);
    return 0;
}

void l2cap_classic_process_acl(uint16_t handle, const uint8_t *data, uint16_t len) {
    if (len < 4)
        return;
    uint16_t l2cap_len = data[0] | (data[1] << 8);
    uint16_t cid = data[2] | (data[3] << 8);
    const uint8_t *payload = data + 4;
    uint16_t payload_len = len - 4;
    if (payload_len > l2cap_len)
        payload_len = l2cap_len;

    if (cid == 0x0001) {
        /* Signaling channel — process commands */
        if (payload_len < 4)
            return;
        uint8_t code = payload[0];
        uint8_t ident = payload[1];
        uint16_t sig_len = payload[2] | (payload[3] << 8);
        const uint8_t *cmd_data = payload + 4;
        uint16_t cmd_len = payload_len - 4;
        if (cmd_len > sig_len)
            cmd_len = sig_len;

        switch (code) {
        case L2CAP_CMD_CONN_REQ: {
            if (cmd_len < 4)
                break;
            uint16_t psm = cmd_data[0] | (cmd_data[1] << 8);
            uint16_t remote_cid = cmd_data[2] | (cmd_data[3] << 8);
            /* Auto-accept: allocate channel and reply */
            l2cap_channel_t *ch = NULL;
            for (int i = 0; i < L2CAP_MAX_CHANNELS; i++) {
                if (!s_channels[i].in_use) {
                    ch = &s_channels[i];
                    break;
                }
            }
            if (ch) {
                ch->handle = handle;
                ch->psm = psm;
                ch->local_cid = s_next_local_cid++;
                ch->remote_cid = remote_cid;
                ch->in_use = true;
                ch->configured = false;
                /* Send Connection Response: DCID(2) + SCID(2) + Result(2) + Status(2) */
                uint8_t rsp[8];
                rsp[0] = ch->local_cid & 0xFF;
                rsp[1] = (ch->local_cid >> 8) & 0xFF;
                rsp[2] = remote_cid & 0xFF;
                rsp[3] = (remote_cid >> 8) & 0xFF;
                rsp[4] = 0;
                rsp[5] = 0; /* result = success */
                rsp[6] = 0;
                rsp[7] = 0; /* status = no info */
                l2cap_send_signaling(handle, L2CAP_CMD_CONN_RSP, ident, rsp, 8);
                /* Send Config Request */
                uint8_t cfg[4];
                cfg[0] = ch->local_cid & 0xFF;
                cfg[1] = (ch->local_cid >> 8) & 0xFF;
                cfg[2] = 0;
                cfg[3] = 0; /* flags */
                l2cap_send_signaling(handle, L2CAP_CMD_CONFIG_REQ, 0x02, cfg, 4);
            }
            break;
        }
        case L2CAP_CMD_CONN_RSP: {
            if (cmd_len < 8)
                break;
            uint16_t remote_cid = cmd_data[0] | (cmd_data[1] << 8);
            uint16_t local_cid = cmd_data[2] | (cmd_data[3] << 8);
            uint16_t result = cmd_data[4] | (cmd_data[5] << 8);
            if (result == 0) {
                /* Find channel by local_cid and set remote_cid */
                for (int i = 0; i < L2CAP_MAX_CHANNELS; i++) {
                    if (s_channels[i].in_use && s_channels[i].handle == handle &&
                        s_channels[i].local_cid == local_cid) {
                        s_channels[i].remote_cid = remote_cid;
                        /* Send Config Request */
                        uint8_t cfg[4];
                        cfg[0] = local_cid & 0xFF;
                        cfg[1] = (local_cid >> 8) & 0xFF;
                        cfg[2] = 0;
                        cfg[3] = 0;
                        l2cap_send_signaling(handle, L2CAP_CMD_CONFIG_REQ, 0x03, cfg, 4);
                        break;
                    }
                }
            }
            break;
        }
        case L2CAP_CMD_CONFIG_REQ: {
            if (cmd_len < 2)
                break;
            uint16_t dest_cid = cmd_data[0] | (cmd_data[1] << 8);
            /* Send Config Response: DCID(2) + Flags(2) + Result(2) */
            uint8_t rsp[6];
            rsp[0] = dest_cid & 0xFF;
            rsp[1] = (dest_cid >> 8) & 0xFF;
            rsp[2] = 0;
            rsp[3] = 0; /* flags */
            rsp[4] = 0;
            rsp[5] = 0; /* result = success */
            l2cap_send_signaling(handle, L2CAP_CMD_CONFIG_RSP, ident, rsp, 6);
            /* Mark channel as configured */
            for (int i = 0; i < L2CAP_MAX_CHANNELS; i++) {
                if (s_channels[i].in_use && s_channels[i].handle == handle &&
                    s_channels[i].local_cid == dest_cid) {
                    s_channels[i].configured = true;
                    break;
                }
            }
            break;
        }
        case L2CAP_CMD_CONFIG_RSP: {
            if (cmd_len < 2)
                break;
            /* Channel is configured */
            uint16_t flags = (cmd_len >= 4) ? (cmd_data[2] | (cmd_data[3] << 8)) : 0;
            (void)flags;
            break;
        }
        case L2CAP_CMD_DISCON_REQ: {
            if (cmd_len < 4)
                break;
            uint16_t dcid = cmd_data[0] | (cmd_data[1] << 8);
            uint16_t scid = cmd_data[2] | (cmd_data[3] << 8);
            /* Send Disconnect Response */
            uint8_t rsp[4];
            rsp[0] = dcid & 0xFF;
            rsp[1] = (dcid >> 8) & 0xFF;
            rsp[2] = scid & 0xFF;
            rsp[3] = (scid >> 8) & 0xFF;
            l2cap_send_signaling(handle, L2CAP_CMD_DISCON_RSP, ident, rsp, 4);
            /* Remove channel */
            for (int i = 0; i < L2CAP_MAX_CHANNELS; i++) {
                if (s_channels[i].in_use && s_channels[i].handle == handle) {
                    if (s_channels[i].local_cid == dcid || s_channels[i].remote_cid == scid) {
                        s_channels[i].in_use = false;
                        break;
                    }
                }
            }
            break;
        }
        case L2CAP_CMD_DISCON_RSP: {
            if (cmd_len < 4)
                break;
            uint16_t dcid = cmd_data[0] | (cmd_data[1] << 8);
            for (int i = 0; i < L2CAP_MAX_CHANNELS; i++) {
                if (s_channels[i].in_use && s_channels[i].handle == handle &&
                    s_channels[i].local_cid == dcid) {
                    s_channels[i].in_use = false;
                    break;
                }
            }
            break;
        }
        default:
            break;
        }
    } else {
        /* Data channel — dispatch to upper layer based on CID */
        /* AVDTP=0x0019, AVCTP=0x0017, SDP=uses signaling */
        (void)handle;
        (void)cid;
        (void)payload;
        (void)payload_len;
    }
}
