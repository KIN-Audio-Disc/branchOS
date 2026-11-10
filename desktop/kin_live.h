/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN Sync — live BLE mirror source (KDP v2).
 *
 * Owns the connection to tools/kdp_ble_bridge.py: spawns the bridge (which
 * does the macOS BLE work), connects to its Unix socket, and feeds KDP v2
 * chunks into a kdp_v2_client_t. A background thread reads the socket; the
 * main (raylib) thread drains the queue every frame so rendering stays on
 * the UI thread. Uplink (encoder state, button events, resync requests) is
 * flushed back to the bridge over the same socket and written by the bridge
 * to the BLE write characteristic (…1004).
 *
 * Wire protocol, bridge -> app (one message per send()):
 *   byte 0 = 'K' (0x4B)  -> KDP v2 transport chunk: u16 LE length, then that
 *         many bytes: the raw chunk exactly as shipped over BLE (6-byte v2
 *         header + payload). The length prefix exists because the v2 header
 *         does not carry the payload length and the socket is a byte stream,
 *         not a datagram; the chunk bytes themselves are forwarded unchanged
 *         from the notification. This reader parses the 6-byte header
 *         (version=2, frame_seq, chunk_index, chunk_count, flags
 *         FINAL/CHECKPOINT/RESYNC, reserved) and rejects version-mismatch or
 *         structurally invalid chunks cleanly (dropped, never queued); valid
 *         chunks are fed verbatim to kdp_v2_client_feed_chunk(), which
 *         applies the v1 drop-stale rule (a new frame_seq discards any
 *         partial frame in hand).
 *   byte 0 = 'D' (0x44)  -> diagnostics UTF-8 line, newline-terminated
 *         (e.g. "STATE connected mtu=247").
 *
 * Wire protocol, app -> bridge (one message per send()):
 *   byte 0 = 'U' (0x55)  -> uplink packet: u8 length, then that many bytes
 *         of [opcode + payload] exactly as kdp_v2_client_encode_* produced
 *         (RESYNC 1 byte, ENC_STATE 4 bytes, BTN_EVENT 4 bytes; opcodes
 *         KDP_V2_UPLINK_OP_*). The bridge parses the opcode and writes the
 *         packet to the BLE …1004 characteristic — write-without-response
 *         for ENC_STATE/RESYNC, write-with-response for BTN_EVENT.
 *
 * kin_live_poll() drains queued chunks into the client and, while the
 * bridge reports a connected BLE link, flushes the client's pending uplink
 * (encoder state-sync, unacknowledged button events, resync requests) back
 * over the socket.
 *
 * The queue is a fixed ring of chunk buffers; on overflow the oldest is
 * dropped (BLE is high-rate, rendering is 30 fps — dropping is correct).
 */
#ifndef KIN_LIVE_H
#define KIN_LIVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kdp_v2_client.h"

#ifdef __cplusplus
extern "C" {
#endif

#define KIN_LIVE_MAX_CHUNK 512  /* 6-byte header + MTU-bounded payload + slack */
#define KIN_LIVE_QUEUE_DEPTH 64

/* Socket message type bytes (see protocol notes above). */
#define KIN_LIVE_MSG_CHUNK 'K'
#define KIN_LIVE_MSG_DIAG 'D'
#define KIN_LIVE_MSG_UPLINK 'U'

typedef struct kin_live_chunk {
    uint16_t len;
    uint8_t data[KIN_LIVE_MAX_CHUNK];
} kin_live_chunk_t;

typedef struct {
    kin_live_chunk_t ring[KIN_LIVE_QUEUE_DEPTH];
    volatile uint32_t head;  /* next slot to write (socket thread) */
    volatile uint32_t tail;  /* next slot to read (UI thread) */
} kin_live_queue_t;

typedef struct {
    bool running;
    bool connected;
    int sock_fd;
    long pid;               /* bridge subprocess pid, or -1 */
    char socket_path[128];
    char diagnostics[256];  /* latest STATE line */
    kin_live_queue_t queue;
    /* Last encoder state actually written to the wire (uplink state-sync). */
    uint8_t uplink_enc_id;
    int16_t uplink_enc_pos;
} kin_live_t;

/* Start the bridge subprocess and connect to its socket. Returns 0 on
 * success (the bridge may still be scanning; check connected/state). */
int kin_live_start(kin_live_t *live, const char *socket_path,
                   const char *bridge_script);

/* Stop the bridge and close the socket. Safe to call from the UI thread. */
void kin_live_stop(kin_live_t *live);

/* Drain available chunks into client; return the number fed. Call once per
 * frame from the UI thread. Also refreshes live->diagnostics and, while the
 * bridge reports a connected BLE link, flushes the client's pending uplink
 * back to the bridge (encoder state-sync, unacknowledged button events,
 * resync requests) via kin_live_send_uplink. */
int kin_live_poll(kin_live_t *live, kdp_v2_client_t *client);

/* Send one uplink packet (opcode + payload, e.g. from
 * kdp_v2_client_encode_enc_state / encode_btn_event / encode_resync_request)
 * to the bridge, which writes it to the BLE …1004 characteristic. Returns 0
 * on success, -1 when the bridge socket is not open. While the bridge has no
 * device / no uplink characteristic it drops the packet and keeps the mirror
 * downlink-only; this call is then a no-op for the device but still safe. */
int kin_live_send_uplink(kin_live_t *live, const uint8_t *data, size_t len);

/* True when the bridge reports a connected BLE link. */
bool kin_live_is_connected(const kin_live_t *live);

#ifdef __cplusplus
}
#endif

#endif /* KIN_LIVE_H */
