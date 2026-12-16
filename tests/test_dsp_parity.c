/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * First step of docs/DSP_ENGINE.md §Sequence: measure gain parity before
 * touching the image. Four implementations see the SAME deterministic
 * interleaved stereo input:
 *
 *   cmsis        modules/ns-cmsis-dsp/.../arm_scale_f32.c (audio_player.c:556)
 *   noctilio     noctilio_gain_stereo_f32, scalar backend compiled verbatim
 *   reference    out[i] = in[i] * gain, written here
 *   facade       src/dsp_engine.c, the call path audio_player.c now uses
 *                (BRANCHOS_DSP_BACKEND_CMSIS=1 in this host build)
 *
 * Every row is compared BITWISE first; a divergence prints its row name,
 * count, first index and both bit patterns and fails the test. The golden
 * is FNV-1a over all four output streams, so a change to any of them fails.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "arm_math.h"
#include "dsp_engine.h"
#include "noctilio/noctilio.h"

/* noctilio_stereo_f32_t is {left; right} (noctilio_types.h:33-37): the
 * flat float view is L0 R0 L1 R1 ... and matches CMSIS's vector exactly. */
_Static_assert(sizeof(noctilio_stereo_f32_t) == 2u * sizeof(float),
               "stereo frame is not two adjacent floats");
_Static_assert(offsetof(noctilio_stereo_f32_t, right) == sizeof(float),
               "stereo frame is not interleaved L/R");

#define DSP_GAIN_MAX_FRAMES 257u
#define DSP_GAIN_MAX_SAMPLES (DSP_GAIN_MAX_FRAMES * 2u)

/* All four paths are a single IEEE-754 multiply: no add, hence no FMA and
 * no rounding difference to tolerate. This bound stays at ZERO; raising it
 * would need a named FMA cause in a comment, never a silent widening. */
#define DSP_GAIN_ULP_BOUND 0u

/* FNV-1a/32, fed explicit little-endian bytes of every u32 below so the
 * literal is independent of the host's float byte order. Cover: case index,
 * frame count, gain bits, then cmsis/noctilio/facade/reference output bits. */
#define DSP_GAIN_FNV_OFFSET 2166136261u
#define DSP_GAIN_FNV_PRIME 16777619u
/* Measured over the 88 deterministic cases below (xorshift32 seed
 * 0xC0FFEE11); a changed input set, backend or parity break reddens this. */
#define DSP_GAIN_GOLDEN 0x182967fau

static const uint32_t kFrameCases[] = {0u, 1u, 2u, 3u, 4u, 7u, 16u, 17u, 64u, 255u, 257u};
/* 0 and 1 are exact endpoints, 0.125/0.33333334/1.25/2.0 and -0.75
 * exercise fractional, >1 and negative gains. */
static const float kGainCases[] = {0.0f, 1.0f, 0.5f, 0.125f, 0.33333334f, 1.25f, 2.0f, -0.75f};
#define DSP_GAIN_CASE_COUNT                                                                        \
    (sizeof(kFrameCases) / sizeof(kFrameCases[0]) * sizeof(kGainCases) / sizeof(kGainCases[0]))

static uint32_t s_rng_state = 0xC0FFEE11u;

/* xorshift32: fixed seed, no rand(), no time- or platform-dependent input. */
static uint32_t next_u32(void) {
    uint32_t x = s_rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_rng_state = x;
    return x;
}

/* 24 random bits -> exact [-1, 1) sample: the integer->float conversion and
 * the 2^-23 scaling are both exact, so the input itself is reproducible. */
static float next_sample(void) {
    uint32_t r = next_u32() >> 8;
    return ((float)r - 8388608.0f) * (1.0f / 8388608.0f);
}

static uint32_t f32_bits(float v) {
    uint32_t bits;
    memcpy(&bits, &v, sizeof(bits));
    return bits;
}

static float noc_sample(const noctilio_stereo_f32_t *buf, size_t i) {
    return ((i & 1u) != 0u) ? buf[i / 2u].right : buf[i / 2u].left;
}

static void fnv_u32(uint32_t *h, uint32_t v) {
    unsigned byte;
    for (byte = 0u; byte < 4u; byte++) {
        *h ^= (v >> (byte * 8u)) & 0xffu;
        *h *= DSP_GAIN_FNV_PRIME;
    }
}

/* Bitwise-first comparison. Returns the number of differing samples and
 * prints the named row with both bit patterns on the first difference. */
static uint32_t compare_row(const char *row, const char *lhs_name, const float *lhs,
                            const char *rhs_name, const float *rhs, size_t n, uint32_t case_index) {
    uint32_t count = 0u;
    size_t first = 0u;
    uint32_t lhs_bits = 0u;
    uint32_t rhs_bits = 0u;
    size_t i;
    for (i = 0u; i < n; i++) {
        uint32_t a = f32_bits(lhs[i]);
        uint32_t b = f32_bits(rhs[i]);
        if (a != b) {
            if (count == 0u) {
                first = i;
                lhs_bits = a;
                rhs_bits = b;
            }
            count++;
        }
    }
    if (count != 0u) {
        /* DSP_GAIN_ULP_BOUND is 0: no rounding slack is permitted here. */
        (void)DSP_GAIN_ULP_BOUND;
        printf("FAIL dsp-gain-parity row %s case %u: %u differing samples; "
               "first index %zu: %s=0x%08x %s=0x%08x\n",
               row, case_index, count, first, lhs_name, lhs_bits, rhs_name, rhs_bits);
    }
    return count;
}

int main(void) {
    static noctilio_stereo_f32_t input[DSP_GAIN_MAX_FRAMES];
    static noctilio_stereo_f32_t noc_out[DSP_GAIN_MAX_FRAMES];
    static float flat_in[DSP_GAIN_MAX_SAMPLES];
    static float noc_flat[DSP_GAIN_MAX_SAMPLES];
    static float cmsis_out[DSP_GAIN_MAX_SAMPLES];
    static float facade_out[DSP_GAIN_MAX_SAMPLES];
    static float ref_out[DSP_GAIN_MAX_SAMPLES];
    uint32_t hash = DSP_GAIN_FNV_OFFSET;
    uint32_t failures = 0u;
    uint32_t ci;
    uint32_t gi;
    uint32_t case_index = 0u;
    size_t i;

    for (i = 0u; i < DSP_GAIN_MAX_FRAMES; i++) {
        input[i].left = next_sample();
        input[i].right = next_sample();
    }
    /* Fixed edges in the otherwise PRNG-filled input: exact unity, a signed
     * zero and a negated full-scale sample (gain 0 must keep -0.0). */
    input[0].left = 1.0f;
    input[0].right = -1.0f;
    input[1].left = 0.0f;
    input[1].right = -0.0f;

    for (ci = 0u; ci < sizeof(kFrameCases) / sizeof(kFrameCases[0]); ci++) {
        uint32_t frames = kFrameCases[ci];
        size_t samples = (size_t)frames * 2u;
        for (gi = 0u; gi < sizeof(kGainCases) / sizeof(kGainCases[0]); gi++) {
            float gain = kGainCases[gi];
            for (i = 0u; i < samples; i++) {
                noc_out[i / 2u] = input[i / 2u];
                flat_in[i] = noc_sample(input, i);
                cmsis_out[i] = 0.0f;
                ref_out[i] = flat_in[i] * gain;
            }

            /* In-place CMSIS, as audio_player.c:556 calls it. */
            arm_scale_f32(flat_in, gain, cmsis_out, (uint32_t)samples);
            noctilio_gain_stereo_f32(noc_out, frames, gain);
            for (i = 0u; i < samples; i++) {
                noc_flat[i] = noc_sample(noc_out, i);
            }
            /* The facade takes FRAMES, not samples, over a flat L/R buffer. */
            for (i = 0u; i < samples; i++) {
                facade_out[i] = flat_in[i];
            }
            dsp_engine_gain_stereo_f32(facade_out, frames, gain);

            failures += compare_row("cmsis-vs-noctilio", "cmsis", cmsis_out, "noctilio", noc_flat,
                                    samples, case_index);
            failures += compare_row("noctilio-vs-reference", "noctilio", noc_flat, "reference",
                                    ref_out, samples, case_index);
            failures += compare_row("cmsis-vs-reference", "cmsis", cmsis_out, "reference", ref_out,
                                    samples, case_index);
            failures += compare_row("facade-vs-reference", "facade", facade_out, "reference",
                                    ref_out, samples, case_index);

            fnv_u32(&hash, case_index);
            fnv_u32(&hash, frames);
            fnv_u32(&hash, f32_bits(gain));
            for (i = 0u; i < samples; i++) {
                fnv_u32(&hash, f32_bits(cmsis_out[i]));
                fnv_u32(&hash, f32_bits(noc_flat[i]));
                fnv_u32(&hash, f32_bits(facade_out[i]));
                fnv_u32(&hash, f32_bits(ref_out[i]));
            }
            case_index++;
        }
    }

    if (case_index != (uint32_t)DSP_GAIN_CASE_COUNT) {
        printf("FAIL dsp-gain-parity row case-count: ran %u of %u cases\n", case_index,
               (uint32_t)DSP_GAIN_CASE_COUNT);
        failures++;
    }
    if (hash != DSP_GAIN_GOLDEN) {
        printf("FAIL dsp-gain-parity row golden: got 0x%08x expected 0x%08x\n", hash,
               (uint32_t)DSP_GAIN_GOLDEN);
        failures++;
    }
    if (failures != 0u) {
        printf("dsp-gain-parity: FAILED (%u failures)\n", failures);
        return 1;
    }
    printf("dsp-gain-parity: PASS (%u cases, golden 0x%08x)\n", case_index, hash);
    return 0;
}
