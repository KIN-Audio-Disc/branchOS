/* SPDX-License-Identifier: BSD-3-Clause */
#include "cmsis_nn_smoke.h"

#include <stdint.h>

#include "arm_nn_types.h"
#include "arm_nnfunctions.h"
#include "cmsis_nn_result.h"

#define ARRAY_COUNT(array_) (sizeof(array_) / sizeof((array_)[0]))

bool cmsis_nn_smoke_test(void) {
    static const int8_t input[] = {-12, -1, 0, 3, 6, 18};
    static const int8_t expected[] = {0, 0, 0, 3, 6, 6};
    int8_t output[ARRAY_COUNT(input)] = {0};

    const arm_cmsis_nn_status status =
        arm_clamp_s8(input, 0, 6, output, (int32_t)ARRAY_COUNT(input));

    return cmsis_nn_result_matches(status == ARM_CMSIS_NN_SUCCESS, output, expected,
                                   ARRAY_COUNT(output));
}
