/* SPDX-License-Identifier: BSD-3-Clause */
#include "dsp_engine.h"

/* Exactly one image backend is a build-time fact. A missing or ambiguous
 * selection is a compile error, never a runtime trial or dynamic dispatch.
 * DSP_ENGINE_METER_FORCE_SCALAR is the explicit host-only fallback: with no
 * image backend it supplies the scalar gain primitive, and it always forces
 * the meter's scalar dot path (src/dsp_meter.c) even beside an image backend.
 */
#if !defined(BRANCHOS_DSP_BACKEND_CMSIS) && !defined(BRANCHOS_DSP_BACKEND_NOCTILIO) &&             \
    !defined(DSP_ENGINE_METER_FORCE_SCALAR)
#error "DSP backend selects none: expected BRANCHOS_DSP_BACKEND_CMSIS, \
BRANCHOS_DSP_BACKEND_NOCTILIO or DSP_ENGINE_METER_FORCE_SCALAR"
#endif
#if defined(BRANCHOS_DSP_BACKEND_CMSIS) && defined(BRANCHOS_DSP_BACKEND_NOCTILIO)
#error "BRANCHOS_DSP_BACKEND selects two DSP backends: expected exactly one"
#endif

#if defined(BRANCHOS_DSP_BACKEND_CMSIS)
#include "arm_math.h"
#elif defined(BRANCHOS_DSP_BACKEND_NOCTILIO)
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
#elif defined(BRANCHOS_DSP_BACKEND_NOCTILIO)
    noctilio_gain_stereo_f32((noctilio_stereo_f32_t *)interleaved, frames, gain);
#else
    for (uint32_t i = 0u; i < frames * 2u; ++i) {
        interleaved[i] *= gain;
    }
#endif
}
