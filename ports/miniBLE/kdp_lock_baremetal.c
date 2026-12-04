/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP stream lock for the bare-metal miniBLE image.
 *
 * Replaces the FreeRTOS critical section in src/kdp_lock.c. There is one
 * cooperative owner and RX IRQs only set pending flags, so a nesting depth
 * guarded by PRIMASK is sufficient: the first acquire disables IRQ and the
 * last release restores it. No scheduler call and no FreeRTOS symbol exists
 * in this image.
 */
#include <stdint.h>

#include "am_mcu_apollo.h"
#include "kdp_lock.h"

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
