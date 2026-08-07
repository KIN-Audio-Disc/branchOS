/* SPDX-License-Identifier: BSD-3-Clause
 *
 * HCI ISO golden frame: HCI_LE_Set_CIG_Parameters (0x204B).
 * Core Spec 5.3 Vol 4 Part E §7.8.97.
 *
 * One CIS, 10 ms SDU intervals (10000 us), 20 ms max transport latency,
 * LE 2M PHY both directions, Max_Burst=7. Values chosen to exercise every
 * field width: 8/16/24-bit fields and the repeated per-CIS block.
 *
 * NOTE: this is the final 5.2+ layout — the per-CIS block is 11 octets
 * (CIS_ID + Max_SDU x2 + Max_PDU x2 + PHY x2 + Max_Burst x2). The draft
 * 5.2 layout used 9 octets per CIS (RTN x2 instead of Max_PDU/Max_Burst);
 * do not "fix" this back to RTN — the CM4 controller parses the final
 * layout, and hci_mini.c emits it.
 */
#ifndef HCI_ISO_LE_SET_CIG_PARAMS_H
#define HCI_ISO_LE_SET_CIG_PARAMS_H

#include "hci_iso_common.h"

#define HCI_ISO_SET_CIG_PARAMS_OPCODE HCI_LE_SET_CIG_PARAMETERS
#define HCI_ISO_SET_CIG_PARAMS_PARAM_LEN 26U
#define HCI_ISO_SET_CIG_PARAMS_FRAME_LEN (HCI_CMD_HDR_SIZE + HCI_ISO_SET_CIG_PARAMS_PARAM_LEN)

/* Parameter block layout (26 octets): CIG_ID(1) + SDU_Interval_C_To_P(3) +
 * SDU_Interval_P_To_C(3) + Worst_Case_SCA(1) + Packing(1) + Framing(1) +
 * Max_Transport_Latency_C_To_P(2) + Max_Transport_Latency_P_To_C(2) +
 * Num_CIS(1) + CIS[0](11). */
static const uint8_t hci_iso_le_set_cig_params_params[HCI_ISO_SET_CIG_PARAMS_PARAM_LEN] = {
    0x00,       /* CIG_ID = 0 */
    0x10, 0x27, 0x00, /* SDU_Interval_C_To_P = 10000 us */
    0x10, 0x27, 0x00, /* SDU_Interval_P_To_C = 10000 us */
    0x00,       /* Worst_Case_SCA = 0 (251..500 ppm) */
    0x00,       /* Packing = Sequential */
    0x00,       /* Framing = Unframed */
    0x20, 0x4E, /* Max_Transport_Latency_C_To_P = 20000 us */
    0x20, 0x4E, /* Max_Transport_Latency_P_To_C = 20000 us */
    0x01,       /* Num_CIS = 1 */
    /* CIS[0] */
    0x00,       /* CIS_ID = 0 */
    0x28, 0x00, /* Max_SDU_C_To_P = 40 octets */
    0x28, 0x00, /* Max_SDU_P_To_C = 40 octets */
    0x2C,       /* Max_PDU_C_To_P = 44 octets */
    0x2C,       /* Max_PDU_P_To_C = 44 octets */
    0x02,       /* PHY_C_To_P = LE 2M */
    0x02,       /* PHY_P_To_C = LE 2M */
    0x07,       /* Max_Burst_C_To_P = 7 */
    0x07,       /* Max_Burst_P_To_C = 7 */
};

static const hci_iso_field_t hci_iso_le_set_cig_params_fields[] = {
    {"CIG_ID", 0, 1, 0x00},
    {"SDU_Interval_C_To_P", 1, 3, 10000},
    {"SDU_Interval_P_To_C", 4, 3, 10000},
    {"Worst_Case_SCA", 7, 1, 0x00},
    {"Packing", 8, 1, 0x00},
    {"Framing", 9, 1, 0x00},
    {"Max_Transport_Latency_C_To_P", 10, 2, 20000},
    {"Max_Transport_Latency_P_To_C", 12, 2, 20000},
    {"Num_CIS", 14, 1, 0x01},
    {"CIS_ID", 15, 1, 0x00},
    {"Max_SDU_C_To_P", 16, 2, 40},
    {"Max_SDU_P_To_C", 18, 2, 40},
    {"Max_PDU_C_To_P", 20, 1, 0x2C},
    {"Max_PDU_P_To_C", 21, 1, 0x2C},
    {"PHY_C_To_P", 22, 1, 0x02},
    {"PHY_P_To_C", 23, 1, 0x02},
    {"Max_Burst_C_To_P", 24, 1, 0x07},
    {"Max_Burst_P_To_C", 25, 1, 0x07},
};

static const hci_iso_golden_t hci_iso_le_set_cig_params = {
    "LE_Set_CIG_Parameters",
    HCI_ISO_SET_CIG_PARAMS_OPCODE,
    HCI_ISO_SET_CIG_PARAMS_PARAM_LEN,
    hci_iso_le_set_cig_params_params,
    hci_iso_le_set_cig_params_fields,
    sizeof(hci_iso_le_set_cig_params_fields) / sizeof(hci_iso_le_set_cig_params_fields[0]),
    NULL,
    0,
};

#endif /* HCI_ISO_LE_SET_CIG_PARAMS_H */
