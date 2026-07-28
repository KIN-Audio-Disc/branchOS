/* Fixed-point log-mel + per-bin mean subtraction frontend (§5).
 *
 * Integer radix-2 FFT rather than CMSIS-DSP so the frontend is host-buildable
 * and testable without a target. Swapping in arm_rfft_q15 is a single-function
 * change once Phase 0.2 has measured both.
 */

#include "frontend.h"

#include <string.h>

#define FFT_LOG2 9 /* 512-point */

static int32_t re_buf[MZ_FFT_SIZE];
static int32_t im_buf[MZ_FFT_SIZE];
static int32_t power[MZ_FFT_SIZE / 2 + 1];
static int32_t mel_energy[MZ_MEL_BINS];

/* Twiddles come from the generated table (frontend_tables.c), the same array
 * the Python reference multiplies by. Computing them on the target instead
 * left the two sides free to disagree in the last bit of every butterfly with
 * no golden vector able to say so. */
static void fft(int32_t *re, int32_t *im)
{
    /* bit reversal */
    for (int32_t i = 1, j = 0; i < MZ_FFT_SIZE; ++i)
    {
        int32_t bit = MZ_FFT_SIZE >> 1;
        for (; j & bit; bit >>= 1)
        {
            j ^= bit;
        }
        j ^= bit;
        if (i < j)
        {
            int32_t t = re[i];
            re[i] = re[j];
            re[j] = t;
            t = im[i];
            im[i] = im[j];
            im[j] = t;
        }
    }
    for (int32_t len = 2; len <= MZ_FFT_SIZE; len <<= 1)
    {
        const int32_t step = MZ_FFT_SIZE / len;
        for (int32_t i = 0; i < MZ_FFT_SIZE; i += len)
        {
            for (int32_t k = 0; k < len / 2; ++k)
            {
                const int32_t c = mz_tw_cos_q15[k * step];
                const int32_t s = -mz_tw_sin_q15[k * step];
                const int32_t ur = re[i + k];
                const int32_t ui = im[i + k];
                const int32_t vr =
                    (int32_t)(((int64_t)re[i + k + len / 2] * c - (int64_t)im[i + k + len / 2] * s) >> 15);
                const int32_t vi =
                    (int32_t)(((int64_t)re[i + k + len / 2] * s + (int64_t)im[i + k + len / 2] * c) >> 15);
                /* Scale by 1/2 per stage: 1/N overall, matching the reference. */
                re[i + k] = (ur + vr) >> 1;
                im[i + k] = (ui + vi) >> 1;
                re[i + k + len / 2] = (ur - vr) >> 1;
                im[i + k + len / 2] = (ui - vi) >> 1;
            }
        }
    }
}

/* Integer log2 in Q8. `e` is the position of the top set bit; the mantissa is
 * normalized to [1,2) in Q15 and interpolated in a 64-entry Q8 table. Well
 * conditioned everywhere above zero, which is exactly what PCEN was not. */
int32_t mz_log2_q8(int32_t x)
{
    if (x < 1)
    {
        x = 1;
    }
    int32_t e = 0;
    while ((x >> e) > 1)
    {
        ++e;
    }
    const int32_t mant = (int32_t)(((int64_t)x << 15) >> e); /* Q15 in [1,2) */
    const int32_t frac_bits = 15 - MZ_LOG_LUT_BITS;
    int32_t idx = (mant - 32768) >> frac_bits;
    if (idx < 0)
    {
        idx = 0;
    }
    if (idx >= (1 << MZ_LOG_LUT_BITS))
    {
        idx = (1 << MZ_LOG_LUT_BITS) - 1;
    }
    const int32_t frac = (mant - 32768) & ((1 << frac_bits) - 1);
    const int32_t a = mz_log2_q8_lut[idx];
    const int32_t b = mz_log2_q8_lut[idx + 1];
    const int32_t m = a + (int32_t)(((int64_t)(b - a) * frac) >> frac_bits); /* Q8 */
    return (e << 8) + m;
}

void mz_frontend_init(mz_frontend_t *fe) { memset(fe, 0, sizeof(*fe)); }

void mz_frontend_frame(mz_frontend_t *fe, const int16_t *pcm, int8_t *features)
{
    /* One-pole DC block, then Hann window into the FFT buffer. */
    memset(re_buf, 0, sizeof(re_buf));
    memset(im_buf, 0, sizeof(im_buf));
    for (int32_t i = 0; i < MZ_FRAME_LEN; ++i)
    {
        const int32_t x = pcm[i];
        int32_t y = x - fe->dc_prev_x + (int32_t)(((int64_t)32604 * fe->dc_y) >> 15);
        fe->dc_prev_x = x;
        fe->dc_y = y;
        if (y > 32767)
        {
            y = 32767;
        }
        if (y < -32768)
        {
            y = -32768;
        }
        /* Pre-shift into the int32 headroom: the FFT's per-stage 1/2 leaves a
         * quiet mel bin with single-digit counts otherwise, and a logarithm
         * turns that into noise. Undone in the power spectrum below. */
        re_buf[i] = (int32_t)((((int64_t)y * mz_hann_q15[i]) >> 15) << MZ_FFT_PRESCALE);
    }

    fft(re_buf, im_buf);

    for (int32_t k = 0; k <= MZ_FFT_SIZE / 2; ++k)
    {
        const int64_t p = (((int64_t)re_buf[k] * re_buf[k]) +
                           ((int64_t)im_buf[k] * im_buf[k])) >> (2 * MZ_FFT_PRESCALE);
        power[k] = (int32_t)(p > 0x7FFFFFFF ? 0x7FFFFFFF : p);
    }

    /* Sparse triangular mel bands. */
    for (int32_t m = 0; m < MZ_MEL_BINS; ++m)
    {
        const int32_t start = mz_mel_start[m];
        const int32_t len = mz_mel_len[m];
        const int32_t off = mz_mel_offset[m];
        int64_t acc = 0;
        for (int32_t i = 0; i < len; ++i)
        {
            const int32_t bin = start + i;
            if (bin <= MZ_FFT_SIZE / 2)
            {
                acc += (int64_t)power[bin] * mz_mel_weight_q15[off + i];
            }
        }
        acc >>= 15;
        mel_energy[m] = (int32_t)(acc > 0x7FFFFFFF ? 0x7FFFFFFF : acc);
    }

    /* log2 of the mel energy, then per-bin running-mean subtraction (§5).
     * The +1 keeps log2 defined on a silent bin. The running mean is what
     * makes the int8 feature symmetric about zero instead of one-sided, and
     * b = 1/64 at 100 Hz is a ~0.6 s adaptation window. */
    int32_t logmel[MZ_MEL_BINS];
    for (int32_t m = 0; m < MZ_MEL_BINS; ++m)
    {
        logmel[m] = mz_log2_q8(mel_energy[m] + 1);
    }

    if (!fe->primed)
    {
        memcpy(fe->cmn_mean, logmel, sizeof(logmel));
        fe->primed = true;
    }

    for (int32_t m = 0; m < MZ_MEL_BINS; ++m)
    {
        /* PCEN's AGC in the log domain: subtract alpha times the running
         * level. alpha = 256 is full normalization; the smoother below still
         * tracks the true level, independent of alpha. */
        const int32_t centred =
            logmel[m] - (int32_t)(((int64_t)fe->cmn_mean[m] * MZ_PCEN_ALPHA_Q8) >> 8);
        /* Arithmetic shift, so the update tracks downwards as well as up.
         * The reference uses NumPy's >> on a signed integer, which is the
         * same floor-toward-negative-infinity shift. */
        fe->cmn_mean[m] += (logmel[m] - fe->cmn_mean[m]) >> MZ_CMN_SHIFT;
        int32_t y = (centred * MZ_FEATURE_GAIN) >> MZ_FEATURE_SHIFT;
        /* PCEN's dynamic-range compression as a soft knee: linear to the knee,
         * shifted above it. Monotonic, exact in integers, and free of the
         * conditioning problems that sank the fractional-power form (§5,
         * reports/pcen_tuning.md). */
        int32_t mag = y < 0 ? -y : y;
        if (mag > MZ_PCEN_KNEE)
        {
            mag = MZ_PCEN_KNEE + ((mag - MZ_PCEN_KNEE) >> MZ_PCEN_COMPRESS_SHIFT);
        }
        y = y < 0 ? -mag : mag;
        if (y > 127)
        {
            y = 127;
        }
        if (y < -128)
        {
            y = -128;
        }
        features[m] = (int8_t)y;
    }
}
