/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Bare-metal libmetal sleep: nsx_delay_us(), bounded to one hardware wait.
 * No vTaskDelay and no scheduler tick are involved.
 */
#ifndef AP510_BAREMETAL_METAL_SLEEP_H
#define AP510_BAREMETAL_METAL_SLEEP_H

#include "nsx_core.h"

#define AP510_METAL_SLEEP_MAX_USEC 10000U

static inline int __metal_sleep_usec(unsigned int usec) {
    const unsigned int bounded = (usec > AP510_METAL_SLEEP_MAX_USEC) ? AP510_METAL_SLEEP_MAX_USEC
                                                                     : usec;
    if (bounded != 0U) {
        nsx_delay_us(bounded);
    }
    return 0;
}

static inline int metal_sleep_usec(unsigned int usec) {
    return __metal_sleep_usec(usec);
}

#endif /* AP510_BAREMETAL_METAL_SLEEP_H */
