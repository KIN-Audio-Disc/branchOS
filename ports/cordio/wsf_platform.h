/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Clock seam for the Cordio WSF port.
 *
 * WSF needs a monotonic millisecond count. It used to get one by owning
 * SysTick directly, which worked while the BLE application was the only thing
 * on the device - but SysTick belongs to FreeRTOS once the kernel is running,
 * and two definitions of SysTick_Handler will not link.
 *
 * So the port asks for the time instead of measuring it. On the target that
 * resolves to the FreeRTOS tick (ports/cordio/wsf_platform_freertos.c); the
 * host tests supply their own, which also makes the clock directly
 * controllable rather than simulated by calling an interrupt handler by hand.
 */
#ifndef AP510_WSF_PLATFORM_H
#define AP510_WSF_PLATFORM_H

#include <stdint.h>

/*
 * Milliseconds since boot, monotonic, free to wrap.
 *
 * WSF only ever takes differences, so a wrap at 2^32 ms (~49 days) is handled
 * correctly by unsigned arithmetic and needs no special case.
 */
uint32_t wsf_platform_now_ms(void);

#endif
