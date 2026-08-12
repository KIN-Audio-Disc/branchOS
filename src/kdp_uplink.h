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

#endif
