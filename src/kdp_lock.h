/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP stream lock.
 *
 * The KDP mirror is fed by two tasks on the firmware: display_task encodes
 * frames (kdp_stream_begin_frame / kdp_stream_end_frame) while ble_task drains
 * them (kdp_stream_next_chunk, from the GATT notify path).  Every shared-state
 * transition in kdp_stream.c is serialised through this lock; without it the
 * transport's frame/offset/chunk_index/active/frame_seq fields and the arena
 * in_flight flags can be torn across the two tasks (a chunk header built from
 * two frames, or a chunk read from an arena the producer just re-encoded).
 *
 * Two implementations, selected at compile time:
 *
 *   * Default (firmware, step 7): a bare-metal PRIMASK critical section with
 *     a nesting depth, the exact mechanism already proven in the BLE
 *     compatibility image (ports/miniBLE/kdp_lock_baremetal.c). The guarded
 *     operations are tiny - a few pointer/field updates and at most one
 *     MTU-sized memcpy - so masking interrupts for a few microseconds is
 *     cheaper than a mutex and stays safe even if a notify ever runs from
 *     interrupt context. The depth nests; no code here is called while the
 *     lock is held.
 *
 *   * KDP_LOCK_PTHREAD (host tests): a pthread mutex, so the threaded race
 *     test (tests/test_kdp_race.c) exercises the same stream API under a real
 *     lock and would fail without the stream-level serialisation.
 */
#ifndef AP510_KDP_LOCK_H
#define AP510_KDP_LOCK_H

#include <stdbool.h>

#if defined(KDP_LOCK_PTHREAD)

#include <pthread.h>

typedef struct {
    pthread_mutex_t mutex;
} kdp_lock_t;

#else

/*
 * The firmware implementation keeps no per-lock state (the depth is a file
 * static); the non-empty member keeps the type usable (arrays, pointers,
 * sizeof) under -Wpedantic.
 */
typedef struct {
    char _reserved;
} kdp_lock_t;

#endif

/* Initialise the lock. Called from kdp_stream_init(). */
void kdp_lock_init(kdp_lock_t *lock);

/* Acquire / release. Never held across a frame encode or a BLE stack call. */
void kdp_lock_acquire(kdp_lock_t *lock);
void kdp_lock_release(kdp_lock_t *lock);

#endif
