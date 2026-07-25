/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Control-input tests.
 *
 * These cover the rules the client depends on being true: that selection wraps
 * like a ring rather than clamping, that a press between two frames cannot be
 * missed, and that a message from a future client cannot wedge the device.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "kin_input.h"

static void send_delta(int16_t detents) {
    const uint8_t message[3] = {KIN_INPUT_ENCODER_DELTA, (uint8_t)((uint16_t)detents & 0xFFU),
                                (uint8_t)(((uint16_t)detents >> 8) & 0xFFU)};
    assert(kin_input_handle_message(message, sizeof message));
}

static void send_count(uint16_t count) {
    const uint8_t message[3] = {KIN_INPUT_SET_ITEM_COUNT, (uint8_t)(count & 0xFFU),
                                (uint8_t)((count >> 8) & 0xFFU)};
    assert(kin_input_handle_message(message, sizeof message));
}

static void send_press(bool down) {
    const uint8_t message[2] = {KIN_INPUT_ENCODER_PRESS, down ? 1U : 0U};
    assert(kin_input_handle_message(message, sizeof message));
}

/*
 * A ring has no ends. Turning past the last item lands on the first, which is
 * also what the cover-flow client does - so both agree without either having to
 * know the other's rule.
 */
static void test_selection_wraps_both_ways(void) {
    kin_input_init();
    send_count(9U);
    assert(kin_input_item_count() == 9U);
    assert(kin_input_selection() == 0U);

    send_delta(3);
    assert(kin_input_selection() == 3U);

    send_delta(-5); /* 3 - 5 = -2 -> 7, not clamped to 0 */
    assert(kin_input_selection() == 7U);

    send_delta(20); /* 7 + 20 = 27 -> 0 */
    assert(kin_input_selection() == 0U);
}

/*
 * The raw position is deliberately NOT wrapped: the ring indicator should keep
 * turning smoothly through a wrap instead of snapping back to the start.
 */
static void test_position_is_free_running(void) {
    kin_input_init();
    send_count(4U);

    send_delta(3);
    send_delta(-5);
    assert(kin_input_encoder_position() == -2);
    assert(kin_input_selection() == 2U); /* 3 - 5 = -2 -> 2 of 4 */

    send_delta(1000);
    assert(kin_input_encoder_position() == 998);
}

/*
 * The renderer runs at 30 fps; a press can arrive and release between two
 * frames. A level-only API would drop it, so the rising edge is latched until
 * read exactly once.
 */
static void test_press_edge_is_latched_until_read(void) {
    kin_input_init();

    assert(!kin_input_take_press_event());

    send_press(true);
    assert(kin_input_pressed());
    send_press(false); /* released before anyone looked */
    assert(!kin_input_pressed());

    assert(kin_input_take_press_event());  /* the edge survived */
    assert(!kin_input_take_press_event()); /* and is consumed */

    /* Holding must not re-latch on every repeated down report. */
    send_press(true);
    assert(kin_input_take_press_event());
    send_press(true);
    assert(!kin_input_take_press_event());
}

static void test_selection_survives_a_shrinking_list(void) {
    kin_input_init();
    send_count(9U);
    send_delta(8);
    assert(kin_input_selection() == 8U);

    send_count(3U); /* the client swapped to a shorter library */
    assert(kin_input_item_count() == 3U);
    assert(kin_input_selection() < 3U);
}

/*
 * A client from a future version must not be able to wedge the device: unknown
 * opcodes and truncated messages are counted and dropped, never fatal.
 */
static void test_malformed_messages_are_rejected_not_fatal(void) {
    kin_input_init();
    send_count(5U);
    send_delta(2);
    const uint16_t before = kin_input_selection();

    const uint8_t unknown[2] = {0x7E, 0x01};
    assert(!kin_input_handle_message(unknown, sizeof unknown));

    const uint8_t truncated[1] = {KIN_INPUT_ENCODER_DELTA};
    assert(!kin_input_handle_message(truncated, sizeof truncated));

    assert(!kin_input_handle_message(NULL, 4U));

    const uint8_t zero_count[3] = {KIN_INPUT_SET_ITEM_COUNT, 0U, 0U};
    assert(!kin_input_handle_message(zero_count, sizeof zero_count));

    /* State is untouched by every one of them. */
    assert(kin_input_selection() == before);
    assert(kin_input_item_count() == 5U);
    assert(kin_input_messages_rejected() == 4U);
    assert(kin_input_messages_accepted() == 2U);
}

static void test_absolute_select_is_wrapped_too(void) {
    kin_input_init();
    send_count(6U);

    const uint8_t select[3] = {KIN_INPUT_SELECT_INDEX, 4U, 0U};
    assert(kin_input_handle_message(select, sizeof select));
    assert(kin_input_selection() == 4U);

    const uint8_t past_end[3] = {KIN_INPUT_SELECT_INDEX, 100U, 0U};
    assert(kin_input_handle_message(past_end, sizeof past_end));
    assert(kin_input_selection() == 100U % 6U);
}

/* The characteristic is fixed length, so trailing padding is normal. */
static void test_trailing_padding_is_ignored(void) {
    kin_input_init();
    send_count(8U);

    uint8_t padded[20];
    memset(padded, 0xAA, sizeof padded);
    padded[0] = KIN_INPUT_ENCODER_DELTA;
    padded[1] = 2U;
    padded[2] = 0U;
    assert(kin_input_handle_message(padded, sizeof padded));
    assert(kin_input_selection() == 2U);
}

int main(void) {
    test_selection_wraps_both_ways();
    test_position_is_free_running();
    test_press_edge_is_latched_until_read();
    test_selection_survives_a_shrinking_list();
    test_malformed_messages_are_rejected_not_fatal();
    test_absolute_select_is_wrapped_too();
    test_trailing_padding_is_ignored();
    printf("kin_input: all tests passed\n");
    return 0;
}
