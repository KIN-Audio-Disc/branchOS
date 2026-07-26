/* MicroZip-SVDF v1.1 -- static executor (§2 Phase 2, §8.3).
 *
 * One instance per stream. No dynamic allocation anywhere: every buffer is a
 * file-scope static sized from generated constants, and the CI grep in
 * tools/ci_no_alloc.sh enforces it.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "model_graph.h"

typedef struct
{
    /* Encoder output at 12.5 Hz, valid only when mz_executor_step() returns true. */
    const int8_t *logits;   /* MZ_VOCAB_SIZE */
    const int8_t *endpoint; /* MZ_ENDPOINT_CLASSES */
    const int8_t *encoder;  /* MZ_D_OUT */
} mz_encoder_out_t;

/* Clears all streaming state and validates that every layer's scratch
 * requirement fits MZ_MAX_NN_SCRATCH_BYTES. Returns false if it does not --
 * that is a build defect, not a runtime condition. */
bool mz_executor_init(void);

/* Feed one 100 Hz feature frame (MZ_MEL_BINS int8 values).
 * Returns true when a 12.5 Hz encoder output is available. */
bool mz_executor_step(const int8_t *features, mz_encoder_out_t *out);

/* Largest scratch any layer asked for, measured during init. Reported into
 * memory_report.json by the on-target build (§15 open question 6). */
int32_t mz_executor_max_scratch(void);
