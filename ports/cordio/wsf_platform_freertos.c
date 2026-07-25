/* SPDX-License-Identifier: BSD-3-Clause */
#include "wsf_platform.h"

#include "FreeRTOS.h"
#include "task.h"

/*
 * FreeRTOS owns SysTick, so the kernel tick is the one clock in the system and
 * WSF derives from it. With configTICK_RATE_HZ at 1000, portTICK_PERIOD_MS is
 * 1 and this is an exact millisecond count; at other tick rates it is exact to
 * one tick, which is well inside what BLE timers need.
 *
 * Safe to call from a task or an ISR: xTaskGetTickCount() reads a volatile
 * counter and takes no lock. It is deliberately not xTaskGetTickCountFromISR(),
 * because WSF calls this from task context and mixing the two would be a
 * correctness trap for no benefit here.
 */
uint32_t wsf_platform_now_ms(void) {
    return (uint32_t)xTaskGetTickCount() * (uint32_t)portTICK_PERIOD_MS;
}
