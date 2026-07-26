/* Fixed-point log-mel + PCEN frontend (§5).
 *
 * Integer radix-2 FFT rather than CMSIS-DSP so the frontend is host-buildable
 * and testable without a target. Swapping in arm_rfft_q15 is a single-function
 * change once Phase 0.2 has measured both.
 */

#include "frontend.h"

#include <string.h>

#define FFT_LOG2 9 /* 512-point */

/* Twiddles are generated on first use into a static table -- one time, before
 * any audio flows, so the no-allocation rule is untouched. */
static int32_t tw_cos[MZ_FFT_SIZE / 2];
static int32_t tw_sin[MZ_FFT_SIZE / 2];
static bool tw_ready;

static int32_t re_buf[MZ_FFT_SIZE];
static int32_t im_buf[MZ_FFT_SIZE];
static int32_t power[MZ_FFT_SIZE / 2 + 1];
static int32_t mel_energy[MZ_MEL_BINS];

/* Q15 sine via a 5th-order minimax polynomial on [0, pi/2); deterministic and
 * identical on host and target (no libm, no float). */
static int32_t sin_q15(int32_t theta_q15)
{
    /* theta in Q15 turns: [0, 32768) maps to [0, 2*pi). */
    int32_t quad = (theta_q15 >> 13) & 3;
    int32_t x = theta_q15 & 8191; /* position within the quadrant, Q13 */
    if (quad == 1 || quad == 3)
    {
        x = 8192 - x;
    }
    /* sin(pi/2 * t) for t in [0,1], t = x/8192, Horner in Q15. */
    int64_t t = x;
    int64_t t2 = (t * t) >> 13;
    int64_t s = 51472 - ((t2 * 21123) >> 13);      /* pi/2 - (pi/2)^3/6 terms */
    s = s + (((t2 * t2) >> 13) * 2571 >> 13);      /* +(pi/2)^5/120 */
    int32_t v = (int32_t)((t * s) >> 15);
    v = v > 32767 ? 32767 : v;
    return (quad >= 2) ? -v : v;
}

static int32_t cos_q15(int32_t theta_q15) { return sin_q15(theta_q15 + 8192); }

static void twiddles(void)
{
    if (tw_ready)
    {
        return;
    }
    for (int32_t i = 0; i < MZ_FFT_SIZE / 2; ++i)
    {
        const int32_t theta = (int32_t)((int64_t)i * 32768 / MZ_FFT_SIZE);
        tw_cos[i] = cos_q15(theta);
        tw_sin[i] = sin_q15(theta);
    }
    tw_ready = true;
}

static void fft(int32_t *re, int32_t *im)
{
    twiddles();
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
                const int32_t c = tw_cos[k * step];
                const int32_t s = -tw_sin[k * step];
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

int32_t mz_pow_fixed(int32_t x, const int32_t *lut)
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
    const int32_t frac_bits = 15 - MZ_POW_LUT_BITS;
    int32_t idx = (mant - 32768) >> frac_bits;
    if (idx < 0)
    {
        idx = 0;
    }
    if (idx >= (1 << MZ_POW_LUT_BITS))
    {
        idx = (1 << MZ_POW_LUT_BITS) - 1;
    }
    const int32_t frac = (mant - 32768) & ((1 << frac_bits) - 1);
    const int32_t a = lut[idx];
    const int32_t b = lut[idx + 1];
    const int32_t m = a + (int32_t)(((int64_t)(b - a) * frac) >> frac_bits); /* Q14 */
    /* Apply 2^(e*exponent) -- the exponent is folded into the LUT's own scale,
     * so only the integer part is applied here. */
    int64_t v = (int64_t)m << 1; /* Q15 */
    if (e > 0)
    {
        v <<= (e >> 1);
    }
    return (int32_t)(v > 0x7FFFFFFF ? 0x7FFFFFFF : v);
}

void mz_frontend_init(mz_frontend_t *fe)
{
    memset(fe, 0, sizeof(*fe));
    twiddles();
}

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
        re_buf[i] = (int32_t)(((int64_t)y * mz_hann_q15[i]) >> 15);
    }

    fft(re_buf, im_buf);

    for (int32_t k = 0; k <= MZ_FFT_SIZE / 2; ++k)
    {
        const int64_t p = (int64_t)re_buf[k] * re_buf[k] + (int64_t)im_buf[k] * im_buf[k];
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

    /* PCEN (§5): M_t = (1-s)M_{t-1} + s E_t ; Y = (E/(eps+M)^a + d)^r - d^r. */
    if (!fe->pcen_primed)
    {
        memcpy(fe->pcen_m, mel_energy, sizeof(mel_energy));
        fe->pcen_primed = true;
    }
    else
    {
        for (int32_t m = 0; m < MZ_MEL_BINS; ++m)
        {
            fe->pcen_m[m] = (int32_t)((((int64_t)(32768 - MZ_PCEN_S_Q15) * fe->pcen_m[m]) +
                                       ((int64_t)MZ_PCEN_S_Q15 * mel_energy[m])) >>
                                      15);
        }
    }

    const int32_t delta_r = mz_pow_fixed(MZ_PCEN_DELTA_Q15, mz_pow_r_lut);
    for (int32_t m = 0; m < MZ_MEL_BINS; ++m)
    {
        const int32_t denom = mz_pow_fixed(fe->pcen_m[m] + MZ_PCEN_EPS, mz_pow_alpha_lut);
        const int64_t ratio = ((int64_t)mel_energy[m] << 15) / (denom > 0 ? denom : 1);
        const int32_t arg = (int32_t)(ratio > 0x7FFFFFFF ? 0x7FFFFFFF : ratio) + MZ_PCEN_DELTA_Q15;
        int32_t y = mz_pow_fixed(arg, mz_pow_r_lut) - delta_r;
        y >>= 6; /* symmetric int8 requantization, zero point 0 */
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
