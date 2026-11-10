/* SPDX-License-Identifier: BSD-3-Clause
 *
 * HCI ISO golden frame: HCI_LE_Create_CIS (0x204D).
 * Core Spec 5.3 Vol 4 Part E §7.8.101.
 *
 * One CIS: CIS connection handle 0x000E on ACL connection handle 0x0001.
 */
#ifndef HCI_ISO_LE_CREATE_CIS_H
#define HCI_ISO_LE_CREATE_CIS_H

#include "hci_iso_common.h"

#define HCI_ISO_CREATE_CIS_OPCODE HCI_LE_CREATE_CIS
#define HCI_ISO_CREATE_CIS_PARAM_LEN 5U
#define HCI_ISO_CREATE_CIS_FRAME_LEN (HCI_CMD_HDR_SIZE + HCI_ISO_CREATE_CIS_PARAM_LEN)

/* Num_CIS(1) + CIS[0].CIS_Connection_Handle(2) + CIS[0].ACL_Connection_Handle(2) */
static const uint8_t hci_iso_le_create_cis_params[HCI_ISO_CREATE_CIS_PARAM_LEN] = {
    0x01,       /* Num_CIS = 1 */
    0x0E, 0x00, /* CIS_Connection_Handle = 0x000E */
    0x01, 0x00, /* ACL_Connection_Handle = 0x0001 */
};

static const hci_iso_field_t hci_iso_le_create_cis_fields[] = {
    {"Num_CIS", 0, 1, 0x01},
    {"CIS_Connection_Handle", 1, 2, 0x000E},
    {"ACL_Connection_Handle", 3, 2, 0x0001},
};

static const hci_iso_golden_t hci_iso_le_create_cis = {
    "LE_Create_CIS",
    HCI_ISO_CREATE_CIS_OPCODE,
    HCI_ISO_CREATE_CIS_PARAM_LEN,
    hci_iso_le_create_cis_params,
    hci_iso_le_create_cis_fields,
    sizeof(hci_iso_le_create_cis_fields) / sizeof(hci_iso_le_create_cis_fields[0]),
    NULL,
    0,
};

#endif /* HCI_ISO_LE_CREATE_CIS_H */
