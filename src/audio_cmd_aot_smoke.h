/*
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef AUDIO_CMD_AOT_SMOKE_H
#define AUDIO_CMD_AOT_SMOKE_H

#include <stdbool.h>

/*
 * Runs the heliaAOT-generated audio_cmd model against its embedded
 * golden-data test case. Returns true only when the generated code,
 * CMSIS-NN kernels, and memory layout all produce bit-identical output
 * to the values the compiler computed at generation time.
 */
bool audio_cmd_aot_smoke_test(void);

#endif /* AUDIO_CMD_AOT_SMOKE_H */
