/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP v2 uplink: client -> device input decoding.
 *
 * The mirror client sends input back to the device over a dedicated BLE write
 * characteristic (KDP_V2.md §3.4). Two sub-channels, chosen to match BLE
 * semantics:
 *
 *   ENC_STATE      Write Without Response (high-rate, lossy-ok). The thumb-ring
 *                  encoder is a position, not an event: absolute, sent on
 *                  change and periodically. Drop one, the next corrects it.
 *   BTN_EVENT      Write Request (reliable, ATT-level ACK). Discrete presses
 *                  are sequenced events; the device echoes applied seqs back
 *                  (KDP_V2.md §3.5) so the client can detect a lost write.
 *   RESYNC_REQUEST Control write: the client detected a frame gap, a CRC
 *                  mismatch, or an incomplete frame and wants a checkpoint.
 *
 * This module only decodes and hands each message to a caller-supplied
 * callback - it has no dependency on the input task, display_service, or any
 * firmware internals. The input pipeline (Wave B) wires the callback and owns
 * the resulting state (current encoder position per enc, pressed buttons,
 * button seq tracking). On RESYNC_REQUEST the consumer should call
 * kdp_stream_request_resync() so the next frame answers with CHECKPOINT|RESYNC.
 *
 * The opcode values and button states are frozen here to match the desktop
 * client's pinning (desktop/kdp_v2_decoder.h) - the first client of KDP v2.
 * They live in their own characteristic, so the space is independent of the
 * downlink opcode table in kdp_protocol.h.
 */
#ifndef AP510_KDP_UPLINK_H
#define AP510_KDP_UPLINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Uplink opcodes, first byte of every write on the uplink characteristic. */
typedef enum {
    /* control write, no payload: request a CHECKPOINT|RESYNC answer. */
    KDP_UPLINK_OP_RESYNC_REQUEST = 0x00U,
    /* u8 enc, i16 position (absolute, signed) - write-without-response. */
    KDP_UPLINK_OP_ENC_STATE = 0x01U,
    /* u8 btn, u8 state (KDP_BTN_STATE_*), u8 seq (wraps) - write request. */
    KDP_UPLINK_OP_BTN_EVENT = 0x02U
} kdp_uplink_opcode_t;

/* Total message lengths (opcode byte + payload), matching the desktop client. */
#define KDP_UPLINK_RESYNC_LEN 1U
#define KDP_UPLINK_ENC_STATE_LEN 4U
#define KDP_UPLINK_BTN_EVENT_LEN 4U

/* Button states carried by KDP_UPLINK_OP_BTN_EVENT (desktop pinning). */
typedef enum {
    KDP_BTN_STATE_DOWN = 0U,
    KDP_BTN_STATE_UP = 1U,
    KDP_BTN_STATE_CLICK = 2U
} kdp_btn_state_t;

typedef enum {
    KDP_UPLINK_EVENT_ENC_STATE,
    KDP_UPLINK_EVENT_BTN_EVENT,
    KDP_UPLINK_EVENT_RESYNC_REQUEST
} kdp_uplink_event_t;

/* Payload of KDP_UPLINK_EVENT_ENC_STATE. */
typedef struct {
    uint8_t enc;     /* encoder index */
    int16_t position; /* absolute position, signed */
} kdp_uplink_enc_state_t;

/* Payload of KDP_UPLINK_EVENT_BTN_EVENT. */
typedef struct {
    uint8_t btn;   /* button index */
    uint8_t state; /* KDP_BTN_STATE_* */
    uint8_t seq;   /* wraps; the device echoes applied seqs back (KDP_V2.md §3.5) */
} kdp_uplink_btn_event_t;

/*
 * Receives one decoded uplink message. `payload` is a pointer to the
 * per-event struct (or NULL for KDP_UPLINK_EVENT_RESYNC_REQUEST) and is only
 * valid for the duration of the call - enqueue/copy synchronously.
 */
typedef void (*kdp_uplink_callback_t)(kdp_uplink_event_t event, const void *payload,
                                      void *context);

/*
 * Decode a buffer of uplink writes (one message, or a batch) into events.
 *
 * Iterates `data` op by op and invokes `callback` for each well-formed
 * message. Returns the number of events delivered. Decoding stops at the
 * first unknown opcode or truncated message: a malformed write is never
 * partially applied, and `callback == NULL` decodes nothing.
 */
unsigned int kdp_uplink_decode(const uint8_t *data, size_t length,
                               kdp_uplink_callback_t callback, void *context);

/* ── Consumer adapter (device-side input pipeline) ─────────────────────────
 *
 * The freestanding decoder above is wired into the firmware's input pipeline
 * (src/kin_input.c) and the KDP stream (src/kdp_stream.c) by the helpers
 * below. They are the Wave B "input pipeline" the header comment points at:
 * they own the per-connection button seq tracking and the INPUT_DESC /
 * INPUT_STATE downlink payloads (docs/KDP_V2.md §3.4/§3.5), and they are not
 * part of the wire format, so they stay out of the frozen decoder core.
 */

/* A single uplink write carries one message; the largest is 4 bytes. */
#define KDP_UPLINK_MAX_MESSAGE_BYTES 4U

/*
 * INPUT_DESC configuration (KDP_V2.md §3.4). The EVB's controls are virtual
 * today - number and type of inputs is a descriptor, not a firmware constant -
 * so changing these describes a different panel layout without touching the
 * wire format. bit0 of the flags is set for virtual (mirror-provided) inputs.
 */
#define KDP_UPLINK_DESC_ENCODERS 1U
#define KDP_UPLINK_DESC_BUTTONS 1U
#define KDP_UPLINK_DESC_FLAGS 0x01U
#define KDP_UPLINK_DESC_ENCODER_RESOLUTION 16U /* detents per revolution */

/*
 * Wire length of exactly one message for `opcode` (opcode byte included), or
 * 0 when the opcode is unknown. The BLE write callback in this firmware does
 * not carry the received length, so the BLE layer derives it from the first
 * byte via this function before calling kdp_uplink_apply().
 */
size_t kdp_uplink_message_length(uint8_t opcode);

/*
 * Decode one uplink write and apply it to the device's input pipeline.
 *
 * ENC_STATE sets the encoder position, BTN_EVENT DOWN/UP/CLICK produces the
 * same button semantics as the physical thumb-ring, and RESYNC_REQUEST asks
 * the KDP stream for a CHECKPOINT|RESYNC answer. Returns the number of events
 * applied. `length` should be kdp_uplink_message_length() of the first byte;
 * a length larger than one message decodes only what is well-formed.
 */
unsigned int kdp_uplink_apply(const uint8_t *data, size_t length);

/*
 * Reset per-connection uplink state and arm the INPUT_DESC emission. Call on
 * connect (NS_BLE_EVENT_CONNECTED), next to kin_input_reset_link(): button
 * seqs are scoped to a connection, and the client's virtual controls are
 * configured by the descriptor, which must be re-sent for every link.
 */
void kdp_uplink_on_connect(void);

/*
 * True exactly once per connection, from the frame encoder's point of view:
 * the first call after a connect returns true (and marks the descriptor as
 * emitted), later calls return false until the next connect. Race-free across
 * the ble-task writer and the display-task reader via a monotonically
 * increasing epoch, so a connect landing mid-frame cannot be lost.
 */
bool kdp_uplink_should_emit_desc(void);

/*
 * Serialise the INPUT_DESC extension payload (u8 encoders, u8 buttons, u8
 * flags, u16 encoder_resolution). Returns bytes written, or 0 when `capacity`
 * is short of the 5-byte payload.
 */
size_t kdp_uplink_write_desc(uint8_t *out, size_t capacity);

/*
 * Serialise the INPUT_STATE echo payload (u8 enc, i16 position, u8
 * pressed_mask, u8 last_btn_seq) from the device's true input state - the
 * client renders this (its virtual controls match the panel) and it doubles
 * as the button ACK channel (KDP_V2.md §3.5). Returns bytes written, or 0
 * when `capacity` is short of the 5-byte payload.
 */
size_t kdp_uplink_write_state(uint8_t *out, size_t capacity);

#endif
