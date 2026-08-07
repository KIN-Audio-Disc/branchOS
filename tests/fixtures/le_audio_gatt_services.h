/* SPDX-License-Identifier: BSD-3-Clause
 *
 * LE Audio GATT service-layout conformance fixture.
 *
 * 128-bit UUID layout for the four LE Audio services a KIN mirror/peer must
 * discover to drive unicast (CIS) and broadcast (BIG) audio:
 *
 *   PACS  Published Audio Capabilities     0x1850
 *   ASCS  Audio Stream Control Service     0x184E
 *   BASS  Broadcast Audio Scan Service     0x184F
 *   TMAS  Telephony and Media Audio        0x1855
 *
 * Service and characteristic 16-bit numbers are the Bluetooth SIG GSS
 * assigned numbers (Core Spec 5.3 + LE Audio specs; mirrored by
 * nordicsemi/bluetooth-numbers-database). Each entry carries the full
 * 128-bit UUID in GATT wire order (little-endian, byte 0 = base UUID MSB)
 * plus the characteristic properties the spec requires.
 *
 * This table is the oracle for tests/test_ble_gatt.c and for any port
 * (miniBLE builders, KINView, desktop) that registers or parses these
 * services. Update only from the SIG assigned numbers.
 */
#ifndef LE_AUDIO_GATT_SERVICES_H
#define LE_AUDIO_GATT_SERVICES_H

#include <stdint.h>

/* Bluetooth Base UUID expansion: 0x0000NNNN-0000-1000-8000-00805F9B34FB
 * with the 16-bit number NNNN inserted at bytes 2..3 (MSB first). On the
 * GATT wire the 128-bit UUID is transmitted little-endian, i.e. reversed. */
#define LE_AUDIO_UUID128(u16)                                                                    \
    {                                                                                            \
        BT_BASE_UUID_LE_B0, BT_BASE_UUID_LE_B1, BT_BASE_UUID_LE_B2, BT_BASE_UUID_LE_B3,          \
            BT_BASE_UUID_LE_B4, BT_BASE_UUID_LE_B5, BT_BASE_UUID_LE_B6, BT_BASE_UUID_LE_B7,      \
            BT_BASE_UUID_LE_B8, BT_BASE_UUID_LE_B9, BT_BASE_UUID_LE_B10, BT_BASE_UUID_LE_B11,    \
            (uint8_t)((u16)&0xFF), (uint8_t)(((u16) >> 8) & 0xFF), 0x00, 0x00                    \
    }

#include "hci_iso_common.h" /* BT_BASE_UUID_LE_* */

/* GATT Characteristic Properties (Core Spec Vol 3 Part G §3.3.1.1) */
#define LE_AUDIO_PROP_BROADCAST 0x01
#define LE_AUDIO_PROP_READ 0x02
#define LE_AUDIO_PROP_WRITE_NO_RSP 0x04
#define LE_AUDIO_PROP_WRITE 0x08
#define LE_AUDIO_PROP_NOTIFY 0x10
#define LE_AUDIO_PROP_INDICATE 0x20
#define LE_AUDIO_PROP_AUTH_SIGN_WRITE 0x40
#define LE_AUDIO_PROP_EXTENDED 0x80

typedef struct {
    const char *name;
    uint16_t uuid16;       /* SIG assigned 16-bit number */
    uint8_t uuid128[16];   /* full UUID, GATT wire order (little-endian) */
    uint8_t properties;    /* GATT characteristic properties bitmap */
} le_audio_gatt_char_t;

typedef struct {
    const char *name;
    uint16_t uuid16;                    /* SIG assigned 16-bit number */
    uint8_t uuid128[16];                /* full UUID, GATT wire order */
    const le_audio_gatt_char_t *chars;  /* characteristic layout */
    size_t num_chars;
} le_audio_gatt_service_t;

static const le_audio_gatt_char_t kPacsChars[] = {
    {"Sink PAC", 0x2BC9, LE_AUDIO_UUID128(0x2BC9),
     LE_AUDIO_PROP_READ | LE_AUDIO_PROP_NOTIFY},
    {"Sink Audio Locations", 0x2BCA, LE_AUDIO_UUID128(0x2BCA),
     LE_AUDIO_PROP_READ | LE_AUDIO_PROP_WRITE},
    {"Source PAC", 0x2BCB, LE_AUDIO_UUID128(0x2BCB),
     LE_AUDIO_PROP_READ | LE_AUDIO_PROP_NOTIFY},
    {"Source Audio Locations", 0x2BCC, LE_AUDIO_UUID128(0x2BCC),
     LE_AUDIO_PROP_READ | LE_AUDIO_PROP_WRITE},
    {"Available Audio Contexts", 0x2BCD, LE_AUDIO_UUID128(0x2BCD),
     LE_AUDIO_PROP_READ | LE_AUDIO_PROP_NOTIFY},
    {"Supported Audio Contexts", 0x2BCE, LE_AUDIO_UUID128(0x2BCE),
     LE_AUDIO_PROP_READ},
};

static const le_audio_gatt_char_t kAscsChars[] = {
    {"Sink ASE", 0x2BC4, LE_AUDIO_UUID128(0x2BC4), LE_AUDIO_PROP_READ | LE_AUDIO_PROP_NOTIFY},
    {"Source ASE", 0x2BC5, LE_AUDIO_UUID128(0x2BC5), LE_AUDIO_PROP_READ | LE_AUDIO_PROP_NOTIFY},
    {"ASE Control Point", 0x2BC6, LE_AUDIO_UUID128(0x2BC6),
     LE_AUDIO_PROP_WRITE | LE_AUDIO_PROP_INDICATE},
};

static const le_audio_gatt_char_t kBassChars[] = {
    {"Broadcast Audio Scan Control Point", 0x2BC7, LE_AUDIO_UUID128(0x2BC7),
     LE_AUDIO_PROP_WRITE | LE_AUDIO_PROP_INDICATE},
    {"Broadcast Receive State", 0x2BC8, LE_AUDIO_UUID128(0x2BC8),
     LE_AUDIO_PROP_READ | LE_AUDIO_PROP_NOTIFY},
};

static const le_audio_gatt_char_t kTmasChars[] = {
    {"TMAP Role", 0x2B51, LE_AUDIO_UUID128(0x2B51), LE_AUDIO_PROP_READ},
};

static const le_audio_gatt_service_t kLeAudioGattServices[] = {
    {"Published Audio Capabilities", 0x1850, LE_AUDIO_UUID128(0x1850), kPacsChars,
     sizeof(kPacsChars) / sizeof(kPacsChars[0])},
    {"Audio Stream Control Service", 0x184E, LE_AUDIO_UUID128(0x184E), kAscsChars,
     sizeof(kAscsChars) / sizeof(kAscsChars[0])},
    {"Broadcast Audio Scan Service", 0x184F, LE_AUDIO_UUID128(0x184F), kBassChars,
     sizeof(kBassChars) / sizeof(kBassChars[0])},
    {"Telephony and Media Audio", 0x1855, LE_AUDIO_UUID128(0x1855), kTmasChars,
     sizeof(kTmasChars) / sizeof(kTmasChars[0])},
};

#define LE_AUDIO_NUM_SERVICES \
    (sizeof(kLeAudioGattServices) / sizeof(kLeAudioGattServices[0]))

#endif /* LE_AUDIO_GATT_SERVICES_H */
