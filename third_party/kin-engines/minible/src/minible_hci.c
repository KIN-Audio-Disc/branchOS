/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * HCI RX normalization. The controller hands the host a byte stream; the
 * engine only consumes the canonical [code][plen][payload] view. A declared
 * plen longer than the bytes present (or the fixed ABI payload cap) is
 * clamped and reported truncated, never copied past the input.
 */
#include "minible/minible_modules.h"

#include <string.h>

void mb_hci_init(mb_hci_t *hci) {
    if (hci == NULL) {
        return;
    }
    memset(hci, 0, sizeof(*hci));
}

int32_t mb_hci_normalize_state(mb_hci_t *hci, const uint8_t *packet, int32_t len,
                               mb_hci_frame_t *out, mb_health_t *health) {
    if (out == NULL) {
        return MB_ERR_BAD_ARG;
    }
    memset(out, 0, sizeof(*out));
    out->handle = -1;
    out->status = -1;
    if (hci == NULL || packet == NULL || len < 2) {
        return MB_ERR_BAD_ARG;
    }

    const int32_t code = packet[0];
    const int32_t plen = packet[1];
    const int32_t available = len - 2;
    int32_t payload_len = plen < available ? plen : available;
    if (payload_len > MB_LIMIT_HCI_FRAME_PAYLOAD_MAX) {
        payload_len = MB_LIMIT_HCI_FRAME_PAYLOAD_MAX;
    }
    const int32_t truncated = (plen > available) || (plen > MB_LIMIT_HCI_FRAME_PAYLOAD_MAX);

    out->code = code;
    out->plen = plen;
    out->payload_len = payload_len;
    out->truncated = truncated;
    for (int32_t i = 0; i < payload_len; ++i) {
        out->payload[i] = packet[2 + i];
    }

    if (code == MB_LIMIT_HCI_EVT_DISCONNECT) {
        /* [code][plen][status][handle u16][reason]. The Lite image read the
         * handle at the no-plen offsets, so conn_remove missed and the slot
         * stayed in_use forever — the phantom connection behind the refusal
         * of a second link. */
        out->kind = MB_HCI_KIND_DISCONNECT;
        if (payload_len >= 1) {
            out->status = out->payload[0];
        }
        if (payload_len >= 3) {
            out->handle = out->payload[1] | (out->payload[2] << 8);
        }
    } else if (code == MB_LIMIT_HCI_EVT_LE_META) {
        out->kind = MB_HCI_KIND_LE_META;
        if (payload_len >= 1) {
            out->subevent = out->payload[0];
        }
        if (out->subevent == MB_LIMIT_HCI_SUBEVENT_LE_CONN_COMPLETE) {
            out->kind = MB_HCI_KIND_LE_CONN_COMPLETE;
            if (payload_len >= 2) {
                out->status = out->payload[1];
            }
            if (payload_len >= 4) {
                out->handle = out->payload[2] | (out->payload[3] << 8);
            }
        }
    } else if (code == MB_LIMIT_HCI_EVT_CMD_COMPLETE) {
        out->kind = MB_HCI_KIND_COMMAND_COMPLETE;
        if (payload_len >= 1) {
            out->status = out->payload[0];
        }
    }

    ++hci->frames;
    if (truncated) {
        ++hci->truncated;
    }
    if (out->kind == MB_HCI_KIND_COMMAND_COMPLETE) {
        ++hci->cmd_complete;
    } else if (out->kind == MB_HCI_KIND_DISCONNECT) {
        ++hci->disconnects;
    } else if (out->kind == MB_HCI_KIND_LE_CONN_COMPLETE) {
        ++hci->le_conn_complete;
    }
    if (health != NULL) {
        ++health->hci_frames;
        if (truncated) {
            ++health->hci_truncated;
        }
    }
    return MB_OK;
}

int32_t mb_hci_frame_event(const mb_hci_frame_t *frame, mb_event_t *out) {
    if (frame == NULL || out == NULL) {
        return MB_ERR_BAD_ARG;
    }
    memset(out, 0, sizeof(*out));
    out->type = MB_EVT_NONE;
    out->handle = -1;
    out->status = -1;
    if (frame->kind == MB_HCI_KIND_DISCONNECT) {
        out->type = MB_EVT_DISCONNECT_IND;
        out->handle = frame->handle;
        out->status = frame->status;
        return MB_OK;
    }
    if (frame->kind == MB_HCI_KIND_LE_CONN_COMPLETE && frame->status == 0 &&
        frame->payload_len >= 12) {
        out->type = MB_EVT_CONNECT_IND;
        out->handle = frame->handle;
        out->status = 0;
        out->addr_type = frame->payload[5];
        for (int32_t i = 0; i < MB_LIMIT_ADDR_LEN; ++i) {
            out->addr[i] = frame->payload[6 + i];
        }
    }
    return MB_OK;
}

const char *mb_hci_kind_name(int32_t kind) {
    switch (kind) {
    case MB_HCI_KIND_COMMAND_COMPLETE: return "MB_HCI_KIND_COMMAND_COMPLETE";
    case MB_HCI_KIND_DISCONNECT: return "MB_HCI_KIND_DISCONNECT";
    case MB_HCI_KIND_LE_CONN_COMPLETE: return "MB_HCI_KIND_LE_CONN_COMPLETE";
    case MB_HCI_KIND_LE_META: return "MB_HCI_KIND_LE_META";
    case MB_HCI_KIND_UNKNOWN:
    default: return "MB_HCI_KIND_UNKNOWN";
    }
}
