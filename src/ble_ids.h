/* SPDX-License-Identifier: BSD-3-Clause */
/* >>> GENERATED from tools/ble_ids.py — do not edit by hand. */
/*
 * GENERATED from tools/ble_ids.py — do not edit by hand.
 *
 * The BLE device identity constants (advertised local names + the KDP /
 * Device Information UUIDs) previously hand-mirrored across the firmware,
 * host tools, desktop mirror and iOS client (docs/AUDIT_ARCH_DRAFT.md
 * findings F-06/F-07). Everything below is derived from the single table
 * in tools/ble_ids.py; the 16-byte wire arrays are the little-endian
 * byte-reverse of the canonical strings (BT Core Spec Vol 3 Part C
 * §11.1), matching ns_ble_char2uuid() and the gatt_mini.c serialisation.
 *
 * Regenerate with:
 *
 *     python3 tools/gen_ble_ids.py
 */
#ifndef AP510_BLE_IDS_H
#define AP510_BLE_IDS_H

/*
 * Advertised local names (scan response). The firmware advertises
 * AP510_BLE_DEVICE_NAME; AP510_BLE_DEVICE_NAME_ALT is the historical
 * alternate the iOS client and older tools still match against.
 */
#define AP510_BLE_DEVICE_NAME "KIN Media"
#define AP510_BLE_DEVICE_NAME_ALT "AP510DL-BLE"

/* KDP service — the 128-bit UUID in the P0 adv data — 19b10000-0000-537e-4f6c-d104768a1214. */
#define AP510_BLE_UUID_STR_KDP_SERVICE "19b10000-0000-537e-4f6c-d104768a1214"
#define AP510_BLE_UUID_HEX_KDP_SERVICE "19b100000000537e4f6cd104768a1214"
#define AP510_BLE_UUID_BYTES_KDP_SERVICE                                                           \
    {0x14, 0x12, 0x8A, 0x76, 0x04, 0xD1, 0x6C, 0x4F, 0x7E, 0x53, 0x00, 0x00, 0x00, 0x00, 0xB1, 0x19}

/* Status …1001 — read + notify (4-byte report) — 19b10000-1001-537e-4f6c-d104768a1214. */
#define AP510_BLE_UUID_STR_STATUS "19b10000-1001-537e-4f6c-d104768a1214"
#define AP510_BLE_UUID_HEX_STATUS "19b100001001537e4f6cd104768a1214"
#define AP510_BLE_UUID_BYTES_STATUS                                                                \
    {0x14, 0x12, 0x8A, 0x76, 0x04, 0xD1, 0x6C, 0x4F, 0x7E, 0x53, 0x01, 0x10, 0x00, 0x00, 0xB1, 0x19}

/* Command …1002 — read/write, 20 B fixed, ENC — 19b10000-1002-537e-4f6c-d104768a1214. */
#define AP510_BLE_UUID_STR_COMMAND "19b10000-1002-537e-4f6c-d104768a1214"
#define AP510_BLE_UUID_HEX_COMMAND "19b100001002537e4f6cd104768a1214"
#define AP510_BLE_UUID_BYTES_COMMAND                                                               \
    {0x14, 0x12, 0x8A, 0x76, 0x04, 0xD1, 0x6C, 0x4F, 0x7E, 0x53, 0x02, 0x10, 0x00, 0x00, 0xB1, 0x19}

/* KDP chunk …1003 — notify only — 19b10000-1003-537e-4f6c-d104768a1214. */
#define AP510_BLE_UUID_STR_KDP_CHUNK "19b10000-1003-537e-4f6c-d104768a1214"
#define AP510_BLE_UUID_HEX_KDP_CHUNK "19b100001003537e4f6cd104768a1214"
#define AP510_BLE_UUID_BYTES_KDP_CHUNK                                                             \
    {0x14, 0x12, 0x8A, 0x76, 0x04, 0xD1, 0x6C, 0x4F, 0x7E, 0x53, 0x03, 0x10, 0x00, 0x00, 0xB1, 0x19}

/* Uplink …1004 — write / write-no-rsp, ENC — 19b10000-1004-537e-4f6c-d104768a1214. */
#define AP510_BLE_UUID_STR_UPLINK "19b10000-1004-537e-4f6c-d104768a1214"
#define AP510_BLE_UUID_HEX_UPLINK "19b100001004537e4f6cd104768a1214"
#define AP510_BLE_UUID_BYTES_UPLINK                                                                \
    {0x14, 0x12, 0x8A, 0x76, 0x04, 0xD1, 0x6C, 0x4F, 0x7E, 0x53, 0x04, 0x10, 0x00, 0x00, 0xB1, 0x19}

/* Device Information service — standard 0x180A — 0000180a-0000-1000-8000-00805f9b34fb. */
#define AP510_BLE_UUID_STR_DIS_SERVICE "0000180a-0000-1000-8000-00805f9b34fb"
#define AP510_BLE_UUID_HEX_DIS_SERVICE "0000180a00001000800000805f9b34fb"
#define AP510_BLE_UUID_BYTES_DIS_SERVICE                                                           \
    {0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00, 0x0A, 0x18, 0x00, 0x00}

/* <<< END GENERATED (tools/ble_ids.py) */
#endif
