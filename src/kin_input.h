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
 *   0x05 STATE           see below     the client's whole input state, absolute
 *
 * A malformed or unknown message is ignored rather than reset - a client from a
 * future version must not be able to wedge the device by sending an opcode this
 * build has never heard of.
 *
 *
 * Why 0x05 exists, and why clients should send only that
 * -----------------------------------------------------
 *
 * 0x01-0x04 are relative or partial, and that cannot be made reliable. A write
 * that is dropped, refused, or reordered silently removes detents that no later
 * message can restore, so the phone and the device disagree permanently with
 * nothing to detect it. Worse, the two ends wrapped independently - the client
 * against its track count, the device against whatever SET_ITEM_COUNT last
 * arrived - so a single lost count message desynchronised every subsequent
 * wrap. Both defects present as "the ring loses steps".
 *
 * 0x05 carries absolute state instead:
 *
 *   0x05 STATE
 *     u8  seq          per-connection, newest-wins
 *     i32 position     free-running detents, absolute
 *     u16 item_count   authoritative
 *     u8  buttons      bit0 = pressed
 *
 * The properties that matter, none of which 0x01-0x04 can offer:
 *
 *   - Idempotent. Applying a message twice equals applying it once, so a
 *     retransmit costs nothing and needs no de-duplication.
 *   - Self-healing. A lost write loses nothing, because the next one carries
 *     the whole truth rather than a difference against a state the sender can
 *     no longer be sure of.
 *   - Coalescable. Superseding an unsent update is just overwriting it, so a
 *     fast spin sends one small message rather than a queue the device drains
 *     long after the finger stopped. That queue was the visible rubber-banding.
 *   - Single authority for the wrap. Selection is *derived* from position here
 *     and never accumulated, so the two ends cannot drift apart.
 *
 * `seq` is scoped to a connection and compared as a wrapping signed difference,
 * so a stale write that arrives late is discarded rather than rewinding the
 * position. Call kin_input_reset_link() on connect to start that scope.
 *
 * The device echoes what it applied - see kin_input_write_report() - so a client
 * can confirm convergence and resend if it ever diverges. Because the state is
 * absolute, that resend is always safe.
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
    KIN_INPUT_STATE = 0x05,
} kin_input_opcode_t;

/* Wire size of a 0x05 STATE message, and of the report echoed back. */
#define KIN_INPUT_STATE_BYTES 9U
#define KIN_INPUT_REPORT_BYTES 8U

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

/*
 * Begin a new sequence scope. Call on connect.
 *
 * `seq` only orders messages within one connection. Without this, a client that
 * reconnects and restarts its counter at 0 would have every message discarded
 * as stale until it climbed back past the previous connection's last value.
 */
void kin_input_reset_link(void);

/*
 * Serialise what the device actually applied, for the client to check against.
 *
 *   u8  seq        last accepted sequence number
 *   i32 position   applied encoder position
 *   u16 selection  derived selection
 *   u8  flags      bit0 = pressed
 *
 * Returns bytes written, or 0 if `capacity` is short of KIN_INPUT_REPORT_BYTES.
 */
size_t kin_input_write_report(uint8_t *out, size_t capacity);

/*
 * Device-side input authority: the KDP v2 uplink (remote mirror controls) and
 * the physical thumb-ring both land here, so the panel and the mirror cannot
 * disagree about what was pressed (docs/KDP_V2.md §3.5).
 *
 * These write the same state kin_input_handle_message() writes, without
 * sequence gating or message framing: an absolute encoder position IS the
 * state (selection derives from it, so the wrap has a single authority), and a
 * press produces the same rising-edge latch the ring's switch would. They are
 * not counted in messages_accepted/rejected - they are device-side state
 * updates, not parsed control messages.
 */
void kin_input_set_encoder_position(int32_t position);
void kin_input_set_pressed(bool pressed);

/*
 * Device-side authority for the item count.
 *
 * The KDP v2 uplink carries only [enc][i16 position] — there is no count on
 * the wire (docs/KDP_V2.md §3.4, frozen) — so the DEVICE owns how many items
 * its list shows. The demo scene and the music-player UI call this whenever
 * the list changes (track_list_count(), or a fixed demo count when no list
 * exists), so selection keeps wrapping against the list that is actually on
 * the panel. Without this, the uplink path leaves item_count at the init
 * default of 1 and `wrap_selection(pos, 1)` is 0 for every position — the
 * "encoder stops at 0" bug.
 *
 * Mirrors the KIN_INPUT_SET_ITEM_COUNT message semantics (0 is rejected, the
 * selection re-wraps if the list shrank under it) but is not itself a wire
 * message.
 */
void kin_input_set_item_count(uint16_t count);

#endif
