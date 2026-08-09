/* SPDX-License-Identifier: BSD-3-Clause */
/* ISO data path and codec interface for miniBLE LE Audio unicast.
 * Provides SDU reassembly and a vtable for the Phase-3 LC3 codec. */
#ifndef MINI_ISO_H
#define MINI_ISO_H

#include <stdint.h>
#include <stdbool.h>

#define MINI_ISO_SDU_SLOTS    4
#define MINI_ISO_SDU_MAX_LEN  256

/* SDU reassembly ring — bounded, no malloc. */
typedef struct {
    uint16_t conn_handle;
    uint16_t len;
    uint8_t  data[MINI_ISO_SDU_MAX_LEN];
    bool     in_use;
} mini_iso_sdu_t;

void mini_iso_init(void);

/* Handle an ISO data packet (HCI packet type 0x05 arriving as ACL).
 * Reassembles fragmented SDUs and delivers complete frames to the codec. */
void mini_iso_handle_acl_iso(uint16_t conn_handle, const uint8_t *data, uint16_t len);

/* Handle LE Meta events for ISO (CIS Request/Established/Terminated).
 * Wire into miniBLE.c hci_evt_handler's HCI_EVT_LE_META case.
 * Consumes: 0x1A (CIS Request), 0x1B (CIS Established), 0x1C (CIS Terminated). */
void mini_iso_handle_le_meta(uint8_t subevt, const uint8_t *data, uint16_t len);

/* Get the next complete SDU for consumption. Returns NULL if empty. */
const mini_iso_sdu_t *mini_iso_get_next_sdu(void);

#endif
