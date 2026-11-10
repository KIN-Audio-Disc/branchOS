#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include "aot_common.h"

/**
 * @brief Initialize the operator
 *
 * @param[in] ctx  Context struct.
 *
 * @return 0 on SUCCESS
 */
int32_t aot_fully_connected_0_init(
    aot_model_context_t *ctx
);

/**
 * @brief Perform the operation
 *
 * @param[in] ctx  Context struct.
 *
 * @return 0 on SUCCESS
 */
int32_t aot_fully_connected_0_run(
    aot_model_context_t *ctx
);

#ifdef __cplusplus
}
#endif