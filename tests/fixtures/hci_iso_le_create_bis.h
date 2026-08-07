/* SPDX-License-Identifier: BSD-3-Clause
 *
 * HCI ISO golden frame: HCI_LE_Create_BIS (0x2051).
 * Host HCI table entry le_create_bis @ 0x22f24 (hci_cmd_handler_table @
 * 0x5bca8) — NOT the Core Spec 0x2068 Create BIG, and NOT the controller's
 * 0x5ce50 ISO/system-table le_create_big.
 *
 * Conservative frame matching le_create_bis's parse: param_1[0]=BIG_Handle,
 * param_1[1]=BIS_Count (valid 1..0x14), param_1[2]=Packing (<3),
 * param_1[3]=Framing, param_1[4]=Encryption, then Broadcast_Code[16]:
 *
 *   BIG_Handle(1) + BIS_Count(1) + Packing(1) + Framing(1) + Encryption(1) +
 *   Broadcast_Code(16)
 *
 * Two BIS, sequential packing, unframed, encrypted with broadcast code 00..0F.
 */
#ifndef HCI_ISO_LE_CREATE_BIS_H
#define HCI_ISO_LE_CREATE_BIS_H

#include "hci_iso_common.h"

#define HCI_ISO_CREATE_BIS_OPCODE HCI_LE_CREATE_BIS
#define HCI_ISO_CREATE_BIS_PARAM_LEN 21U
#define HCI_ISO_CREATE_BIS_FRAME_LEN (HCI_CMD_HDR_SIZE + HCI_ISO_CREATE_BIS_PARAM_LEN)

#define HCI_ISO_CREATE_BIS_BC_OFFSET 5U

static const uint8_t hci_iso_le_create_bis_params[HCI_ISO_CREATE_BIS_PARAM_LEN] = {
    0x00,       /* BIG_Handle = 0 */
    0x02,       /* BIS_Count = 2 */
    0x00,       /* Packing = Sequential */
    0x00,       /* Framing = Unframed */
    0x01,       /* Encryption = enabled */
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, /* Broadcast_Code */
    0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
};

static const uint8_t hci_iso_le_create_bis_broadcast_code[16] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
    0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
};

static const hci_iso_byte_field_t hci_iso_le_create_bis_byte_fields[] = {
    {"Broadcast_Code", HCI_ISO_CREATE_BIS_BC_OFFSET, 16,
     hci_iso_le_create_bis_broadcast_code},
};

static const hci_iso_field_t hci_iso_le_create_bis_fields[] = {
    {"BIG_Handle", 0, 1, 0x00},
    {"BIS_Count", 1, 1, 0x02},
    {"Packing", 2, 1, 0x00},
    {"Framing", 3, 1, 0x00},
    {"Encryption", 4, 1, 0x01},
    /* Broadcast_Code[16] starts at 5 — carried in byte_fields. */
};

static const hci_iso_golden_t hci_iso_le_create_bis = {
    "LE_Create_BIS",
    HCI_ISO_CREATE_BIS_OPCODE,
    HCI_ISO_CREATE_BIS_PARAM_LEN,
    hci_iso_le_create_bis_params,
    hci_iso_le_create_bis_fields,
    sizeof(hci_iso_le_create_bis_fields) / sizeof(hci_iso_le_create_bis_fields[0]),
    hci_iso_le_create_bis_byte_fields,
    sizeof(hci_iso_le_create_bis_byte_fields) /
        sizeof(hci_iso_le_create_bis_byte_fields[0]),
};

#endif /* HCI_ISO_LE_CREATE_BIS_H */
