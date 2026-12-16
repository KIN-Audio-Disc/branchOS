/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Cooperative single-owner mutex for the bare-metal miniBLE image.
 *
 * OpenAMP's rpmsg paths take libmetal mutexes for endpoint-list integrity.
 * This image has one cooperative owner (the main loop) and RX interrupts
 * only set pending flags; there is no second thread to block or to hold a
 * mutex across a context switch. A nesting depth is therefore a real
 * serializer for this owner: acquire/release pair, try_acquire never waits,
 * and no legacy scheduler semaphore is created.
 */
#ifndef AP510_BAREMETAL_METAL_MUTEX_H
#define AP510_BAREMETAL_METAL_MUTEX_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    volatile uint32_t depth;
} metal_mutex_t;

#define METAL_MUTEX_INIT(m)    {0U}
#define METAL_MUTEX_DEFINE(m)  metal_mutex_t m = METAL_MUTEX_INIT(m)

static inline void __metal_mutex_init(metal_mutex_t *mutex) {
    if (mutex != NULL) {
        mutex->depth = 0U;
    }
}

static inline void __metal_mutex_deinit(metal_mutex_t *mutex) {
    if (mutex != NULL) {
        mutex->depth = 0U;
    }
}

static inline int __metal_mutex_try_acquire(metal_mutex_t *mutex) {
    return (mutex != NULL) ? 1 : 0;
}

static inline void __metal_mutex_acquire(metal_mutex_t *mutex) {
    if (mutex != NULL && mutex->depth < UINT32_MAX) {
        ++mutex->depth;
    }
}

static inline void __metal_mutex_release(metal_mutex_t *mutex) {
    if (mutex != NULL && mutex->depth != 0U) {
        --mutex->depth;
    }
}

static inline int __metal_mutex_is_acquired(metal_mutex_t *mutex) {
    return (mutex != NULL && mutex->depth != 0U) ? 1 : 0;
}

static inline void metal_mutex_init(metal_mutex_t *mutex) {
    __metal_mutex_init(mutex);
}

static inline void metal_mutex_deinit(metal_mutex_t *mutex) {
    __metal_mutex_deinit(mutex);
}

static inline int metal_mutex_try_acquire(metal_mutex_t *mutex) {
    return __metal_mutex_try_acquire(mutex);
}

static inline void metal_mutex_acquire(metal_mutex_t *mutex) {
    __metal_mutex_acquire(mutex);
}

static inline void metal_mutex_release(metal_mutex_t *mutex) {
    __metal_mutex_release(mutex);
}

static inline int metal_mutex_is_acquired(metal_mutex_t *mutex) {
    return __metal_mutex_is_acquired(mutex);
}

#endif /* AP510_BAREMETAL_METAL_MUTEX_H */
