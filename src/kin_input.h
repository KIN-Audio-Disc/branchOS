/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN control input: phone -> device.
 *
 * The counterpart to KDP. KDP carries drawing commands out to a client; this
 * carries interaction back, so the loop closes: turn the ring on the phone, the
 * device advances its selection, the next KDP frame shows it. Until the real
 * machined encoder exists, the phone *is* the encoder.
 *
 * Messages arrive on the existing encrypted command characteristic, so this
 * inherits its pairing and encryption requirements rather than opening a second
 * unauthenticated surface.
 *
 * Wire format: one opcode byte, then a fixed payload. Little-endian, matching
 * KDP. Deliberately tiny - it rides in a 20-byte fixed-length characteristic
 * and every message must fit in one write with no fragmentation.
 *
 *   0x01 ENCODER_DELTA   i16 detents   relative, signed, may be several per write
 *   0x02 ENCODER_PRESS   u8  pressed   1 = down, 0 = up
 *   0x03 SELECT_INDEX    u16 index     absolute, clamped to the item count
 *   0x04 SET_ITEM_COUNT  u16 count     how many items the client is showing
 *
 * A malformed or unknown message is ignored rather than reset - a client from a
 * future version must not be able to wedge the device by sending an opcode this
 * build has never heard of.
 */
#ifndef AP510_KIN_INPUT_H
#define AP510_KIN_INPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    KIN_INPUT_ENCODER_DELTA = 0x01,
    KIN_INPUT_ENCODER_PRESS = 0x02,
    KIN_INPUT_SELECT_INDEX = 0x03,
    KIN_INPUT_SET_ITEM_COUNT = 0x04,
} kin_input_opcode_t;

/* Items the client says it has. Selection wraps within this. */
#define KIN_INPUT_DEFAULT_ITEM_COUNT 1U
#define KIN_INPUT_MAX_ITEM_COUNT 4096U

void kin_input_init(void);

/*
 * Feed one control message. `length` is the number of meaningful bytes; the
 * characteristic is fixed-length so trailing padding is expected and ignored.
 * Returns true if the message was understood and applied.
 */
bool kin_input_handle_message(const uint8_t *data, size_t length);

/* Currently selected item, always < kin_input_item_count(). */
uint16_t kin_input_selection(void);

/* Item count most recently reported by the client, never 0. */
uint16_t kin_input_item_count(void);

/*
 * Accumulated encoder position in detents, signed and free-running.
 *
 * Kept separate from the selection because a UI wants both: the selection for
 * "which item", and the raw position for the ring angle, which should keep
 * turning smoothly past a wrap rather than snapping back.
 */
int32_t kin_input_encoder_position(void);

/* True while the client reports the ring pressed. */
bool kin_input_pressed(void);

/*
 * Rising-edge press latch, cleared by reading.
 *
 * The renderer runs at 30 fps and a press can arrive and release between two
 * frames; a level-only API would drop it. This makes a short press impossible
 * to miss.
 */
bool kin_input_take_press_event(void);

/* Messages accepted and rejected, for status reporting and HIL assertions. */
uint32_t kin_input_messages_accepted(void);
uint32_t kin_input_messages_rejected(void);

#endif
