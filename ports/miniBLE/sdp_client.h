/* SPDX-License-Identifier: BSD-3-Clause */
/* SDP client for miniBLE BR/EDR.
 * Minimal service discovery for A2DP/AVRCP. */
#ifndef SDP_CLIENT_H
#define SDP_CLIENT_H

#include <stdint.h>
#include <stdbool.h>

/* SDP PDU IDs */
#define SDP_PDU_ERROR_RESPONSE      0x01
#define SDP_PDU_SERVICE_SEARCH_REQ  0x02
#define SDP_PDU_SERVICE_SEARCH_RSP  0x03
#define SDP_PDU_SERVICE_ATTR_REQ    0x04
#define SDP_PDU_SERVICE_ATTR_RSP    0x05
#define SDP_PDU_SERVICE_SEARCH_ATTR_REQ  0x06
#define SDP_PDU_SERVICE_SEARCH_ATTR_RSP  0x07

/* Attribute IDs */
#define SDP_ATTR_SERVICE_CLASS_ID_LIST  0x0001
#define SDP_ATTR_PROTOCOL_DESC_LIST     0x0004
#define SDP_ATTR_BROWSE_GROUP_LIST      0x0005
#define SDP_ATTR_LANGUAGE_BASE_ATTR_ID_LIST 0x0006
#define SDP_ATTR_SERVICE_NAME           0x0100
#define SDP_ATTR_SERVICE_DESCRIPTION    0x0101
#define SDP_ATTR_PROVIDER_NAME          0x0102
#define SDP_ATTR_ADDITIONAL_PROTO_DESC_LISTS 0x000D

/* UUIDs */
#define SDP_UUID_L2CAP    0x0100
#define SDP_UUID_RFCOMM   0x0003
#define SDP_UUID_A2DP     0x110D  /* Advanced Audio Distribution */
#define SDP_UUID_A2DP_SINK 0x110B  /* A2DP Sink */
#define SDP_UUID_A2DP_SOURCE 0x110A /* A2DP Source */
#define SDP_UUID_AVRCP    0x110E  /* Audio/Video Remote Control */
#define SDP_UUID_AVRCP_TG 0x110C  /* AVRCP Target */
#define SDP_UUID_AVRCP_CT 0x110E  /* AVRCP Controller */

#define SDP_MAX_RESULTS  4

typedef struct {
    uint16_t service_uuid;
    uint16_t l2cap_psm;
    uint16_t version;
    bool     found;
} sdp_service_result_t;

void sdp_client_init(void);

/* Discover services on a remote device.
 * handle: ACL connection handle
 * Returns 0 on success (async — results via callback). */
int sdp_discover_services(uint16_t handle);

/* Find A2DP Sink service on a connected device. */
int sdp_find_a2dp_sink(uint16_t handle, sdp_service_result_t *result);

/* Find AVRCP Target service on a connected device. */
int sdp_find_avrcp_target(uint16_t handle, sdp_service_result_t *result);

#endif
