/* SPDX-License-Identifier: BSD-3-Clause */
#include "kdp_uplink.h"

#include "kdp_stream.h"
#include "kin_input.h"

/*
 * Pure decoder: walk the write buffer, op by op, handing each well-formed
 * message to the caller's callback. Stateless - the consumer (Wave B input
 * pipeline) owns encoder positions, button state and seq tracking, which keeps
 * this file free of any dependency on the firmware input task.
 *
 * Multi-byte fields are read byte-wise (little-endian), matching the downlink
 * encoder and the rest of the wire format.
 */

unsigned int kdp_uplink_decode(const uint8_t *data, size_t length, kdp_uplink_callback_t callback,
                               void *context) {
    size_t cursor = 0U;
    unsigned int count = 0U;

    if (data == NULL || callback == NULL) {
        return 0U;
    }

    while (cursor < length) {
        const uint8_t opcode = data[cursor++];

        switch (opcode) {
        case (uint8_t)KDP_UPLINK_OP_ENC_STATE: {
            kdp_uplink_enc_state_t event;

            /* u8 enc, i16 position. */
            if (length - cursor < 3U) {
                return count;
            }
            event.enc = data[cursor];
            event.position = (int16_t)(uint16_t)((uint16_t)data[cursor + 1U] |
                                                 ((uint16_t)data[cursor + 2U] << 8));
            cursor += 3U;
            callback(KDP_UPLINK_EVENT_ENC_STATE, &event, context);
            count++;
            break;
        }

        case (uint8_t)KDP_UPLINK_OP_BTN_EVENT: {
            kdp_uplink_btn_event_t event;

            /* u8 btn, u8 state, u8 seq. */
            if (length - cursor < 3U) {
                return count;
            }
            event.btn = data[cursor];
            event.state = data[cursor + 1U];
            event.seq = data[cursor + 2U];
            cursor += 3U;
            callback(KDP_UPLINK_EVENT_BTN_EVENT, &event, context);
            count++;
            break;
        }

        case (uint8_t)KDP_UPLINK_OP_RESYNC_REQUEST:
            callback(KDP_UPLINK_EVENT_RESYNC_REQUEST, NULL, context);
            count++;
            break;

        default:
            /* Unknown opcode: stop, never guess past a message we do not
             * understand. A malformed uplink must not be partially applied. */
            return count;
        }
    }

    return count;
}

/*
 * ── Consumer adapter ───────────────────────────────────────────────────────
 *
 * Device-side wiring of the decoder into the input pipeline. The freestanding
 * decode core above is untouched; this section owns the per-connection button
 * seq state and the INPUT_DESC / INPUT_STATE payloads that make the mirror's
 * virtual controls agree with the panel (KDP_V2.md §3.4/§3.5).
 *
 * All state is written from the BLE task (the uplink write handler and the
 * connect event) and read from the display task (the INPUT_STATE echo), the
 * same single-scalar cross-task pattern kin_input already uses.
 */

static struct {
    uint8_t last_btn_seq; /* last BTN_EVENT seq applied on this connection */
    uint32_t desc_epoch;  /* incremented on every connect (INPUT_DESC due) */
    uint32_t desc_seen;   /* last epoch the frame encoder has emitted */
} g_uplink;

static void write_u16(uint8_t *out, uint16_t value) {
    out[0] = (uint8_t)(value & 0xFFU);
    out[1] = (uint8_t)((value >> 8) & 0xFFU);
}

size_t kdp_uplink_message_length(uint8_t opcode) {
    switch (opcode) {
    case (uint8_t)KDP_UPLINK_OP_ENC_STATE:
    case (uint8_t)KDP_UPLINK_OP_BTN_EVENT:
        return KDP_UPLINK_MAX_MESSAGE_BYTES;
    case (uint8_t)KDP_UPLINK_OP_RESYNC_REQUEST:
        return KDP_UPLINK_RESYNC_LEN;
    default:
        return 0U;
    }
}

/*
 * One decoded event, applied to the same input state the physical thumb-ring
 * drives. The kin_input state is the single authority for what the panel
 * shows; the INPUT_STATE echo then reports it back, so remote and local input
 * cannot diverge.
 */
static void uplink_consumer(kdp_uplink_event_t event, const void *payload, void *context) {
    (void)context;

    switch (event) {
    case KDP_UPLINK_EVENT_ENC_STATE: {
        const kdp_uplink_enc_state_t *enc = (const kdp_uplink_enc_state_t *)payload;

        /* The descriptor says how many encoders exist; ignore the rest. */
        if (enc != NULL && enc->enc < KDP_UPLINK_DESC_ENCODERS) {
            kin_input_set_encoder_position((int32_t)enc->position);
        }
        break;
    }

    case KDP_UPLINK_EVENT_BTN_EVENT: {
        const kdp_uplink_btn_event_t *btn = (const kdp_uplink_btn_event_t *)payload;

        if (btn != NULL && btn->btn < KDP_UPLINK_DESC_BUTTONS) {
            switch (btn->state) {
            case KDP_BTN_STATE_DOWN:
                kin_input_set_pressed(true);
                break;
            case KDP_BTN_STATE_UP:
                kin_input_set_pressed(false);
                break;
            case KDP_BTN_STATE_CLICK:
                /* A click is a press and release: the rising edge latches
                 * exactly one press event, pressed ends up released. */
                kin_input_set_pressed(true);
                kin_input_set_pressed(false);
                break;
            default:
                /* Unknown state: apply nothing, echo nothing. */
                return;
            }
            g_uplink.last_btn_seq = btn->seq;
        }
        break;
    }

    case KDP_UPLINK_EVENT_RESYNC_REQUEST:
        /* The recovery loop closes: the next completed frame answers with
         * CHECKPOINT|RESYNC (KDP_V2.md §3.6). */
        kdp_stream_request_resync();
        break;
    }
}

unsigned int kdp_uplink_apply(const uint8_t *data, size_t length) {
    if (data == NULL || length == 0U || length > KDP_UPLINK_MAX_MESSAGE_BYTES) {
        return 0U;
    }
    return kdp_uplink_decode(data, length, uplink_consumer, NULL);
}

void kdp_uplink_on_connect(void) {
    g_uplink.last_btn_seq = 0U;
    /* Every connect needs one INPUT_DESC. The epoch counter - rather than a
     * boolean set/clear pair - makes the ble-task writer and the display-task
     * reader race-free: a connect landing while the frame encoder is emitting
     * simply bumps the epoch, and the next frame sees it. */
    g_uplink.desc_epoch++;
}

bool kdp_uplink_should_emit_desc(void) {
    if (g_uplink.desc_seen == g_uplink.desc_epoch) {
        return false;
    }
    g_uplink.desc_seen = g_uplink.desc_epoch;
    return true;
}

size_t kdp_uplink_write_desc(uint8_t *out, size_t capacity) {
    if (out == NULL || capacity < 5U) {
        return 0U;
    }
    out[0] = KDP_UPLINK_DESC_ENCODERS;
    out[1] = KDP_UPLINK_DESC_BUTTONS;
    out[2] = KDP_UPLINK_DESC_FLAGS;
    write_u16(&out[3], KDP_UPLINK_DESC_ENCODER_RESOLUTION);
    return 5U;
}

size_t kdp_uplink_write_state(uint8_t *out, size_t capacity) {
    if (out == NULL || capacity < 5U) {
        return 0U;
    }
    out[0] = 0U; /* the single encoder */
    /* The wire carries i16 positions; the device's free-running detents are
     * i32 but the uplink itself only ever sets them from i16 values. */
    write_u16(&out[1], (uint16_t)(int16_t)kin_input_encoder_position());
    out[3] = (uint8_t)(kin_input_pressed() ? 0x01U : 0x00U);
    out[4] = g_uplink.last_btn_seq;
    return 5U;
}
