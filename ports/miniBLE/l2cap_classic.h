/* SPDX-License-Identifier: BSD-3-Clause */
/* L2CAP Classic for miniBLE BR/EDR.
 * Connection-oriented channels for SDP, AVDTP, AVCTP. */
#ifndef L2CAP_CLASSIC_H
#define L2CAP_CLASSIC_H

#include <stdint.h>
#include <stdbool.h>

/* Fixed channel IDs */
#define L2CAP_CID_SIGNALING   0x0001
#define L2CAP_CID_CONNECTIONLESS 0x0002
#define L2CAP_CID_AMP_MANAGER 0x0003
#define L2CAP_CID_ATT         0x0004
#define L2CAP_CID_LE_SIGNALING 0x0005
#define L2CAP_CID_SMP         0x0006
#define L2CAP_CID_SDP         0x0001  /* same as signaling for BR/EDR */
#define L2CAP_CID_AVDTP       0x0019
#define L2CAP_CID_AVCTP       0x0017
#define L2CAP_CID_AVCTP_BROWSING 0x001B

/* L2CAP signaling commands */
#define L2CAP_CMD_REJECT      0x01
#define L2CAP_CMD_CONN_REQ    0x02
#define L2CAP_CMD_CONN_RSP    0x03
#define L2CAP_CMD_CONFIG_REQ  0x04
#define L2CAP_CMD_CONFIG_RSP  0x05
#define L2CAP_CMD_DISCON_REQ  0x06
#define L2CAP_CMD_DISCON_RSP  0x07
#define L2CAP_CMD_ECHO_REQ    0x08
#define L2CAP_CMD_ECHO_RSP    0x09
#define L2CAP_CMD_INFO_REQ    0x0A
#define L2CAP_CMD_INFO_RSP    0x0B

/* Connection response result codes */
#define L2CAP_RSP_SUCCESS     0x0000
#define L2CAP_RSP_PENDING     0x0001
#define L2CAP_RSP_REFUSED     0x0002
#define L2CAP_RSP_SECURITY    0x0003
#define L2CAP_RSP_NO_RESOURCES 0x0004

/* PSM values (Protocol/Service Multiplexer) */
#define L2CAP_PSM_SDP        0x0001
#define L2CAP_PSM_RFCOMM     0x0003
#define L2CAP_PSM_AVDTP      0x0019
#define L2CAP_PSM_AVCTP      0x0017
#define L2CAP_PSM_AVCTP_BROW 0x001B

#define L2CAP_MAX_CHANNELS   8

typedef struct {
    uint16_t handle;       /* ACL connection handle */
    uint16_t local_cid;    /* local channel ID */
    uint16_t remote_cid;   /* remote channel ID */
    uint16_t psm;          /* protocol/service multiplexer */
    bool     in_use;
    bool     configured;
} l2cap_channel_t;

void l2cap_classic_init(void);

/* Handle incoming L2CAP data from ACL */
void l2cap_classic_process_acl(uint16_t handle, const uint8_t *data, uint16_t len);

/* Open an outbound L2CAP channel */
int l2cap_classic_connect(uint16_t handle, uint16_t psm);

/* Close an L2CAP channel */
int l2cap_classic_disconnect(uint16_t handle, uint16_t local_cid);

/* Send data on an L2CAP channel */
int l2cap_classic_send(uint16_t handle, uint16_t local_cid, const uint8_t *data, uint16_t len);

/* Find channel by PSM on a connection */
l2cap_channel_t *l2cap_classic_find_by_psm(uint16_t handle, uint16_t psm);

#endif
