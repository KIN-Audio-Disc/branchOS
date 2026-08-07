/* SPDX-License-Identifier: BSD-3-Clause
 *
 * HCI ISO golden frame: HCI_LE_Setup_ISO_Data_Path (0x2052, host HCI table
 * opcode; the controller's hci_cmd_handler_table @ 0x5bca8 maps 0x2052 ->
 * le_setup_iso_data_path @ 0x22fd4).
 *
 * Input data path (host → controller) on ISO handle 0x000E via the HCI path
 * (Data_Path_ID=0x00), transparent codec (Coding_Format=0x03, no vendor),
 * zero controller delay, empty codec configuration.
 */
#ifndef HCI_ISO_LE_SETUP_ISO_DATA_PATH_H
#define HCI_ISO_LE_SETUP_ISO_DATA_PATH_H

#include "hci_iso_common.h"

#define HCI_ISO_SETUP_ISO_DATA_PATH_OPCODE HCI_LE_SETUP_ISO_DATA_PATH
#define HCI_ISO_SETUP_ISO_DATA_PATH_PARAM_LEN 13U
#define HCI_ISO_SETUP_ISO_DATA_PATH_FRAME_LEN (HCI_CMD_HDR_SIZE + HCI_ISO_SETUP_ISO_DATA_PATH_PARAM_LEN)

#define HCI_ISO_SETUP_ISO_DATA_PATH_FIXED_LEN 13U /* no codec config */

/* Connection_Handle(2) + Data_Path_Direction(1) + Data_Path_ID(1) +
 * Codec_ID[5] + Controller_Delay(3) + Codec_Configuration_Length(1). */
static const uint8_t hci_iso_le_setup_iso_data_path_params[HCI_ISO_SETUP_ISO_DATA_PATH_PARAM_LEN] = {
    0x0E, 0x00, /* Connection_Handle = 0x000E */
    0x00,       /* Data_Path_Direction = Input (host → controller) */
    0x00,       /* Data_Path_ID = HCI */
    0x03,       /* Codec_ID.Coding_Format = Transparent Data */
    0x00, 0x00, /* Codec_ID.Company_ID = 0 */
    0x00, 0x00, /* Codec_ID.Vendor_Specific_Codec_ID = 0 */
    0x00, 0x00, 0x00, /* Controller_Delay = 0 us */
    0x00,       /* Codec_Configuration_Length = 0 */
};

static const hci_iso_field_t hci_iso_le_setup_iso_data_path_fields[] = {
    {"Connection_Handle", 0, 2, 0x000E},
    {"Data_Path_Direction", 2, 1, 0x00},
    {"Data_Path_ID", 3, 1, 0x00},
    {"Codec_ID.Coding_Format", 4, 1, 0x03},
    {"Codec_ID.Company_ID", 5, 2, 0x0000},
    {"Codec_ID.Vendor_Specific_Codec_ID", 7, 2, 0x0000},
    {"Controller_Delay", 9, 3, 0},
    {"Codec_Configuration_Length", 12, 1, 0x00},
};

static const hci_iso_golden_t hci_iso_le_setup_iso_data_path = {
    "LE_Setup_ISO_Data_Path",
    HCI_ISO_SETUP_ISO_DATA_PATH_OPCODE,
    HCI_ISO_SETUP_ISO_DATA_PATH_PARAM_LEN,
    hci_iso_le_setup_iso_data_path_params,
    hci_iso_le_setup_iso_data_path_fields,
    sizeof(hci_iso_le_setup_iso_data_path_fields) /
        sizeof(hci_iso_le_setup_iso_data_path_fields[0]),
    NULL,
    0,
};

#endif /* HCI_ISO_LE_SETUP_ISO_DATA_PATH_H */
