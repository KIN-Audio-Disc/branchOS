/* SPDX-License-Identifier: BSD-3-Clause */
#include "aic3204_peq.h"

#include <math.h>
#include <stddef.h>

#include "aic3204_dsp.h"

#define PEQ_PI              3.14159265358979323846
#define Q23_SCALE           8388608.0
#define DEFAULT_Q           0.7071067811865476
#define DEFAULT_SLOPE       1.0
#define MIN_FREQ_HZ         10.0f
#define MIN_Q               0.05f
#define MIN_SLOPE           0.05f
#define ZERO_DB_EPS         0.0001f

typedef struct {
    double b0;
    double b1;
    double b2;
    double a1;
    double a2;
} rbj_biquad_t;

static void unity_biquad(aic3204_dac_biquad_t *out)
{
    out->n0 = AIC3204_DAC_COEFF_MAX;
    out->n1 = 0;
    out->n2 = 0;
    out->d1 = 0;
    out->d2 = 0;
}

static bool sample_rate_valid(double fs_hz)
{
    return isfinite(fs_hz) && fs_hz > 2.0 * (double)MIN_FREQ_HZ;
}

static bool band_freq_valid(double fs_hz, double freq_hz)
{
    return isfinite(freq_hz) &&
           freq_hz >= (double)MIN_FREQ_HZ &&
           freq_hz < (0.49 * fs_hz);
}

static double checked_q(float q)
{
    return (isfinite((double)q) && q >= MIN_Q) ? (double)q : DEFAULT_Q;
}

static double checked_slope(float slope)
{
    return (isfinite((double)slope) && slope >= MIN_SLOPE)
        ? (double)slope
        : DEFAULT_SLOPE;
}

static rbj_biquad_t normalize(double b0,
                              double b1,
                              double b2,
                              double a0,
                              double a1,
                              double a2)
{
    return (rbj_biquad_t){b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

static rbj_biquad_t design_peak(double fs_hz,
                                double freq_hz,
                                double gain_db,
                                double q)
{
    const double a = pow(10.0, gain_db / 40.0);
    const double w0 = 2.0 * PEQ_PI * freq_hz / fs_hz;
    const double sw = sin(w0);
    const double cw = cos(w0);
    const double alpha = sw / (2.0 * q);

    return normalize(1.0 + alpha * a,
                     -2.0 * cw,
                     1.0 - alpha * a,
                     1.0 + alpha / a,
                     -2.0 * cw,
                     1.0 - alpha / a);
}

static rbj_biquad_t design_low_shelf(double fs_hz,
                                     double freq_hz,
                                     double gain_db,
                                     double slope)
{
    const double a = pow(10.0, gain_db / 40.0);
    const double w0 = 2.0 * PEQ_PI * freq_hz / fs_hz;
    const double sw = sin(w0);
    const double cw = cos(w0);
    const double alpha =
        (sw / 2.0) * sqrt(((a + 1.0 / a) * (1.0 / slope - 1.0)) + 2.0);
    const double sqrt_a = sqrt(a);

    return normalize(a * ((a + 1.0) - (a - 1.0) * cw + 2.0 * sqrt_a * alpha),
                     2.0 * a * ((a - 1.0) - (a + 1.0) * cw),
                     a * ((a + 1.0) - (a - 1.0) * cw - 2.0 * sqrt_a * alpha),
                     (a + 1.0) + (a - 1.0) * cw + 2.0 * sqrt_a * alpha,
                     -2.0 * ((a - 1.0) + (a + 1.0) * cw),
                     (a + 1.0) + (a - 1.0) * cw - 2.0 * sqrt_a * alpha);
}

static rbj_biquad_t design_high_shelf(double fs_hz,
                                      double freq_hz,
                                      double gain_db,
                                      double slope)
{
    const double a = pow(10.0, gain_db / 40.0);
    const double w0 = 2.0 * PEQ_PI * freq_hz / fs_hz;
    const double sw = sin(w0);
    const double cw = cos(w0);
    const double alpha =
        (sw / 2.0) * sqrt(((a + 1.0 / a) * (1.0 / slope - 1.0)) + 2.0);
    const double sqrt_a = sqrt(a);

    return normalize(a * ((a + 1.0) + (a - 1.0) * cw + 2.0 * sqrt_a * alpha),
                     -2.0 * a * ((a - 1.0) + (a + 1.0) * cw),
                     a * ((a + 1.0) + (a - 1.0) * cw - 2.0 * sqrt_a * alpha),
                     (a + 1.0) - (a - 1.0) * cw + 2.0 * sqrt_a * alpha,
                     2.0 * ((a - 1.0) - (a + 1.0) * cw),
                     (a + 1.0) - (a - 1.0) * cw - 2.0 * sqrt_a * alpha);
}

static rbj_biquad_t design_low_pass(double fs_hz, double freq_hz, double q)
{
    const double w0 = 2.0 * PEQ_PI * freq_hz / fs_hz;
    const double sw = sin(w0);
    const double cw = cos(w0);
    const double alpha = sw / (2.0 * q);
    const double b0 = (1.0 - cw) / 2.0;

    return normalize(b0, 1.0 - cw, b0, 1.0 + alpha, -2.0 * cw, 1.0 - alpha);
}

static rbj_biquad_t design_high_pass(double fs_hz, double freq_hz, double q)
{
    const double w0 = 2.0 * PEQ_PI * freq_hz / fs_hz;
    const double sw = sin(w0);
    const double cw = cos(w0);
    const double alpha = sw / (2.0 * q);
    const double b0 = (1.0 + cw) / 2.0;

    return normalize(b0, -(1.0 + cw), b0, 1.0 + alpha, -2.0 * cw, 1.0 - alpha);
}

static int32_t quantize_q23(double value)
{
    if (value >= (double)AIC3204_DAC_COEFF_MAX) {
        return AIC3204_DAC_COEFF_MAX;
    }
    if (value <= (double)AIC3204_DAC_COEFF_MIN) {
        return AIC3204_DAC_COEFF_MIN;
    }
    return (int32_t)lround(value);
}

static bool denominator_valid(const rbj_biquad_t *rbj)
{
    const double d1 = -rbj->a1 * Q23_SCALE / 2.0;
    const double d2 = -rbj->a2 * Q23_SCALE;

    return d1 >= (double)AIC3204_DAC_COEFF_MIN &&
           d1 <= (double)AIC3204_DAC_COEFF_MAX &&
           d2 >= (double)AIC3204_DAC_COEFF_MIN &&
           d2 <= (double)AIC3204_DAC_COEFF_MAX;
}

static double numerator_scale(const rbj_biquad_t *rbj)
{
    double max_abs = fabs(rbj->b0 * Q23_SCALE);
    const double n1_abs = fabs(rbj->b1 * Q23_SCALE / 2.0);
    const double n2_abs = fabs(rbj->b2 * Q23_SCALE);

    if (n1_abs > max_abs) {
        max_abs = n1_abs;
    }
    if (n2_abs > max_abs) {
        max_abs = n2_abs;
    }
    if (max_abs <= (double)AIC3204_DAC_COEFF_MAX) {
        return 1.0;
    }
    return (double)AIC3204_DAC_COEFF_MAX / max_abs;
}

static aic3204_status_t quantize_biquad(const rbj_biquad_t *rbj,
                                        aic3204_dac_biquad_t *out,
                                        double *scale_out)
{
    const double scale = numerator_scale(rbj);

    if (!denominator_valid(rbj) || scale <= 0.0 || scale > 1.0) {
        return AIC3204_ERR_ARG;
    }

    out->n0 = quantize_q23(rbj->b0 * Q23_SCALE * scale);
    out->n1 = quantize_q23(rbj->b1 * Q23_SCALE * scale / 2.0);
    out->n2 = quantize_q23(rbj->b2 * Q23_SCALE * scale);
    out->d1 = quantize_q23(-rbj->a1 * Q23_SCALE / 2.0);
    out->d2 = quantize_q23(-rbj->a2 * Q23_SCALE);

    if (scale_out != NULL) {
        *scale_out = scale;
    }
    return AIC3204_OK;
}

static int8_t makeup_gain_to_half_db(double db)
{
    long half_db = lround(db * 2.0);

    if (half_db < -127) {
        half_db = -127;
    }
    if (half_db > 48) {
        half_db = 48;
    }
    return (int8_t)half_db;
}

static aic3204_status_t build_band(float sample_rate_hz,
                                   const aic3204_peq_band_t *band,
                                   aic3204_dac_biquad_t *out,
                                   double *scale_out)
{
    rbj_biquad_t rbj;
    const bool gain_band = band->type == AIC3204_PEQ_BAND_PEAK ||
                           band->type == AIC3204_PEQ_BAND_LOW_SHELF ||
                           band->type == AIC3204_PEQ_BAND_HIGH_SHELF;

    if (band->type == AIC3204_PEQ_BAND_DISABLED ||
        (gain_band &&
         fabs((double)band->gain_db) < (double)ZERO_DB_EPS)) {
        unity_biquad(out);
        if (scale_out != NULL) {
            *scale_out = 1.0;
        }
        return AIC3204_OK;
    }

    const double fs_hz = (double)sample_rate_hz;
    const double freq_hz = (double)band->freq_hz;
    if (!band_freq_valid(fs_hz, freq_hz) ||
        (gain_band && !isfinite((double)band->gain_db))) {
        return AIC3204_ERR_ARG;
    }

    switch (band->type) {
        case AIC3204_PEQ_BAND_PEAK:
            rbj = design_peak(fs_hz, freq_hz, (double)band->gain_db,
                              checked_q(band->q));
            break;
        case AIC3204_PEQ_BAND_LOW_SHELF:
            rbj = design_low_shelf(fs_hz, freq_hz, (double)band->gain_db,
                                   checked_slope(band->slope));
            break;
        case AIC3204_PEQ_BAND_HIGH_SHELF:
            rbj = design_high_shelf(fs_hz, freq_hz, (double)band->gain_db,
                                    checked_slope(band->slope));
            break;
        case AIC3204_PEQ_BAND_LOW_PASS:
            rbj = design_low_pass(fs_hz, freq_hz, checked_q(band->q));
            break;
        case AIC3204_PEQ_BAND_HIGH_PASS:
            rbj = design_high_pass(fs_hz, freq_hz, checked_q(band->q));
            break;
        default:
            return AIC3204_ERR_ARG;
    }

    return quantize_biquad(&rbj, out, scale_out);
}

aic3204_status_t aic3204_peq_build(float sample_rate_hz,
                                   const aic3204_peq_t *eq,
                                   aic3204_peq_plan_t *plan)
{
    if (eq == NULL || plan == NULL ||
        !sample_rate_valid((double)sample_rate_hz) ||
        eq->band_count > AIC3204_PEQ_MAX_BANDS) {
        return AIC3204_ERR_ARG;
    }

    double total_scale = 1.0;
    plan->band_count = AIC3204_PEQ_MAX_BANDS;

    for (uint8_t i = 0; i < AIC3204_PEQ_MAX_BANDS; ++i) {
        double scale = 1.0;
        aic3204_peq_band_t band = {0};
        if (i < eq->band_count) {
            band = eq->bands[i];
        }

        aic3204_status_t st =
            build_band(sample_rate_hz, &band, &plan->biquads[i], &scale);
        if (st != AIC3204_OK) {
            return st;
        }
        total_scale *= scale;
    }

    plan->makeup_gain_db =
        (total_scale < 1.0) ? (float)(-20.0 * log10(total_scale)) : 0.0f;
    plan->dac_volume_half_db = makeup_gain_to_half_db((double)plan->makeup_gain_db);
    return AIC3204_OK;
}

aic3204_status_t aic3204_peq_apply(const aic3204_peq_t *eq, bool switch_live)
{
    aic3204_peq_plan_t plan;
    aic3204_status_t st =
        aic3204_peq_build(AIC3204_PEQ_SAMPLE_RATE_HZ, eq, &plan);
    if (st != AIC3204_OK) {
        return st;
    }

    /* PRB_P11, not PRB_P10: both are interpolation-filter-B stereo blocks
     * with six biquads and the first-order IIR, but P10 adds DRC (unused
     * here) and costs resource class 10. The board clock tree (MDAC = 4,
     * DOSR = 64) provides only MDAC * DOSR / 32 = 8 resource cycles
     * (SLAA557 §2.4.6), so P10 under-provisions the DAC engine and one
     * channel's processing chain never runs — sound in one ear only.
     * P11 is resource class 8 and fits exactly. */
    const aic3204_dac_processing_config_t config = {
        .prb = AIC3204_DAC_PRB_P11,
        .channels = AIC3204_DAC_CHANNEL_STEREO,
        .first_biquad = 0,
        .left_biquads = plan.biquads,
        .right_biquads = plan.biquads,
        .biquad_count = AIC3204_PEQ_MAX_BANDS,
        .left_iir = NULL,
        .right_iir = NULL,
        .switch_live = switch_live,
    };

    st = aic3204_dac_apply_processing(&config);
    if (st != AIC3204_OK) {
        return st;
    }

    return aic3204_dac_set_digital_volume_half_db(plan.dac_volume_half_db);
}
