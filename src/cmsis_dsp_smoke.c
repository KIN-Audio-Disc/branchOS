/* SPDX-License-Identifier: BSD-3-Clause */
#include "cmsis_dsp_smoke.h"

#include <stdint.h>

#include "arm_math.h"

/*
 * FIR filter with a known impulse response. A delta input passes the
 * coefficient array through unchanged, which gives an exact expected
 * output without relying on floating-point rounding of the filter itself.
 */
#define DSP_SMOKE_TAPS 8U
#define DSP_SMOKE_BLOCKS 16U

static const float32_t s_coeffs[DSP_SMOKE_TAPS] = {
    0.125f, -0.25f, 0.5f, 1.0f, 1.0f, 0.5f, -0.25f, 0.125f,
};

bool cmsis_dsp_smoke_test(void) {
    static float32_t input[DSP_SMOKE_BLOCKS + DSP_SMOKE_TAPS - 1U];
    static float32_t output[DSP_SMOKE_BLOCKS + DSP_SMOKE_TAPS - 1U];
    static float32_t state[DSP_SMOKE_TAPS + DSP_SMOKE_BLOCKS - 1U];

    for (uint32_t i = 0U; i < sizeof(input) / sizeof(input[0]); ++i) {
        input[i] = (i == 0U) ? 1.0f : 0.0f;
        output[i] = 0.0f;
    }

    arm_fir_instance_f32 fir;
    arm_fir_init_f32(&fir, DSP_SMOKE_TAPS, (float32_t *)s_coeffs, state, DSP_SMOKE_BLOCKS);
    arm_fir_f32(&fir, input, output, DSP_SMOKE_BLOCKS);

    for (uint32_t i = 0U; i < DSP_SMOKE_TAPS; ++i) {
        if (output[i] != s_coeffs[i]) {
            return false;
        }
    }
    return true;
}
