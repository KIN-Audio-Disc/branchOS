/* SPDX-License-Identifier: BSD-3-Clause */
#include "dsp_engine.h"

/* Exactly one backend is a build-time fact. A missing or ambiguous selection
 * is a compile error, never a runtime trial, dynamic dispatch or fallback. */
#if !defined(BRANCHOS_DSP_BACKEND_CMSIS) && !defined(BRANCHOS_DSP_BACKEND_NOCTILIO)
#error "BRANCHOS_DSP_BACKEND selects no DSP backend: expected cmsis or noctilio"
#endif
#if defined(BRANCHOS_DSP_BACKEND_CMSIS) && defined(BRANCHOS_DSP_BACKEND_NOCTILIO)
#error "BRANCHOS_DSP_BACKEND selects two DSP backends: expected exactly one"
#endif

#if defined(BRANCHOS_DSP_BACKEND_CMSIS)
#include "arm_math.h"
#else
#include <stddef.h>

#include "noctilio/noctilio_dsp.h"
#include "noctilio/noctilio_types.h"

/* The same flat L/R layout the parity harness asserts: a noctilio stereo
 * frame is exactly two adjacent floats. */
_Static_assert(sizeof(noctilio_stereo_f32_t) == 2u * sizeof(float),
               "stereo frame is not two adjacent floats");
_Static_assert(offsetof(noctilio_stereo_f32_t, right) == sizeof(float),
               "stereo frame is not interleaved L/R");
#endif

void dsp_engine_gain_stereo_f32(float *interleaved, uint32_t frames, float gain) {
#if defined(BRANCHOS_DSP_BACKEND_CMSIS)
    arm_scale_f32(interleaved, gain, interleaved, frames * 2u);
#else
    noctilio_gain_stereo_f32((noctilio_stereo_f32_t *)interleaved, frames, gain);
#endif
}
