/*
 * Copyright (c) 2018, Xilinx Inc. and Contributors. All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * @file	metal_freertos_assert.h
 * @brief	FreeRTOS assertion support.
 */
//#ifndef __METAL_ASSERT__H__
//#error "Include metal/assert.h instead of metal/freertos/assert.h"
//#endif

#ifndef __METAL_FREERTOS_ASSERT__H__
#define __METAL_FREERTOS_ASSERT__H__

#include "am_mcu_apollo.h"

/**
 * @brief Assertion macro for FreeRTOS applications.
 * @param cond Condition to evaluate.
 */
#define metal_sys_assert(cond) do { if (!(cond)) { __BKPT(0); for (;;) {} } } while (0)

#endif /* __METAL_FREERTOS_ASSERT__H__ */
