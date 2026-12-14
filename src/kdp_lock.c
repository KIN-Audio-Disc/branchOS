/* SPDX-License-Identifier: BSD-3-Clause */
#include "kdp_lock.h"

#if defined(KDP_LOCK_PTHREAD)

/* Host-test implementation: a real mutex so the threaded race test in
 * tests/test_kdp_race.c serialises the producer and consumer exactly like the
 * firmware critical section does. */
void kdp_lock_init(kdp_lock_t *lock) {
    if (lock != NULL) {
        (void)pthread_mutex_init(&lock->mutex, NULL);
    }
}

void kdp_lock_acquire(kdp_lock_t *lock) {
    if (lock != NULL) {
        (void)pthread_mutex_lock(&lock->mutex);
    }
}

void kdp_lock_release(kdp_lock_t *lock) {
    if (lock != NULL) {
        (void)pthread_mutex_unlock(&lock->mutex);
    }
}

#else /* Bare-metal firmware target */

/*
 * The PRIMASK critical section the former bare-miniBLE image used
 * (ports/miniBLE/kdp_lock_baremetal.c, kept only as a historical reference).
 * This is the ONE firmware owner of kdp_lock_* in the scheduled image. RX IRQs
 * only setting pending flags, so a nesting depth guarded by PRIMASK is
 * sufficient: the first acquire disables IRQ and the last release restores
 * it. Every guarded section in kdp_stream.c is a handful of field updates
 * plus at most one MTU-sized memcpy, so the window is microseconds. No
 * scheduler call and no allocator is involved.
 */
#include <stdint.h>

#include "am_mcu_apollo.h"

static volatile uint32_t s_kdp_irq_depth;

void kdp_lock_init(kdp_lock_t *lock) {
    (void)lock;
    s_kdp_irq_depth = 0U;
}

void kdp_lock_acquire(kdp_lock_t *lock) {
    (void)lock;
    if (s_kdp_irq_depth == 0U) {
        __disable_irq();
    }
    if (s_kdp_irq_depth < UINT32_MAX) {
        ++s_kdp_irq_depth;
    }
}

void kdp_lock_release(kdp_lock_t *lock) {
    (void)lock;
    if (s_kdp_irq_depth != 0U) {
        --s_kdp_irq_depth;
    }
    if (s_kdp_irq_depth == 0U) {
        __enable_irq();
    }
}

#endif
