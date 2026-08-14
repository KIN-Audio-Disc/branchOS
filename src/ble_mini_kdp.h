/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * miniBLE KDP drain (P1, BLE_MIGRATION.md §3 P1.5).
 *
 * ble_task calls ble_mini_kdp_drain() every iteration (via
 * ble_mini_host_poll()). Each pass pulls up to BLE_MINI_KDP_MAX_CHUNKS_PER_PASS
 * chunks out of kdp_stream and notifies them on the KDP chunk characteristic,
 * removing the Cordio-era one-chunk-per-notify-timer ceiling: a checkpoint
 * frame drains in a handful of passes instead of stalling the live stream.
 *
 * Back-pressure: when the radio refuses a chunk (mini_ble_notify returns an
 * error) the pass stops immediately and the frame stays in the stream for the
 * next pass - a chunk is never silently dropped.
 */
#ifndef AP510_BLE_MINI_KDP_H
#define AP510_BLE_MINI_KDP_H

#include <stdint.h>

/* Chunks drained per pass. Bounds the loop so the drain never starves
 * mini_ble_poll() / the HCI event path in the same ble_task iteration. */
#define BLE_MINI_KDP_MAX_CHUNKS_PER_PASS 4U

/* Returned when the radio refused a chunk mid-pass (back-pressure). */
#define BLE_MINI_KDP_DRAIN_BACKPRESSURE (-1)

/*
 * Drain up to BLE_MINI_KDP_MAX_CHUNKS_PER_PASS chunks from kdp_stream to the
 * given KDP chunk characteristic.
 *
 * Returns the number of chunks notified this pass (0 when there is nothing to
 * send - no connection, no subscriber, or the stream is empty), or
 * BLE_MINI_KDP_DRAIN_BACKPRESSURE when the radio rejected a chunk; the rest
 * of the frame is left in the stream for the next pass.
 */
int ble_mini_kdp_drain(uint16_t kdp_chunk_handle);

#endif /* AP510_BLE_MINI_KDP_H */
