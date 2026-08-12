/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN Sync — live BLE mirror source (KDP v2).
 *
 * Owns the connection to tools/kdp_ble_bridge.py: spawns the bridge (which
 * does the macOS BLE work), connects to its Unix socket, and feeds KDP v2
 * chunks into a kdp_v2_client_t. A background thread reads the socket; the
 * main (raylib) thread drains the queue every frame so rendering stays on
 * the UI thread.
 *
 * Wire protocol (from the bridge):
 *   byte 0 = 'K' -> KDP v2 transport chunk (6-byte header + payload)
 *   byte 0 = 'D' -> diagnostics UTF-8 line ("STATE ...")
 *
 * NOTE: tools/kdp_ble_bridge.py is owned by the tools lane and still emits
 * v1-framed chunks (4-byte header); until it is updated for the v2 6-byte
 * header the live path will reject its chunks (BAD_INPUT) and the Mirror
 * tab's "Live BLE" source shows only diagnostics. Fixture replay is the
 * supported v2 path. Uplink (encoder/button/resync) is encoded by
 * kdp_v2_client_t and displayed by the tab; the bridge does not yet carry
 * writes back to the device.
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

#define KIN_LIVE_MAX_CHUNK 512  /* 6-byte header + 244-byte payload + slack */
#define KIN_LIVE_QUEUE_DEPTH 64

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
} kin_live_t;

/* Start the bridge subprocess and connect to its socket. Returns 0 on
 * success (the bridge may still be scanning; check connected/state). */
int kin_live_start(kin_live_t *live, const char *socket_path,
                   const char *bridge_script);

/* Stop the bridge and close the socket. Safe to call from the UI thread. */
void kin_live_stop(kin_live_t *live);

/* Drain available chunks into client; return the number fed. Call once per
 * frame from the UI thread. Also refreshes live->diagnostics. */
int kin_live_poll(kin_live_t *live, kdp_v2_client_t *client);

/* True when the bridge reports a connected BLE link. */
bool kin_live_is_connected(const kin_live_t *live);

#ifdef __cplusplus
}
#endif

#endif /* KIN_LIVE_H */
