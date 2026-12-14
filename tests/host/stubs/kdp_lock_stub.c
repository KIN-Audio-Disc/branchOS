/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * No-op KDP stream lock for the single-threaded miniBLE host suite.
 *
 * Mirrors the exact symbol set of src/kdp_lock.c (kdp_lock_init,
 * kdp_lock_acquire, kdp_lock_release) so kdp_stream.c links without a device
 * critical section or pthreads. The test never interleaves the display-task
 * producer (begin/end_frame) with the ble-task consumer (next_chunk), so
 * the critical section has nothing to protect here.
 */
#include "kdp_lock_stub.h"

void kdp_lock_init(kdp_lock_t *lock) {
    (void)lock;
}

void kdp_lock_acquire(kdp_lock_t *lock) {
    (void)lock;
}

void kdp_lock_release(kdp_lock_t *lock) {
    (void)lock;
}
