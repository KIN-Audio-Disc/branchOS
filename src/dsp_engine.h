/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef BRANCHOS_DSP_ENGINE_H
#define BRANCHOS_DSP_ENGINE_H

#include <stdbool.h>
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

/*
 * Meter seam over the same interleaved stereo f32 blocks (docs/DSP_METER.md).
 * The state is fixed-size and caller-owned: no malloc, no static scratch
 * shared between instances, and no dependence on a spectrogram/codec engine.
 * `left` and `right` are reusable deinterleave scratch, not retained audio.
 */
#define DSP_ENGINE_METER_MAX_FRAMES 256U
#define DSP_ENGINE_METER_SILENCE_DBFS (-120.0f)

typedef struct {
    float left[DSP_ENGINE_METER_MAX_FRAMES];
    float right[DSP_ENGINE_METER_MAX_FRAMES];
    float sum_l_sq;
    float sum_r_sq;
    float sum_lr;
    float peak_l;
    float peak_r;
    uint32_t frames;
} dsp_engine_meter_t;

/* Zero all accumulators and scratch; a reset state reads as silence. */
void dsp_engine_meter_reset(dsp_engine_meter_t *state);

/*
 * Accumulate one block (1..DSP_ENGINE_METER_MAX_FRAMES frames). Returns false
 * without touching state for NULL pointers, zero frames or an oversize block.
 */
bool dsp_engine_meter_push(dsp_engine_meter_t *state, const float *interleaved, uint32_t frames);

/* RMS across both channels in dBFS; finite silence floor, never NaN. */
float dsp_engine_meter_rms_dbfs(const dsp_engine_meter_t *state);

/* Peak magnitudes of each channel; zero when no block was accepted. */
float dsp_engine_meter_peak_l(const dsp_engine_meter_t *state);
float dsp_engine_meter_peak_r(const dsp_engine_meter_t *state);

/* Normalised L/R correlation in [-1, 1]; zero for silence. */
float dsp_engine_meter_correlation(const dsp_engine_meter_t *state);

#endif /* BRANCHOS_DSP_ENGINE_H */
