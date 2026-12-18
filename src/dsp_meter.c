/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Meter seam: RMS dBFS, peak L/R and L/R correlation over interleaved stereo
 * f32 blocks. Deterministic fixed-size state, no heap, no dynamic allocation,
 * no spectrogram/codec dependency. CMSIS-DSP provides the dot products when
 * its header is available; otherwise the same sums fall back to scalar loops.
 */
#include "dsp_engine.h"

#include <math.h>
#include <stddef.h>

#if !defined(DSP_ENGINE_METER_FORCE_SCALAR) && defined(__has_include)
#if __has_include("arm_math.h")
#define DSP_ENGINE_METER_USE_CMSIS 1
#endif
#endif

#if defined(DSP_ENGINE_METER_USE_CMSIS)
#include "arm_math.h"
#endif

/* arm_dot_prod_f32 on the device (MVE where available), scalar otherwise. */
static float meter_dot(const float *a, const float *b, uint32_t count) {
#if defined(DSP_ENGINE_METER_USE_CMSIS)
    float32_t result;
    arm_dot_prod_f32(a, b, count, &result);
    return (float)result;
#else
    float acc = 0.0f;
    for (uint32_t i = 0u; i < count; ++i) {
        acc += a[i] * b[i];
    }
    return acc;
#endif
}

void dsp_engine_meter_reset(dsp_engine_meter_t *state) {
    if (state == NULL) {
        return;
    }
    for (uint32_t i = 0u; i < DSP_ENGINE_METER_MAX_FRAMES; ++i) {
        state->left[i] = 0.0f;
        state->right[i] = 0.0f;
    }
    state->sum_l_sq = 0.0f;
    state->sum_r_sq = 0.0f;
    state->sum_lr = 0.0f;
    state->peak_l = 0.0f;
    state->peak_r = 0.0f;
    state->frames = 0u;
}

bool dsp_engine_meter_push(dsp_engine_meter_t *state, const float *interleaved, uint32_t frames) {
    if (state == NULL || interleaved == NULL || frames == 0u ||
        frames > DSP_ENGINE_METER_MAX_FRAMES) {
        return false;
    }

    float peak_l = 0.0f;
    float peak_r = 0.0f;
    for (uint32_t i = 0u; i < frames; ++i) {
        const float l = interleaved[2u * i];
        const float r = interleaved[2u * i + 1u];
        state->left[i] = l;
        state->right[i] = r;
        const float mag_l = fabsf(l);
        const float mag_r = fabsf(r);
        if (mag_l > peak_l) {
            peak_l = mag_l;
        }
        if (mag_r > peak_r) {
            peak_r = mag_r;
        }
    }

    /* Self-dots are the sum-of-squares (arm_sqr_f32 equivalent); cross-dot
     * is the correlation numerator. Three fixed-size calls, one per block. */
    state->sum_l_sq += meter_dot(state->left, state->left, frames);
    state->sum_r_sq += meter_dot(state->right, state->right, frames);
    state->sum_lr += meter_dot(state->left, state->right, frames);
    if (peak_l > state->peak_l) {
        state->peak_l = peak_l;
    }
    if (peak_r > state->peak_r) {
        state->peak_r = peak_r;
    }
    state->frames += frames;
    return true;
}

float dsp_engine_meter_rms_dbfs(const dsp_engine_meter_t *state) {
    if (state == NULL || state->frames == 0u) {
        return DSP_ENGINE_METER_SILENCE_DBFS;
    }
    const float mean_sq = (state->sum_l_sq + state->sum_r_sq) / (2.0f * (float)state->frames);
    if (!(mean_sq > 0.0f)) {
        return DSP_ENGINE_METER_SILENCE_DBFS;
    }
    const float dbfs = 10.0f * log10f(mean_sq);
    if (!isfinite(dbfs) || dbfs < DSP_ENGINE_METER_SILENCE_DBFS) {
        return DSP_ENGINE_METER_SILENCE_DBFS;
    }
    return dbfs;
}

float dsp_engine_meter_peak_l(const dsp_engine_meter_t *state) {
    return (state == NULL) ? 0.0f : state->peak_l;
}

float dsp_engine_meter_peak_r(const dsp_engine_meter_t *state) {
    return (state == NULL) ? 0.0f : state->peak_r;
}

float dsp_engine_meter_correlation(const dsp_engine_meter_t *state) {
    if (state == NULL || state->frames == 0u) {
        return 0.0f;
    }
    const float denom_sq = state->sum_l_sq * state->sum_r_sq;
    if (!(denom_sq > 0.0f)) {
        return 0.0f;
    }
    float corr = state->sum_lr / sqrtf(denom_sq);
    if (!isfinite(corr)) {
        return 0.0f;
    }
    if (corr > 1.0f) {
        corr = 1.0f;
    } else if (corr < -1.0f) {
        corr = -1.0f;
    }
    return corr;
}
