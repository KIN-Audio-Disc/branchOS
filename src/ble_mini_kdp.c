/* SPDX-License-Identifier: BSD-3-Clause */
#include "ble_mini_kdp.h"

#include "kdp_stream.h"
#include "miniBLE.h"

int ble_mini_kdp_drain(uint16_t kdp_chunk_handle) {
    /* Nothing to send to: keep the stream untouched so a frame is never
     * consumed (and lost) while no peer could have received it. */
    if (!mini_ble_connected())
        return 0;
    if (!mini_ble_notify_enabled(kdp_chunk_handle))
        return 0;

    /* Largest chunk the transport can emit is the ATT MTU minus the 3-byte
     * notification header (≤ 244 at the 247-byte cap). */
    uint8_t chunk[MINI_BLE_MTU_MAX];
    size_t length = 0U;
    int drained = 0;

    for (unsigned int i = 0U; i < BLE_MINI_KDP_MAX_CHUNKS_PER_PASS; i++) {
        if (!kdp_stream_next_chunk(chunk, sizeof(chunk), &length))
            break;
        if (mini_ble_notify(kdp_chunk_handle, chunk, (uint16_t)length) != MINI_BLE_OK) {
            /* Back-pressure: the radio could not take the chunk. The frame is
             * still in the stream (the failed chunk was already consumed, but
             * the remainder - and the dropped-chunk recovery contract - stay
             * intact for the next pass). Never silently drop. */
            return BLE_MINI_KDP_DRAIN_BACKPRESSURE;
        }
        drained++;
    }
    return drained;
}
