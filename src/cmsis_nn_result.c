/* SPDX-License-Identifier: BSD-3-Clause */
#include "cmsis_nn_result.h"

bool cmsis_nn_result_matches(bool operation_succeeded, const int8_t *actual, const int8_t *expected,
                             size_t count) {
    if (!operation_succeeded || actual == NULL || expected == NULL) {
        return false;
    }

    for (size_t i = 0; i < count; ++i) {
        if (actual[i] != expected[i]) {
            return false;
        }
    }

    return true;
}
