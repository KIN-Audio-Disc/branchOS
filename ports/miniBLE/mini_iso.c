/* SPDX-License-Identifier: BSD-3-Clause */
/* ISO data path and LE Meta event handler for miniBLE LE Audio unicast. */
#include "mini_iso.h"
#include "hci_mini.h"
#include "iso_codec.h"
#include "le_audio_services.h"
#include "mini_cig.h"

#include <string.h>

/* ASCS v1.0 Table 3.5 ASE_State values (le_audio_services.h owns the state
 * machine; these are the two values the CIS-established event must drive —
 * Enabling(0x03) → Streaming(0x04), verified against the Zephyr BAP
 * bt_bap_ep_state enum). */

static mini_iso_sdu_t s_sdu_ring[MINI_ISO_SDU_SLOTS];
static int s_sdu_head;
static int s_sdu_tail;

const iso_codec_ops_t *g_iso_codec;

void iso_codec_bind(const iso_codec_ops_t *ops) {
    g_iso_codec = ops;
}

void mini_iso_init(void) {
    memset(s_sdu_ring, 0, sizeof(s_sdu_ring));
    s_sdu_head = 0;
    s_sdu_tail = 0;
}

/* Handle ISO data packet (HCI type 0x05 arriving as ACL).
 * ISO header: flags(1) + timestamp(4) + packet_seq(2) + SDU length(2) + SDU payload.
 * For simplicity, treat the entire ACL payload as the SDU. */
void mini_iso_handle_acl_iso(uint16_t conn_handle, const uint8_t *data, uint16_t len) {
    if (len < 4)
        return; /* minimum ISO header */
    /* Skip the ISO header (flags + timestamp + seq + sdu_len = ~9 bytes)
     * and deliver the payload to the codec or the SDU ring. */
    uint16_t payload_offset = 4; /* skip flags */
    if (len <= payload_offset)
        return;
    uint16_t payload_len = len - payload_offset;

    int next = (s_sdu_tail + 1) % MINI_ISO_SDU_SLOTS;
    if (next == s_sdu_head)
        return; /* ring full, drop */

    s_sdu_ring[s_sdu_tail].conn_handle = conn_handle;
    s_sdu_ring[s_sdu_tail].len =
        payload_len < MINI_ISO_SDU_MAX_LEN ? payload_len : MINI_ISO_SDU_MAX_LEN;
    memcpy(s_sdu_ring[s_sdu_tail].data, data + payload_offset, s_sdu_ring[s_sdu_tail].len);
    s_sdu_ring[s_sdu_tail].in_use = true;
    s_sdu_tail = next;
}

const mini_iso_sdu_t *mini_iso_get_next_sdu(void) {
    if (s_sdu_head == s_sdu_tail)
        return NULL;
    mini_iso_sdu_t *sdu = &s_sdu_ring[s_sdu_head];
    sdu->in_use = false;
    s_sdu_head = (s_sdu_head + 1) % MINI_ISO_SDU_SLOTS;
    return sdu;
}

/* LE Meta event handler for ISO — consumes CIS Request/Established/Terminated.
 * Wire into miniBLE.c hci_evt_handler's HCI_EVT_LE_META case.
 * Subevents: 0x1A (LE CIS Request), 0x1B (LE CIS Established),
 *            0x1C (LE CIS Terminated). */
void mini_iso_handle_le_meta(uint8_t subevt, const uint8_t *data, uint16_t len) {
    switch (subevt) {
    case 0x1A: { /* LE CIS Request */
        if (len < 4)
            break;
        uint16_t acl_handle = data[0] | (data[1] << 8);
        uint16_t cis_handle = data[2] | (data[3] << 8);
        (void)acl_handle;
        (void)cis_handle;
        /* Auto-accept the CIS request */
        hci_le_accept_cis_request(cis_handle);
        break;
    }
    case 0x1B: { /* LE CIS Established */
        if (len < 5)
            break;
        uint8_t status = data[0];
        uint16_t cis_handle = data[1] | (data[2] << 8);
        if (status == 0) {
            mini_cis_t *cis = mini_cig_lookup_by_cis(cis_handle);
            if (cis)
                cis->state = MINI_CIS_STATE_ESTABLISHED;
            /* ASCS v1.0 §3.6.2 sink flow: a successfully established CIS
             * drives the sink ASE Enabling (0x03) → Streaming (0x04)
             * transition — the ASE is waiting in Enabling after Start. */
            if (le_audio_ase_get_state() == ASCS_ASE_STATE_ENABLING)
                le_audio_ase_set_state(ASCS_ASE_STATE_STREAMING);
        }
        break;
    }
    case 0x1C: { /* LE CIS Terminated */
        if (len < 5)
            break;
        uint8_t status = data[0];
        uint16_t cis_handle = data[1] | (data[2] << 8);
        (void)status;
        mini_cig_remove_cis(cis_handle);
        break;
    }
    default:
        break;
    }
}
