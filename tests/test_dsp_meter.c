/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host proof for the CMSIS meter seam. The CMSIS path (arm_dot_prod_f32 on
 * modules/ns-cmsis-dsp, MVE on Cortex-M55) is compared with an INDEPENDENT
 * scalar reference written in this file. The same source is also built with
 * DSP_ENGINE_METER_FORCE_SCALAR to exercise the fallback path. No hardware,
 * spectrogram engine, codec or vendor byte is involved.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "dsp_engine.h"

#define TEST_MAX_FRAMES DSP_ENGINE_METER_MAX_FRAMES

static uint32_t s_failures = 0u;
static uint32_t s_rng = 0xC0FFEE11u;

static uint32_t next_u32(void) {
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

static float next_sample(void) {
    const uint32_t r = next_u32() >> 8;
    return ((float)r - 8388608.0f) * (1.0f / 8388608.0f);
}

static uint32_t f32_bits(float v) {
    uint32_t bits;
    memcpy(&bits, &v, sizeof(bits));
    return bits;
}

static int near(const char *what, uint32_t case_id, float got, float want, float tol) {
    const float diff = fabsf(got - want);
    const float bound = tol * (1.0f + fabsf(want));
    if (!isfinite(got) || diff > bound) {
        printf("FAIL case %u %s: got 0x%08x (%.9g), want %.9g, tol %.9g\n", (unsigned)case_id, what,
               f32_bits(got), (double)got, (double)want, (double)bound);
        s_failures++;
        return 0;
    }
    return 1;
}

/* Independent scalar reference: plain loops over the original input blocks.
 * It never reads dsp_engine_meter_t or calls a CMSIS primitive. */
typedef struct {
    float sum_l_sq;
    float sum_r_sq;
    float sum_lr;
    float peak_l;
    float peak_r;
    uint32_t frames;
} ref_t;

static void ref_push(ref_t *ref, const float *block, uint32_t frames) {
    for (uint32_t i = 0u; i < frames; ++i) {
        const float l = block[2u * i];
        const float r = block[2u * i + 1u];
        ref->sum_l_sq += l * l;
        ref->sum_r_sq += r * r;
        ref->sum_lr += l * r;
        const float mag_l = fabsf(l);
        const float mag_r = fabsf(r);
        if (mag_l > ref->peak_l) {
            ref->peak_l = mag_l;
        }
        if (mag_r > ref->peak_r) {
            ref->peak_r = mag_r;
        }
    }
    ref->frames += frames;
}

static float ref_rms(const ref_t *ref) {
    if (ref->frames == 0u) {
        return DSP_ENGINE_METER_SILENCE_DBFS;
    }
    const float mean_sq = (ref->sum_l_sq + ref->sum_r_sq) / (2.0f * (float)ref->frames);
    return (mean_sq > 0.0f) ? 10.0f * log10f(mean_sq) : DSP_ENGINE_METER_SILENCE_DBFS;
}

static float ref_corr(const ref_t *ref) {
    const float denom_sq = ref->sum_l_sq * ref->sum_r_sq;
    if (!(denom_sq > 0.0f)) {
        return 0.0f;
    }
    return ref->sum_lr / sqrtf(denom_sq);
}

typedef enum { INPUT_RANDOM, INPUT_SILENCE, INPUT_FULL_ANTIPHASE, INPUT_FULL_INPHASE } input_kind;

static void fill_block(input_kind kind, float *block, uint32_t frames) {
    for (uint32_t i = 0u; i < frames; ++i) {
        switch (kind) {
        case INPUT_RANDOM:
            block[2u * i] = next_sample();
            block[2u * i + 1u] = next_sample();
            break;
        case INPUT_SILENCE:
            block[2u * i] = 0.0f;
            block[2u * i + 1u] = 0.0f;
            break;
        case INPUT_FULL_ANTIPHASE:
            block[2u * i] = 1.0f;
            block[2u * i + 1u] = -1.0f;
            break;
        case INPUT_FULL_INPHASE:
            block[2u * i] = 1.0f;
            block[2u * i + 1u] = 1.0f;
            break;
        }
    }
}

static void check_metrics(uint32_t case_id, const dsp_engine_meter_t *state, const ref_t *ref) {
    near("rms_dbfs", case_id, dsp_engine_meter_rms_dbfs(state), ref_rms(ref), 2e-4f);
    near("peak_l", case_id, dsp_engine_meter_peak_l(state), ref->peak_l, 0.0f);
    near("peak_r", case_id, dsp_engine_meter_peak_r(state), ref->peak_r, 0.0f);
    near("correlation", case_id, dsp_engine_meter_correlation(state), ref_corr(ref), 2e-5f);
}

static void test_single_blocks(void) {
    static const uint32_t frame_cases[] = {1u, 2u, 17u, 64u, TEST_MAX_FRAMES};
    static const input_kind kinds[] = {INPUT_RANDOM, INPUT_SILENCE, INPUT_FULL_ANTIPHASE,
                                       INPUT_FULL_INPHASE};
    static float block[2u * TEST_MAX_FRAMES];
    uint32_t case_id = 0u;

    for (size_t k = 0u; k < sizeof(kinds) / sizeof(kinds[0]); ++k) {
        for (size_t f = 0u; f < sizeof(frame_cases) / sizeof(frame_cases[0]); ++f) {
            const uint32_t frames = frame_cases[f];
            fill_block(kinds[k], block, frames);
            dsp_engine_meter_t state;
            ref_t ref = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0u};
            dsp_engine_meter_reset(&state);
            if (!dsp_engine_meter_push(&state, block, frames)) {
                printf("FAIL case %u push rejected %u frames\n", (unsigned)case_id,
                       (unsigned)frames);
                s_failures++;
            }
            ref_push(&ref, block, frames);
            check_metrics(case_id, &state, &ref);

            if (kinds[k] == INPUT_SILENCE) {
                near("silence_rms_floor", case_id, dsp_engine_meter_rms_dbfs(&state),
                     DSP_ENGINE_METER_SILENCE_DBFS, 0.0f);
                near("silence_corr", case_id, dsp_engine_meter_correlation(&state), 0.0f, 0.0f);
                near("silence_peak_l", case_id, dsp_engine_meter_peak_l(&state), 0.0f, 0.0f);
                near("silence_peak_r", case_id, dsp_engine_meter_peak_r(&state), 0.0f, 0.0f);
            }
            if (kinds[k] == INPUT_FULL_ANTIPHASE || kinds[k] == INPUT_FULL_INPHASE) {
                near("full_scale_rms", case_id, dsp_engine_meter_rms_dbfs(&state), 0.0f, 1e-4f);
                near("full_scale_peak", case_id, dsp_engine_meter_peak_l(&state), 1.0f, 0.0f);
                const float want_corr = (kinds[k] == INPUT_FULL_ANTIPHASE) ? -1.0f : 1.0f;
                near("full_scale_corr", case_id, dsp_engine_meter_correlation(&state), want_corr,
                     1e-5f);
            }
            case_id++;
        }
    }
}

static void test_accumulate_and_reset(void) {
    static const uint32_t sizes[] = {3u, 16u, TEST_MAX_FRAMES};
    static float a[2u * 257u];
    static float b[2u * 257u];
    static float c[2u * 257u];
    fill_block(INPUT_RANDOM, a, sizes[0]);
    fill_block(INPUT_FULL_ANTIPHASE, b, sizes[1]);
    fill_block(INPUT_FULL_INPHASE, c, sizes[2]);

    dsp_engine_meter_t state;
    ref_t ref = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0u};
    dsp_engine_meter_reset(&state);
    for (size_t i = 0u; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        const float *blocks[] = {a, b, c};
        if (!dsp_engine_meter_push(&state, blocks[i], sizes[i])) {
            printf("FAIL accumulate push %zu\n", i);
            s_failures++;
        }
        ref_push(&ref, blocks[i], sizes[i]);
    }
    check_metrics(100u, &state, &ref);

    dsp_engine_meter_reset(&state);
    near("reset_rms", 101u, dsp_engine_meter_rms_dbfs(&state), DSP_ENGINE_METER_SILENCE_DBFS, 0.0f);
    near("reset_corr", 101u, dsp_engine_meter_correlation(&state), 0.0f, 0.0f);
    near("reset_peak_l", 101u, dsp_engine_meter_peak_l(&state), 0.0f, 0.0f);
    near("reset_peak_r", 101u, dsp_engine_meter_peak_r(&state), 0.0f, 0.0f);
    ref.frames = 0u;
    ref.sum_l_sq = 0.0f;
    ref.sum_r_sq = 0.0f;
    ref.sum_lr = 0.0f;
    ref.peak_l = 0.0f;
    ref.peak_r = 0.0f;
    if (!dsp_engine_meter_push(&state, b, sizes[1])) {
        printf("FAIL post-reset push\n");
        s_failures++;
    }
    ref_push(&ref, b, sizes[1]);
    check_metrics(102u, &state, &ref);
}

static void test_rejections(void) {
    static float block[2u * TEST_MAX_FRAMES];
    fill_block(INPUT_RANDOM, block, 8u);
    dsp_engine_meter_t state;
    dsp_engine_meter_reset(&state);
    if (dsp_engine_meter_push(NULL, block, 8u) || dsp_engine_meter_push(&state, NULL, 8u) ||
        dsp_engine_meter_push(&state, block, 0u) ||
        dsp_engine_meter_push(&state, block, TEST_MAX_FRAMES + 1u)) {
        printf("FAIL rejection path accepted an invalid push\n");
        s_failures++;
    }
    near("reject_left_state", 200u, dsp_engine_meter_peak_l(&state), 0.0f, 0.0f);
    near("reject_rms_state", 200u, dsp_engine_meter_rms_dbfs(&state), DSP_ENGINE_METER_SILENCE_DBFS,
         0.0f);
    near("null_state_rms", 200u, dsp_engine_meter_rms_dbfs(NULL), DSP_ENGINE_METER_SILENCE_DBFS,
         0.0f);
    near("null_state_corr", 200u, dsp_engine_meter_correlation(NULL), 0.0f, 0.0f);
}

/* The gain facade's CMSIS call is a single multiply: require bitwise equality
 * with the scalar reference, not a tolerant numerical match. */
static void test_gain_byte_compat(void) {
    static const uint32_t frame_cases[] = {0u, 1u, 17u, TEST_MAX_FRAMES};
    static const float gains[] = {0.0f, 0.5f, -0.75f, 1.25f};
    static float facade[2u * TEST_MAX_FRAMES];
    static float expect[2u * TEST_MAX_FRAMES];
    static float source[2u * TEST_MAX_FRAMES];
    uint32_t case_id = 300u;

    for (size_t f = 0u; f < sizeof(frame_cases) / sizeof(frame_cases[0]); ++f) {
        const uint32_t frames = frame_cases[f];
        fill_block(INPUT_RANDOM, source, frames);
        for (size_t g = 0u; g < sizeof(gains) / sizeof(gains[0]); ++g) {
            memcpy(facade, source, sizeof(facade));
            for (size_t i = 0u; i < 2u * TEST_MAX_FRAMES; ++i) {
                expect[i] = source[i] * gains[g];
            }
            dsp_engine_gain_stereo_f32(facade, frames, gains[g]);
            if (memcmp(facade, expect, 2u * frames * sizeof(float)) != 0) {
                printf("FAIL gain bits case %u: %u frames, gain %.9g\n", (unsigned)case_id,
                       (unsigned)frames, (double)gains[g]);
                s_failures++;
            }
            case_id++;
        }
    }
}

int main(void) {
    test_single_blocks();
    test_accumulate_and_reset();
    test_rejections();
    test_gain_byte_compat();
    if (s_failures != 0u) {
        printf("dsp_meter: %u failure(s)\n", (unsigned)s_failures);
        return 1;
    }
    printf("dsp_meter: all CMSIS/fallback comparisons passed\n");
    return 0;
}
