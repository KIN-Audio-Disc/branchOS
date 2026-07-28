/* Fixed-point log-mel + per-bin cepstral mean subtraction frontend (§5).
 *
 * Bit-exact twin of python/intref/frontend.py. Both read the same generated
 * tables from frontend_tables.h.
 *
 * PCEN was the original choice and is gone: its fixed-point form collapsed
 * 92% of its output to zero. §5 sanctions this fallback explicitly. See
 * reports/frontend_decision.md.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "frontend_tables.h"

typedef struct
{
    int32_t dc_y;
    int32_t dc_prev_x;
    /* Per-bin running mean of the log-mel value, in the same Q8 units. */
    int32_t cmn_mean[MZ_MEL_BINS];
    bool primed;
} mz_frontend_t;

void mz_frontend_init(mz_frontend_t *fe);

/* One 25 ms frame (MZ_FRAME_LEN int16 samples) -> MZ_MEL_BINS int8 features,
 * symmetric, zero point 0. */
void mz_frontend_frame(mz_frontend_t *fe, const int16_t *pcm, int8_t *features);

/* Exposed for the host parity test. */
int32_t mz_log2_q8(int32_t x);
