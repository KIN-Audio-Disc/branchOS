/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef CMSIS_NN_RESULT_H
#define CMSIS_NN_RESULT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool cmsis_nn_result_matches(bool operation_succeeded, const int8_t *actual, const int8_t *expected,
                             size_t count);

#endif
