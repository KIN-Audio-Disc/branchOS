/* Fixed-point log-mel + PCEN frontend (§5).
 *
 * Bit-exact twin of python/intref/frontend.py. Both read the same generated
 * tables from frontend_tables.h.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "frontend_tables.h"

typedef struct
{
    int32_t dc_y;
    int32_t dc_prev_x;
    int32_t pcen_m[MZ_MEL_BINS];
    bool pcen_primed;
} mz_frontend_t;

void mz_frontend_init(mz_frontend_t *fe);

/* One 25 ms frame (MZ_FRAME_LEN int16 samples) -> MZ_MEL_BINS int8 features,
 * symmetric, zero point 0. */
void mz_frontend_frame(mz_frontend_t *fe, const int16_t *pcm, int8_t *features);

/* Exposed for the host parity test. */
int32_t mz_pow_fixed(int32_t x, const int32_t *lut);
