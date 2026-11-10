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

static void fill_state(uint8_t *out, uint8_t seq, int32_t position, uint16_t count, bool pressed) {
    const uint32_t raw = (uint32_t)position;
    out[0] = KIN_INPUT_STATE;
    out[1] = seq;
    out[2] = (uint8_t)(raw & 0xFFU);
    out[3] = (uint8_t)((raw >> 8) & 0xFFU);
    out[4] = (uint8_t)((raw >> 16) & 0xFFU);
    out[5] = (uint8_t)((raw >> 24) & 0xFFU);
    out[6] = (uint8_t)(count & 0xFFU);
    out[7] = (uint8_t)((count >> 8) & 0xFFU);
    out[8] = pressed ? 1U : 0U;
}

/* Absolute state is the whole point: applying it twice must change nothing. */
static void test_state_is_idempotent(void) {
    uint8_t message[KIN_INPUT_STATE_BYTES];

    kin_input_init();
    kin_input_reset_link();

    fill_state(message, 1U, 7, 5U, false);
    assert(kin_input_handle_message(message, sizeof message));
    assert(kin_input_encoder_position() == 7);
    assert(kin_input_selection() == 7U % 5U);

    /* Same sequence number again - a retransmit, not a second turn. */
    assert(kin_input_handle_message(message, sizeof message));
    assert(kin_input_encoder_position() == 7);
    assert(kin_input_selection() == 7U % 5U);
}

/* A stale write arriving late must not rewind the position. */
static void test_state_discards_superseded_sequences(void) {
    uint8_t newer[KIN_INPUT_STATE_BYTES];
    uint8_t older[KIN_INPUT_STATE_BYTES];

    kin_input_init();
    kin_input_reset_link();

    fill_state(newer, 10U, 100, 8U, false);
    fill_state(older, 9U, -50, 8U, false);

    assert(kin_input_handle_message(newer, sizeof newer));
    assert(kin_input_encoder_position() == 100);

    assert(kin_input_handle_message(older, sizeof older));
    assert(kin_input_encoder_position() == 100);
}

/* The counter wraps at 256 and must keep ordering across the seam. */
static void test_state_sequence_wraps(void) {
    uint8_t message[KIN_INPUT_STATE_BYTES];

    kin_input_init();
    kin_input_reset_link();

    fill_state(message, 255U, 11, 4U, false);
    assert(kin_input_handle_message(message, sizeof message));
    assert(kin_input_encoder_position() == 11);

    /* 0 is one past 255, not 255 behind it. */
    fill_state(message, 0U, 22, 4U, false);
    assert(kin_input_handle_message(message, sizeof message));
    assert(kin_input_encoder_position() == 22);
}

/*
 * A client that reconnects restarts its counter, so the device must too -
 * otherwise every message is discarded as stale until it climbs past the
 * previous connection's last value.
 */
static void test_reset_link_accepts_a_restarted_sequence(void) {
    uint8_t message[KIN_INPUT_STATE_BYTES];

    kin_input_init();
    kin_input_reset_link();

    fill_state(message, 200U, 5, 4U, false);
    assert(kin_input_handle_message(message, sizeof message));

    kin_input_reset_link();

    fill_state(message, 1U, 9, 4U, false);
    assert(kin_input_handle_message(message, sizeof message));
    assert(kin_input_encoder_position() == 9);
}

/* Selection is derived from position, so negatives wrap like the ring does. */
static void test_state_derives_selection_from_position(void) {
    uint8_t message[KIN_INPUT_STATE_BYTES];

    kin_input_init();
    kin_input_reset_link();

    fill_state(message, 1U, -1, 6U, false);
    assert(kin_input_handle_message(message, sizeof message));
    assert(kin_input_selection() == 5U);

    fill_state(message, 2U, 13, 6U, true);
    assert(kin_input_handle_message(message, sizeof message));
    assert(kin_input_selection() == 1U);
    assert(kin_input_pressed());
    assert(kin_input_take_press_event());
}

/* The echo is the client's only evidence the two ends agree. */
static void test_report_round_trips_applied_state(void) {
    uint8_t message[KIN_INPUT_STATE_BYTES];
    uint8_t report[KIN_INPUT_REPORT_BYTES];

    kin_input_init();
    kin_input_reset_link();

    fill_state(message, 42U, -300, 7U, true);
    assert(kin_input_handle_message(message, sizeof message));

    assert(kin_input_write_report(report, sizeof report) == KIN_INPUT_REPORT_BYTES);
    assert(report[0] == 42U);
    const int32_t position = (int32_t)((uint32_t)report[1] | ((uint32_t)report[2] << 8) |
                                       ((uint32_t)report[3] << 16) | ((uint32_t)report[4] << 24));
    assert(position == -300);
    const uint16_t selection = (uint16_t)((uint16_t)report[5] | ((uint16_t)report[6] << 8));
    assert(selection == kin_input_selection());
    assert(report[7] == 1U);

    /* Too small a buffer reports nothing rather than writing past the end. */
    assert(kin_input_write_report(report, KIN_INPUT_REPORT_BYTES - 1U) == 0U);
}

/*
 * Regression for the "encoder stops at 0" bug on the live mirror.
 *
 * The KDP v2 uplink path (docs/KDP_V2.md §3.4) sets the encoder position with
 * kin_input_set_encoder_position() and carries NO item count on the wire, so
 * the device must publish its list size with kin_input_set_item_count().
 * Without that call the item_count stays at the init default of 1 and
 * wrap_selection(pos, 1) is 0 for every position - a long downward scrub
 * freezes at the first item instead of wrapping through the list.
 */
static void test_uplink_position_wraps_with_device_item_count(void) {
    kin_input_init();

    /* Before the device publishes its list, the uplink path has nothing to
     * wrap against: selection is 0 for every position. */
    kin_input_set_encoder_position(-3);
    assert(kin_input_selection() == 0U);

    /* The device publishes a 9-item list (the demo scene count). */
    kin_input_set_item_count(9U);
    assert(kin_input_item_count() == 9U);

    /* Scrub down: -3 of 9 -> item 6, NOT a stop at 0. */
    kin_input_set_encoder_position(-3);
    assert(kin_input_selection() == 6U);

    /* The list has no ends: past the last item wraps to the first. */
    kin_input_set_encoder_position(9);
    assert(kin_input_selection() == 0U);
    kin_input_set_encoder_position(-9);
    assert(kin_input_selection() == 0U);

    /* Negative scrubs far past the start wrap to count-1, not 0. */
    kin_input_set_encoder_position(-1);
    assert(kin_input_selection() == 8U);
    kin_input_set_encoder_position(-25);
    assert(kin_input_selection() == 2U); /* -25 % 9 = 2 */

    /* The raw position stays free-running (the dial keeps turning). */
    assert(kin_input_encoder_position() == -25);
}

/* Item-count authority is device-side; a shrink re-wraps, a bad count is
 * rejected, and a repeat publish is idempotent. */
static void test_set_item_count_is_validated_and_idempotent(void) {
    kin_input_init();
    kin_input_set_item_count(4U);
    kin_input_set_encoder_position(7);
    assert(kin_input_selection() == 3U);

    /* Shrink under the current selection re-wraps. */
    kin_input_set_item_count(2U);
    assert(kin_input_selection() < 2U);

    /* Zero and over-limit are rejected, leaving the count untouched. */
    const uint16_t before = kin_input_item_count();
    kin_input_set_item_count(0U);
    kin_input_set_item_count(KIN_INPUT_MAX_ITEM_COUNT + 1U);
    assert(kin_input_item_count() == before);

    /* Same count again: nothing changes. */
    kin_input_set_encoder_position(-1);
    const uint16_t sel = kin_input_selection();
    kin_input_set_item_count(before);
    assert(kin_input_selection() == sel);
}

int main(void) {
    test_selection_wraps_both_ways();
    test_position_is_free_running();
    test_press_edge_is_latched_until_read();
    test_selection_survives_a_shrinking_list();
    test_malformed_messages_are_rejected_not_fatal();
    test_absolute_select_is_wrapped_too();
    test_trailing_padding_is_ignored();
    test_state_is_idempotent();
    test_state_discards_superseded_sequences();
    test_state_sequence_wraps();
    test_reset_link_accepts_a_restarted_sequence();
    test_state_derives_selection_from_position();
    test_report_round_trips_applied_state();
    test_uplink_position_wraps_with_device_item_count();
    test_set_item_count_is_validated_and_idempotent();
    printf("kin_input: all tests passed\n");
    return 0;
}
