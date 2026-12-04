/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Repo-owned bare-metal libmetal assertion. The vendored tree's
 * system/freertos/metal_freertos_assert.h is never included in the BLE image.
 */
#ifndef AP510_BAREMETAL_METAL_ASSERT_H
#define AP510_BAREMETAL_METAL_ASSERT_H

#define metal_sys_assert(cond)                                                                     \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            __builtin_trap();                                                                      \
        }                                                                                          \
    } while (0)

#define metal_assert(cond) metal_sys_assert(cond)

#endif /* AP510_BAREMETAL_METAL_ASSERT_H */
