/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Deterministic device-side usage sequence, executed on the host through the
 * SAME facade TUs and CMSIS sources the image compiles: gain a known
 * interleaved stereo block, then measure it. Golden values are literals, not
 * recomputed from the meter, so a change in either primitive fails this row.
 * Gain byte-parity is asserted here as well as in test_dsp_meter.c.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "dsp_engine.h"

/* 2 * 256 * sizeof(float) scratch + five f32 accumulators + one u32 count. */
_Static_assert(sizeof(dsp_engine_meter_t) == 2072u, "meter state size drift");

static uint32_t s_failures = 0u;

static void check(const char *what, float got, float want, float tol) {
    if (!isfinite(got) || fabsf(got - want) > tol * (1.0f + fabsf(want))) {
        printf("FAIL %s: got %.9g, want %.9g (tol %.9g)\n", what, (double)got, (double)want,
               (double)tol);
        s_failures++;
    }
}

int main(void) {
    /* Four frames, interleaved L/R. After gain 0.5:
     * sum(L^2) = sum(R^2) = 0.15625, sum(L*R) = -0.03125,
     * mean square = 0.0390625 -> -14.0823997 dBFS, corr = -0.2. */
    float block[8u] = {0.5f, 0.5f, -0.5f, 0.5f, 0.25f, -0.25f, -0.25f, 0.25f};
    float expected[8u];
    memcpy(expected, block, sizeof(block));
    for (size_t i = 0u; i < sizeof(block) / sizeof(block[0]); ++i) {
        expected[i] *= 0.5f;
    }

    dsp_engine_gain_stereo_f32(block, 4u, 0.5f);
    if (memcmp(block, expected, sizeof(block)) != 0) {
        printf("FAIL gain byte-parity after facade call\n");
        s_failures++;
    }

    dsp_engine_meter_t state;
    dsp_engine_meter_reset(&state);
    if (!dsp_engine_meter_push(&state, block, 4u)) {
        printf("FAIL meter push after gain\n");
        s_failures++;
    }
    check("rms after gain 0.5", dsp_engine_meter_rms_dbfs(&state), -14.0823997f, 5e-4f);
    check("peak_l after gain 0.5", dsp_engine_meter_peak_l(&state), 0.25f, 0.0f);
    check("peak_r after gain 0.5", dsp_engine_meter_peak_r(&state), 0.25f, 0.0f);
    check("correlation after gain 0.5", dsp_engine_meter_correlation(&state), -0.2f, 1e-5f);

    /* A second gain through the same facade restores full input scale:
     * mean square 0.15625 -> -8.0617997 dBFS, corr unchanged. */
    dsp_engine_gain_stereo_f32(block, 4u, 2.0f);
    dsp_engine_meter_reset(&state);
    if (!dsp_engine_meter_push(&state, block, 4u)) {
        printf("FAIL second meter push after gain\n");
        s_failures++;
    }
    check("rms after gain 2.0", dsp_engine_meter_rms_dbfs(&state), -8.0617997f, 5e-4f);
    check("peak_l after gain 2.0", dsp_engine_meter_peak_l(&state), 0.5f, 0.0f);
    check("correlation after gain 2.0", dsp_engine_meter_correlation(&state), -0.2f, 1e-5f);

    dsp_engine_meter_reset(&state);
    check("reset rms", dsp_engine_meter_rms_dbfs(&state), DSP_ENGINE_METER_SILENCE_DBFS, 0.0f);
    check("reset correlation", dsp_engine_meter_correlation(&state), 0.0f, 0.0f);

    if (s_failures != 0u) {
        printf("dsp_meter_gain: %u failure(s)\n", (unsigned)s_failures);
        return 1;
    }
    printf("dsp_meter_gain: deterministic gain->meter sequence passed\n");
    return 0;
}
