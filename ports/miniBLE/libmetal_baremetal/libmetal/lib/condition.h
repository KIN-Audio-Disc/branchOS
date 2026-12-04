/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Condition variables are not used by the cooperative BLE path: there is no
 * second waiter to wake. The API stays present so vendored OpenAMP headers
 * compile; signal/broadcast are inert and wait fails loudly if ever reached.
 */
#ifndef AP510_BAREMETAL_METAL_CONDITION_H
#define AP510_BAREMETAL_METAL_CONDITION_H

#include <stddef.h>

#include <libmetal/lib/atomic.h>
#include <libmetal/lib/mutex.h>

struct metal_condition {
    metal_mutex_t *m;
    atomic_int v;
};

#define METAL_CONDITION_INIT {NULL, ATOMIC_VAR_INIT(0)}

static inline void metal_condition_init(struct metal_condition *cv) {
    if (cv != NULL) {
        cv->m = NULL;
        atomic_init(&cv->v, 0);
    }
}

static inline int metal_condition_signal(struct metal_condition *cv) {
    (void)cv;
    return 0;
}

static inline int metal_condition_broadcast(struct metal_condition *cv) {
    (void)cv;
    return 0;
}

int metal_condition_wait(struct metal_condition *cv, metal_mutex_t *m);

#endif /* AP510_BAREMETAL_METAL_CONDITION_H */
