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
} g_input;

static uint16_t read_u16(const uint8_t *data) {
    return (uint16_t)((uint16_t)data[0] | ((uint16_t)data[1] << 8));
}

static int16_t read_i16(const uint8_t *data) {
    return (int16_t)read_u16(data);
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
        g_input.selection = wrap_selection((int32_t)g_input.selection + (int32_t)delta,
                                           g_input.item_count);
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

    default:
        break;
    }

    g_input.rejected++;
    return false;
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
