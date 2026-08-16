/* SPDX-License-Identifier: BSD-3-Clause */
/* SDP client for miniBLE BR/EDR — wire encoding + response parsing. */
#include "sdp_client.h"
#include "l2cap_classic.h"
#include "radio_mini.h"
#include <string.h>

static sdp_service_result_t s_results[SDP_MAX_RESULTS];
static int s_result_count;
static uint16_t s_pending_handle;

void sdp_client_init(void) {
    memset(s_results, 0, sizeof(s_results));
    s_result_count = 0;
    s_pending_handle = 0;
}

/* ---- SDP PDU encoding helpers ---- */

/* Encode a UUID-16 into a data element sequence header */
static int encode_data_elem_header(uint8_t *buf, uint8_t type, uint32_t size) {
    /* Type: 0=Nil, 1=Uint, 2=Int, 3=UUID, 5=String, 6=Bool, 7=Seq, 8=Alt, 9=URL */
    /* Size descriptors: 0=1B, 1=2B, 2=4B, 3=8B, 4=16B, 5=next byte, 6=next 2B, 7=next 4B */
    if (size <= 1) {
        buf[0] = (type << 3) | 0;
        return 1;
    }
    if (size <= 2) {
        buf[0] = (type << 3) | 1;
        buf[1] = size;
        return 2;
    }
    if (size <= 4) {
        buf[0] = (type << 3) | 2;
        buf[1] = size;
        return 2;
    }
    /* Use next-byte size descriptor */
    buf[0] = (type << 3) | 5;
    buf[1] = size;
    return 2;
}

/* Encode UUID-16 as a data element */
static int encode_uuid16(uint8_t *buf, uint16_t uuid) {
    buf[0] = (3 << 3) | 1; /* UUID type, 2-byte size */
    buf[1] = uuid & 0xFF;
    buf[2] = (uuid >> 8) & 0xFF;
    return 3;
}

/* Encode uint16 as a data element */
static int encode_uint16(uint8_t *buf, uint16_t val) {
    buf[0] = (1 << 3) | 1; /* Uint type, 2-byte size */
    buf[1] = val & 0xFF;
    buf[2] = (val >> 8) & 0xFF;
    return 3;
}

/* ---- Service Search Attribute Request ---- */
int sdp_discover_services(uint16_t handle) {
    s_pending_handle = handle;
    s_result_count = 0;

    /* SDP_ServiceSearchAttributeRequest:
     * - PDU ID: 0x06
     * - Transaction ID: 0x0001
     * - Parameter Length: ...
     * - ServiceSearchPattern: sequence of UUIDs
     * - MaximumAttributeByteCount: 0x0400 (1024)
     * - AttributeIDList: list of attributes to retrieve
     */

    uint8_t sdp_payload[64];
    int n = 0;

    /* Transaction ID (2 bytes) */
    sdp_payload[n++] = 0x00;
    sdp_payload[n++] = 0x01;

    /* Parameter Length (2 bytes) — filled in later */
    int param_len_offset = n;
    n += 2;

    /* ServiceSearchPattern: sequence containing Audio Sink UUID */
    uint8_t pattern[16];
    int pn = 0;
    int seq_start = pn;
    pn += 2; /* skip seq header, fill in later */
    pn += encode_uuid16(pattern + pn, SDP_UUID_A2DP_SINK);
    pn += encode_uuid16(pattern + pn, SDP_UUID_A2DP);
    int seq_len = pn - seq_start - 2;
    pattern[seq_start] = (7 << 3) | 5; /* Data Element Sequence, next-byte size */
    pattern[seq_start + 1] = seq_len;
    memcpy(sdp_payload + n, pattern, pn);
    n += pn;

    /* MaximumAttributeByteCount (2 bytes) */
    sdp_payload[n++] = 0x00;
    sdp_payload[n++] = 0x40; /* 1024 bytes */

    /* AttributeIDList: sequence of uint32 values */
    uint8_t attr_list[32];
    int an = 0;
    an += encode_data_elem_header(attr_list + an, 7, 0); /* Seq placeholder */
    /* ServiceClassIDList, ProtocolDescriptorList, BrowseGroupList, ServiceName */
    an += encode_uint16(attr_list + an, SDP_ATTR_SERVICE_CLASS_ID_LIST);
    an += encode_uint16(attr_list + an, SDP_ATTR_PROTOCOL_DESC_LIST);
    an += encode_uint16(attr_list + an, SDP_ATTR_SERVICE_NAME);
    attr_list[1] = an - 2; /* fix seq length */
    memcpy(sdp_payload + n, attr_list, an);
    n += an;

    /* MaximumServiceRecordCount (2 bytes) — not present for search-attr, skip */

    /* Fill in parameter length */
    int param_len = n - 4; /* total - (PDU ID + Transaction ID) - (param length) */
    sdp_payload[param_len_offset] = param_len & 0xFF;
    sdp_payload[param_len_offset + 1] = (param_len >> 8) & 0xFF;

    /* Send via L2CAP SDP channel (CID 0x0001 on signaling) */
    /* Build SDP PDU: PDU ID (1) + Transaction ID (2) + Param Length (2) + params */
    uint8_t sdp_pdu[4 + n];
    sdp_pdu[0] = SDP_PDU_SERVICE_SEARCH_ATTR_REQ; /* PDU ID */
    sdp_pdu[1] = 0x00;
    sdp_pdu[2] = 0x01; /* Transaction ID */
    uint16_t pdu_param_len = n;
    sdp_pdu[3] = pdu_param_len & 0xFF;
    sdp_pdu[4] = (pdu_param_len >> 8) & 0xFF;
    memcpy(sdp_pdu + 5, sdp_payload, n);

    /* Send via L2CAP on SDP PSM (0x0001) */
    l2cap_channel_t *ch = l2cap_classic_find_by_psm(handle, L2CAP_PSM_SDP);
    if (ch) {
        l2cap_classic_send(handle, ch->local_cid, sdp_pdu, 5 + n);
        return 0;
    }
    return -1;
}

int sdp_find_a2dp_sink(uint16_t handle, sdp_service_result_t *result) {
    (void)handle;
    for (int i = 0; i < s_result_count; i++) {
        if (s_results[i].service_uuid == SDP_UUID_A2DP_SINK ||
            s_results[i].service_uuid == SDP_UUID_A2DP) {
            if (result)
                *result = s_results[i];
            return 0;
        }
    }
    return -1;
}

int sdp_find_avrcp_target(uint16_t handle, sdp_service_result_t *result) {
    (void)handle;
    for (int i = 0; i < s_result_count; i++) {
        if (s_results[i].service_uuid == SDP_UUID_AVRCP_TG ||
            s_results[i].service_uuid == SDP_UUID_AVRCP) {
            if (result)
                *result = s_results[i];
            return 0;
        }
    }
    return -1;
}
