/*
 * SPDX-License-Identifier: BSD-3-Clause
 *
 * Boot-time smoke test for the heliaAOT-generated audio_cmd model.
 *
 * The generated module carries its own golden-data test case: the compiler
 * embedded the stimulus it used at generation time plus the expected output
 * tensor. Running it here proves the full chain on real silicon — generated
 * model code, CMSIS-NN kernels (Helium-vectorized on M55), and static arena
 * layout — with no interpreter and no runtime model payload.
 */
#include "audio_cmd_aot_smoke.h"

#include "aot_test_case.h"

bool audio_cmd_aot_smoke_test(void) {
    if (aot_test_case_init() != 0) {
        return false;
    }
    return aot_test_case_run() == 0;
}
