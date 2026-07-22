/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include <stdint.h>

#include "cmsis_nn_result.h"

int main(void) {
    const int8_t expected[] = {0, 0, 3, 6};
    const int8_t matching[] = {0, 0, 3, 6};
    const int8_t different[] = {0, 1, 3, 6};

    assert(cmsis_nn_result_matches(true, matching, expected, 4));
    assert(!cmsis_nn_result_matches(false, matching, expected, 4));
    assert(!cmsis_nn_result_matches(true, different, expected, 4));
    assert(!cmsis_nn_result_matches(true, NULL, expected, 4));
    assert(!cmsis_nn_result_matches(true, matching, NULL, 4));
    assert(cmsis_nn_result_matches(true, matching, expected, 0));
    return 0;
}
