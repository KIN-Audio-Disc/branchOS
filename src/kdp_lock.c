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

#else /* FreeRTOS target */

/*
 * FreeRTOS critical section. taskENTER_CRITICAL() masks interrupts at BASEPRI,
 * nests, and is safe from both task and interrupt context; every guarded
 * section in kdp_stream.c is a handful of field updates plus at most one
 * MTU-sized memcpy, so the disable window is microseconds.
 */
#include "FreeRTOS.h"
#include "task.h"

void kdp_lock_init(kdp_lock_t *lock) {
    (void)lock;
}

void kdp_lock_acquire(kdp_lock_t *lock) {
    (void)lock;
    taskENTER_CRITICAL();
}

void kdp_lock_release(kdp_lock_t *lock) {
    (void)lock;
    taskEXIT_CRITICAL();
}

#endif
