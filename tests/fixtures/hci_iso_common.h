/* SPDX-License-Identifier: BSD-3-Clause
 *
 * HCI ISO conformance fixtures — shared definitions.
 *
 * Golden frames for the LE Audio / ISO HCI command surface (Core Spec 5.3,
 * Vol 4 Part E §7.8.97–7.8.110). Every fixture is a byte-exact little-endian
 * HCI command packet (4-byte header + parameters) plus the field table that
 * produced it, so a client that re-encodes the fields with its own writer
 * must reproduce the golden bytes exactly.
 *
 * Sources:
 *  - opcodes: the CM4 controller's host-facing HCI command dispatch table
 *    (hci_cmd_handler @ 0x20f74 linear-scans hci_cmd_handler_table @ 0x5bca8,
 *    89 x 8-byte {opcode u16, pad, handler|1}) — 0x204B -> le_set_cig_params
 *    @ 0x20a80, 0x204D -> le_create_cis @ 0x54a3e, 0x2051 -> le_create_bis
 *    @ 0x22f24, 0x2052 -> le_setup_iso_data_path @ 0x22fd4, 0x2053 ->
 *    le_remove_iso_data_path @ 0x24610.
 *    NOTE: this CEVA/RW controller uses its own opcode assignments. Do NOT use
 *    the Core Spec standard values (LE Set CIG Parameters = 0x2062, LE Create
 *    CIS = 0x2064, LE Create BIG = 0x2068) nor the vendored Cordio hci_defs.h
 *    OCF numbering for these: they differ from what this controller dispatches.
 *    The 0x2060–0x206F range is the ISO/system table (0x5ce50 slot dispatch /
 *    RAM requests), NOT host HCI — 0x206B (le_big_sync_create) is kept below
 *    only as a system-table-only marker.
 *  - LE Audio GATT service/characteristic UUIDs: Bluetooth SIG GSS assigned
 *    numbers (mirrored by nordicsemi/bluetooth-numbers-database).
 */
#ifndef HCI_ISO_COMMON_H
#define HCI_ISO_COMMON_H

#include <stddef.h>
#include <stdint.h>

/* HCI packet header (Core Spec Vol 2 Part E §5.4.1) */
#define HCI_CMD_HDR_SIZE 4U /* opcode u16 LE + param length u16 LE */

/* LE Controller command group */
#define HCI_OGF_LE_CONTROLLER 0x08U

#define HCI_OPCODE(ogf, ocf) ((uint16_t)(((ogf) << 10) | (ocf)))

/* LE Audio ISO command opcodes — host HCI table (hci_cmd_handler_table
 * @ 0x5bca8), NOT Core Spec 5.3 standard values */
#define HCI_LE_SET_CIG_PARAMETERS 0x204BU
#define HCI_LE_CREATE_CIS 0x204DU
#define HCI_LE_CREATE_BIS 0x2051U
#define HCI_LE_SETUP_ISO_DATA_PATH 0x2052U
/* System-table only (0x5ce50), NOT host-reachable — kept as a marker. */
#define HCI_LE_BIG_CREATE_SYNC_SYS 0x206BU

/* Bluetooth Base UUID: 00000000-0000-1000-8000-00805F9B34FB.
 * A 16-bit assigned number N expands to 0000N000-0000-1000-8000-00805F9B34FB.
 * GATT transmits 128-bit UUIDs least-significant byte first, so byte 0 of the
 * wire form is the base UUID's most significant octet (FB). */
#define BT_BASE_UUID_LE_B0 0xFB
#define BT_BASE_UUID_LE_B1 0x34
#define BT_BASE_UUID_LE_B2 0x9B
#define BT_BASE_UUID_LE_B3 0x5F
#define BT_BASE_UUID_LE_B4 0x80
#define BT_BASE_UUID_LE_B5 0x00
#define BT_BASE_UUID_LE_B6 0x00
#define BT_BASE_UUID_LE_B7 0x80
#define BT_BASE_UUID_LE_B8 0x00
#define BT_BASE_UUID_LE_B9 0x10
#define BT_BASE_UUID_LE_B10 0x00
#define BT_BASE_UUID_LE_B11 0x00

/* One spec field inside an HCI command parameter block: where it lives and
 * the value the encoder must have written (LE byte order on the wire). */
typedef struct {
    const char *name;
    uint16_t offset; /* byte offset into the parameter block */
    uint16_t size;   /* octets on the wire */
    uint32_t value;  /* logical value, LE-encoded at `offset` */
} hci_iso_field_t;

/* A fixed multi-byte array field (e.g. 16-octet Broadcast_Code) whose value
 * is not a scalar. The encoder must reproduce these bytes verbatim. */
typedef struct {
    const char *name;
    uint16_t offset;        /* byte offset into the parameter block */
    uint16_t size;          /* octets on the wire */
    const uint8_t *bytes;   /* expected wire bytes */
} hci_iso_byte_field_t;

/* A golden command: 4-byte header + parameter bytes, plus the field table. */
typedef struct {
    const char *name;
    uint16_t opcode;
    uint16_t param_len;
    const uint8_t *params;
    const hci_iso_field_t *fields;
    size_t field_count;
    const hci_iso_byte_field_t *byte_fields;
    size_t byte_field_count;
} hci_iso_golden_t;

/* Little-endian readers used by the conformance test. */
static inline uint16_t hci_iso_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t hci_iso_le24(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
}

#endif /* HCI_ISO_COMMON_H */
