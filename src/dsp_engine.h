/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef BRANCHOS_DSP_ENGINE_H
#define BRANCHOS_DSP_ENGINE_H

#include <stdint.h>

/*
 * The one admitted DSP primitive facade (docs/DSP_ENGINE.md).
 *
 * `interleaved` is interleaved stereo f32 (L0, R0, L1, R1, ...); `frames` is a
 * FRAME count, not a sample count, so the buffer holds 2 * frames floats. The
 * multiply is in place. The backend is selected at build time by
 * BRANCHOS_DSP_BACKEND and is never chosen or probed by the caller. No heap,
 * no stdio, no state; no rejection exists for this primitive, so there is no
 * rejection side effect to observe.
 */
void dsp_engine_gain_stereo_f32(float *interleaved, uint32_t frames, float gain);

#endif /* BRANCHOS_DSP_ENGINE_H */
