/* SPDX-License-Identifier: BSD-3-Clause */
#include "kin_input.h"

#include <string.h>

static struct {
    int32_t encoder_position;
    uint16_t selection;
    uint16_t item_count;
    bool pressed;
    bool press_latched;
    uint32_t accepted;
    uint32_t rejected;
    uint8_t last_seq;
    bool have_seq;
} g_input;

static uint16_t read_u16(const uint8_t *data) {
    return (uint16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
}

static int16_t read_i16(const uint8_t *data) {
    return (int16_t)read_u16(data);
}

static int32_t read_i32(const uint8_t *data) {
    return (int32_t)((uint32_t)data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) |
                     ((uint32_t)data[3] << 24));
}

static void write_u16(uint8_t *out, uint16_t value) {
    out[0] = (uint8_t)(value & 0xFFU);
    out[1] = (uint8_t)((value >> 8) & 0xFFU);
}

static void write_i32(uint8_t *out, int32_t value) {
    const uint32_t raw = (uint32_t)value;
    out[0] = (uint8_t)(raw & 0xFFU);
    out[1] = (uint8_t)((raw >> 8) & 0xFFU);
    out[2] = (uint8_t)((raw >> 16) & 0xFFU);
    out[3] = (uint8_t)((raw >> 24) & 0xFFU);
}

/*
 * True if `seq` is newer than the last one applied, as a wrapping comparison.
 *
 * Casting the difference to int8_t is what makes 0 newer than 255 rather than
 * 255 steps older, so the counter can wrap forever without a special case.
 */
static bool sequence_is_newer(uint8_t seq) {
    if (!g_input.have_seq) {
        return true;
    }
    return (int8_t)(seq - g_input.last_seq) > 0;
}

/*
 * Wrap rather than clamp. A ring has no ends: turning past the last item should
 * land on the first, which is also what the cover-flow client does, so the two
 * agree without either having to know the other's rule.
 */
static uint16_t wrap_selection(int32_t value, uint16_t count) {
    int32_t span = (int32_t)count;
    int32_t wrapped;

    if (span <= 0) {
        return 0U;
    }
    wrapped = value % span;
    if (wrapped < 0) {
        wrapped += span;
    }
    return (uint16_t)wrapped;
}

void kin_input_init(void) {
    memset(&g_input, 0, sizeof(g_input));
    g_input.item_count = KIN_INPUT_DEFAULT_ITEM_COUNT;
}

bool kin_input_handle_message(const uint8_t *data, size_t length) {
    if (data == NULL || length < 1U) {
        g_input.rejected++;
        return false;
    }

    switch (data[0]) {
    case KIN_INPUT_ENCODER_DELTA: {
        if (length < 3U) {
            break;
        }
        const int16_t delta = read_i16(&data[1]);
        g_input.encoder_position += (int32_t)delta;
        g_input.selection =
            wrap_selection((int32_t)g_input.selection + (int32_t)delta, g_input.item_count);
        g_input.accepted++;
        return true;
    }

    case KIN_INPUT_ENCODER_PRESS: {
        if (length < 2U) {
            break;
        }
        const bool pressed = (data[1] != 0U);
        /* Latch the rising edge only; see kin_input_take_press_event(). */
        if (pressed && !g_input.pressed) {
            g_input.press_latched = true;
        }
        g_input.pressed = pressed;
        g_input.accepted++;
        return true;
    }

    case KIN_INPUT_SELECT_INDEX: {
        if (length < 3U) {
            break;
        }
        g_input.selection = wrap_selection((int32_t)read_u16(&data[1]), g_input.item_count);
        g_input.accepted++;
        return true;
    }

    case KIN_INPUT_SET_ITEM_COUNT: {
        if (length < 3U) {
            break;
        }
        uint16_t count = read_u16(&data[1]);
        if (count == 0U || count > KIN_INPUT_MAX_ITEM_COUNT) {
            break;
        }
        g_input.item_count = count;
        /* The list may have shrunk under the current selection. */
        g_input.selection = wrap_selection((int32_t)g_input.selection, count);
        g_input.accepted++;
        return true;
    }

    case KIN_INPUT_STATE: {
        if (length < KIN_INPUT_STATE_BYTES) {
            break;
        }

        const uint8_t seq = data[1];
        if (!sequence_is_newer(seq)) {
            /*
             * Superseded or duplicated. Counted as accepted on purpose: it is
             * the protocol working, not a fault, and folding it into `rejected`
             * would leave that counter useless for spotting real corruption.
             */
            g_input.accepted++;
            return true;
        }

        const uint16_t count = read_u16(&data[6]);
        if (count == 0U || count > KIN_INPUT_MAX_ITEM_COUNT) {
            break;
        }

        const int32_t position = read_i32(&data[2]);
        const bool pressed = (data[8] & 0x01U) != 0U;

        g_input.last_seq = seq;
        g_input.have_seq = true;
        g_input.item_count = count;
        g_input.encoder_position = position;
        /*
         * Derived, never accumulated. This is the whole point of the message:
         * position is the single authority, so a lost or duplicated write
         * cannot leave the selection somewhere the position disagrees with.
         */
        g_input.selection = wrap_selection(position, count);
        if (pressed && !g_input.pressed) {
            g_input.press_latched = true;
        }
        g_input.pressed = pressed;
        g_input.accepted++;
        return true;
    }

    default:
        break;
    }

    g_input.rejected++;
    return false;
}

void kin_input_reset_link(void) {
    g_input.have_seq = false;
    g_input.last_seq = 0U;
}

size_t kin_input_write_report(uint8_t *out, size_t capacity) {
    if (out == NULL || capacity < KIN_INPUT_REPORT_BYTES) {
        return 0U;
    }
    out[0] = g_input.last_seq;
    write_i32(&out[1], g_input.encoder_position);
    write_u16(&out[5], g_input.selection);
    out[7] = (uint8_t)(g_input.pressed ? 0x01U : 0x00U);
    return KIN_INPUT_REPORT_BYTES;
}

uint16_t kin_input_selection(void) {
    return g_input.selection;
}

uint16_t kin_input_item_count(void) {
    return (g_input.item_count == 0U) ? 1U : g_input.item_count;
}

int32_t kin_input_encoder_position(void) {
    return g_input.encoder_position;
}

bool kin_input_pressed(void) {
    return g_input.pressed;
}

void kin_input_set_encoder_position(int32_t position) {
    /*
     * Position is the single authority, exactly as in the 0x05 STATE message:
     * selection is derived, never accumulated, so applying the same position
     * twice changes nothing and a lost uplink write is corrected by the next.
     */
    g_input.encoder_position = position;
    g_input.selection = wrap_selection(position, g_input.item_count);
}

void kin_input_set_pressed(bool pressed) {
    /* Latch the rising edge only; see kin_input_take_press_event(). */
    if (pressed && !g_input.pressed) {
        g_input.press_latched = true;
    }
    g_input.pressed = pressed;
}

void kin_input_set_item_count(uint16_t count) {
    /*
     * Same validation and re-wrap semantics as the KIN_INPUT_SET_ITEM_COUNT
     * wire message: the device owns the count because the KDP v2 uplink has
     * no count field (docs/KDP_V2.md §3.4). Without a real count the uplink
     * path wraps against the init default of 1 and selection is stuck at 0.
     */
    if (count == 0U || count > KIN_INPUT_MAX_ITEM_COUNT) {
        return;
    }
    g_input.item_count = count;
    /* The list may have shrunk under the current selection. */
    g_input.selection = wrap_selection((int32_t)g_input.selection, count);
}

bool kin_input_take_press_event(void) {
    const bool latched = g_input.press_latched;
    g_input.press_latched = false;
    return latched;
}

uint32_t kin_input_messages_accepted(void) {
    return g_input.accepted;
}

uint32_t kin_input_messages_rejected(void) {
    return g_input.rejected;
}
