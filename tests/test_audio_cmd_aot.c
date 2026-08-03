/*
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Host test for the heliaAOT-generated audio_cmd model module.
 *
 * The generated module embeds a golden-data test case (stimulus + expected
 * outputs computed by heliaAOT at generation time). Running it on the host
 * verifies the deterministic C code path and the CMSIS-NN kernels without
 * hardware. We additionally run the model twice and require byte-identical
 * outputs to pin down determinism.
 */
#include <stdio.h>

#include "aot_model.h"
#include "aot_test_case.h"

int main(void) {
    static aot_model_context_t ctx;
    const int8_t *first_run;

    if (aot_test_case_init() != 0) {
        printf("aot_test_case_init failed\n");
        return 1;
    }
    if (aot_test_case_run() != 0) {
        printf("aot_test_case_run failed (golden mismatch)\n");
        return 1;
    }

    if (aot_model_init(&ctx) != 0) {
        printf("aot_model_init failed\n");
        return 1;
    }
    if (aot_model_run(&ctx) != 0) {
        printf("aot_model_run failed\n");
        return 1;
    }
    first_run = ctx.outputs[0].data;

    if (aot_model_run(&ctx) != 0) {
        printf("aot_model_run (second) failed\n");
        return 1;
    }
    for (int i = 0; i < (int)ctx.outputs[0].size; ++i) {
        if (first_run[i] != ctx.outputs[0].data[i]) {
            printf("output drift at index %d: %d vs %d\n", i, first_run[i], ctx.outputs[0].data[i]);
            return 1;
        }
    }

    printf("heliaAOT audio_cmd: golden test case + determinism: PASS\n");
    return 0;
}
