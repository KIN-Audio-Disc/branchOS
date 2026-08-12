/* SPDX-License-Identifier: BSD-3-Clause */
#include "kdp_uplink.h"

/*
 * Pure decoder: walk the write buffer, op by op, handing each well-formed
 * message to the caller's callback. Stateless - the consumer (Wave B input
 * pipeline) owns encoder positions, button state and seq tracking, which keeps
 * this file free of any dependency on the firmware input task.
 *
 * Multi-byte fields are read byte-wise (little-endian), matching the downlink
 * encoder and the rest of the wire format.
 */

unsigned int kdp_uplink_decode(const uint8_t *data, size_t length,
                               kdp_uplink_callback_t callback, void *context) {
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
            event.position =
                (int16_t)(uint16_t)((uint16_t)data[cursor + 1U] | ((uint16_t)data[cursor + 2U] << 8));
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
