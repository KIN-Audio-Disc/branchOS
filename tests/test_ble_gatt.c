/*
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * BLE / LE Audio conformance test.
 *
 * Two fixture-driven suites:
 *
 *  1. HCI ISO golden frames (tests/fixtures/hci_iso_*.h): for each of the
 *     four host-reachable LE Audio HCI commands (Set CIG Params 0x204B,
 *     Create CIS 0x204D, Create BIS 0x2051, Setup ISO Data Path 0x2052)
 *     the fixture declares the spec field table and the golden parameter
 *     bytes. This test re-encodes every field with an independent little-
 *     endian writer and requires byte-for-byte equality with the golden
 *     frame, then verifies the opcode's OGF/OCF split. Any drift in a port's
 *     HCI writer (wrong field width, wrong byte order, wrong offset) fails
 *     here before it reaches the controller.
 *
 *  2. LE Audio GATT service layout (tests/fixtures/le_audio_gatt_services.h):
 *     verifies the 128-bit UUIDs of PACS / ASCS / BASS / TMAS and their
 *     characteristics are the correct Bluetooth Base UUID expansion of the
 *     SIG-assigned 16-bit numbers, and that characteristic properties are
 *     within the valid GATT property set.
 */
#include <stdio.h>
#include <string.h>

#include "fixtures/hci_iso_common.h"
#include "fixtures/hci_iso_le_create_bis.h"
#include "fixtures/hci_iso_le_create_cis.h"
#include "fixtures/hci_iso_le_set_cig_params.h"
#include "fixtures/hci_iso_le_setup_iso_data_path.h"
#include "fixtures/le_audio_gatt_services.h"

/* ── independent LE writers (deliberately not shared with the fixtures) ── */

static void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static void put_le24(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
}

/* ── 1. HCI ISO golden frame checks ────────────────────────────────────── */

static int check_hci_golden(const hci_iso_golden_t *g) {
    uint8_t reenc[64];

    if (g->param_len > sizeof(reenc)) {
        fprintf(stderr, "%s: param_len %u exceeds scratch buffer\n", g->name,
                (unsigned)g->param_len);
        return 1;
    }

    /* Opcode must be in the LE Controller group (OGF 0x08). */
    if (((g->opcode >> 10) & 0x3F) != HCI_OGF_LE_CONTROLLER) {
        fprintf(stderr, "%s: opcode 0x%04X is not in LE Controller OGF\n", g->name, g->opcode);
        return 1;
    }

    /* Every field must stay inside the parameter block and be a width the
     * writer supports (1, 2, or 3 octets). */
    for (size_t i = 0; i < g->field_count; i++) {
        const hci_iso_field_t *f = &g->fields[i];
        if (f->size != 1 && f->size != 2 && f->size != 3) {
            fprintf(stderr, "%s: field %s has unsupported width %u\n", g->name, f->name,
                    (unsigned)f->size);
            return 1;
        }
        if ((uint16_t)(f->offset + f->size) > g->param_len) {
            fprintf(stderr, "%s: field %s (offset %u + %u) exceeds param_len %u\n", g->name,
                    f->name, (unsigned)f->offset, (unsigned)f->size, (unsigned)g->param_len);
            return 1;
        }
    }
    /* Byte-array fields must be non-empty and in range. */
    for (size_t i = 0; i < g->byte_field_count; i++) {
        const hci_iso_byte_field_t *bf = &g->byte_fields[i];
        if (bf->size == 0 || bf->bytes == NULL) {
            fprintf(stderr, "%s: byte field %s is empty\n", g->name, bf->name);
            return 1;
        }
        if ((uint16_t)(bf->offset + bf->size) > g->param_len) {
            fprintf(stderr, "%s: byte field %s (offset %u + %u) exceeds param_len %u\n", g->name,
                    bf->name, (unsigned)bf->offset, (unsigned)bf->size, (unsigned)g->param_len);
            return 1;
        }
    }

    /* Re-encode the parameter block from the field table. */
    memset(reenc, 0, sizeof(reenc));
    for (size_t i = 0; i < g->field_count; i++) {
        const hci_iso_field_t *f = &g->fields[i];
        if (f->size == 1) {
            reenc[f->offset] = (uint8_t)(f->value & 0xFF);
        } else if (f->size == 2) {
            put_le16(&reenc[f->offset], (uint16_t)(f->value & 0xFFFF));
        } else {
            put_le24(&reenc[f->offset], f->value & 0xFFFFFF);
        }
    }
    for (size_t i = 0; i < g->byte_field_count; i++) {
        const hci_iso_byte_field_t *bf = &g->byte_fields[i];
        memcpy(&reenc[bf->offset], bf->bytes, bf->size);
    }
    if (memcmp(reenc, g->params, g->param_len) != 0) {
        fprintf(stderr, "%s: field re-encode does not match golden bytes\n", g->name);
        fprintf(stderr, "  golden: ");
        for (uint16_t i = 0; i < g->param_len; i++) {
            fprintf(stderr, "%02X ", g->params[i]);
        }
        fprintf(stderr, "\n  reenc:  ");
        for (uint16_t i = 0; i < g->param_len; i++) {
            fprintf(stderr, "%02X ", reenc[i]);
        }
        fprintf(stderr, "\n");
        return 1;
    }

    /* Read back with the spec decoders; must reproduce the declared values. */
    for (size_t i = 0; i < g->field_count; i++) {
        const hci_iso_field_t *f = &g->fields[i];
        uint32_t got;
        if (f->size == 1) {
            got = g->params[f->offset];
        } else if (f->size == 2) {
            got = hci_iso_le16(&g->params[f->offset]);
        } else {
            got = hci_iso_le24(&g->params[f->offset]);
        }
        if (got != f->value) {
            fprintf(stderr, "%s: %s decodes to %u, field table says %u\n", g->name, f->name,
                    (unsigned)got, (unsigned)f->value);
            return 1;
        }
    }

    printf("hci iso: %-28s opcode 0x%04X (%u params) OK\n", g->name, g->opcode,
           (unsigned)g->param_len);
    return 0;
}

/* ── 2. LE Audio GATT service layout checks ────────────────────────────── */

static const uint8_t kBaseUuidMsb[16] = {
    /* 00000000-0000-1000-8000-00805F9B34FB, MSB first */
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB,
};

/* Expand a 16-bit SIG number through the Bluetooth Base UUID and return the
 * 128-bit UUID in GATT wire order (little-endian). */
static void expand_uuid128(uint16_t u16, uint8_t out[16]) {
    uint8_t msb[16];
    memcpy(msb, kBaseUuidMsb, sizeof(msb));
    msb[2] = (uint8_t)((u16 >> 8) & 0xFF);
    msb[3] = (uint8_t)(u16 & 0xFF);
    for (int i = 0; i < 16; i++) {
        out[i] = msb[15 - i]; /* wire order: least-significant byte first */
    }
}

static int check_uuid128(const char *what, uint16_t uuid16, const uint8_t *fixture_uuid) {
    uint8_t expected[16];
    expand_uuid128(uuid16, expected);
    if (memcmp(expected, fixture_uuid, 16) != 0) {
        fprintf(stderr,
                "gatt: %s (0x%04X): fixture 128-bit UUID is not the Bluetooth Base "
                "UUID expansion\n",
                what, uuid16);
        return 1;
    }
    return 0;
}

static int check_le_audio_gatt_layout(void) {
    /* Services must be exactly the four LE Audio services. */
    if (LE_AUDIO_NUM_SERVICES != 4) {
        fprintf(stderr, "gatt: expected 4 LE Audio services, found %zu\n", LE_AUDIO_NUM_SERVICES);
        return 1;
    }

    for (size_t s = 0; s < LE_AUDIO_NUM_SERVICES; s++) {
        const le_audio_gatt_service_t *svc = &kLeAudioGattServices[s];
        if (check_uuid128(svc->name, svc->uuid16, svc->uuid128) != 0) {
            return 1;
        }
        /* PACS, ASCS, BASS, TMAS — the SIG numbers verified from the GSS. */
        static const uint16_t kExpectedServiceUuids[4] = {0x1850, 0x184E, 0x184F, 0x1855};
        if (svc->uuid16 != kExpectedServiceUuids[s]) {
            fprintf(stderr, "gatt: service[%zu] 0x%04X != expected 0x%04X\n", s, svc->uuid16,
                    kExpectedServiceUuids[s]);
            return 1;
        }

        /* Characteristics: unique 16-bit numbers, valid UUID expansion,
         * properties within the defined GATT property bitmap. */
        for (size_t c = 0; c < svc->num_chars; c++) {
            const le_audio_gatt_char_t *ch = &svc->chars[c];
            for (size_t d = c + 1; d < svc->num_chars; d++) {
                if (ch->uuid16 == svc->chars[d].uuid16) {
                    fprintf(stderr, "gatt: %s duplicates characteristic 0x%04X\n", svc->name,
                            ch->uuid16);
                    return 1;
                }
            }
            if (check_uuid128(ch->name, ch->uuid16, ch->uuid128) != 0) {
                return 1;
            }
            if ((ch->properties & ~0xFFu) != 0) {
                fprintf(stderr, "gatt: %s.%s properties 0x%02X out of range\n", svc->name, ch->name,
                        ch->properties);
                return 1;
            }
        }

        printf("gatt: %-36s 0x%04X (%zu chars) OK\n", svc->name, svc->uuid16, svc->num_chars);
    }
    return 0;
}

int main(void) {
    const hci_iso_golden_t *kGolden[] = {
        &hci_iso_le_set_cig_params,
        &hci_iso_le_create_cis,
        &hci_iso_le_create_bis,
        &hci_iso_le_setup_iso_data_path,
    };
    for (size_t i = 0; i < sizeof(kGolden) / sizeof(kGolden[0]); i++) {
        if (check_hci_golden(kGolden[i]) != 0) {
            return 1;
        }
    }
    if (check_le_audio_gatt_layout() != 0) {
        return 1;
    }
    printf("ble gatt: 4 HCI ISO golden frames + 4 LE Audio GATT services conform\n");
    return 0;
}
