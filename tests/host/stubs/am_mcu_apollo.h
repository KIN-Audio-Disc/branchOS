/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef TEST_AM_MCU_APOLLO_H
#define TEST_AM_MCU_APOLLO_H

#include <stdint.h>

extern uint32_t SystemCoreClock;
uint32_t SysTick_Config(uint32_t ticks);
uint32_t test_get_primask(void);
void test_disable_irq(void);
void test_enable_irq(void);

#define __get_PRIMASK test_get_primask
#define __disable_irq test_disable_irq
#define __enable_irq test_enable_irq

#endif
