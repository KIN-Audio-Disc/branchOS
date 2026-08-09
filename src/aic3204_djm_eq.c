/* SPDX-License-Identifier: BSD-3-Clause */
#include "aic3204_djm_eq.h"

#include <math.h>
#include <stddef.h>

#include "aic3204_dsp.h"

#define DJM_PI 3.14159265358979323846
#define Q23_SCALE 8388608.0
#define ZERO_DB_EPS 0.0001f
#define MID_Q 0.7 /* wide bell so the MID band spans ~300 Hz–3 kHz */
/* Maximally-flat shelf (S = 1). The cookbook's (1/S - 1) term is therefore
 * zero; kept in the general form so a future slope change stays correct. */
#define SHELF_SLOPE 1.0

typedef struct {
    double b0;
    double b1;
    double b2;
    double a1;
    double a2;
} rbj_biquad_t;

static float clamp_gain_db(float db) {
    if (db < AIC3204_DJM_EQ_MIN_DB) {
        return AIC3204_DJM_EQ_MIN_DB;
    }
    if (db > AIC3204_DJM_EQ_MAX_DB) {
        return AIC3204_DJM_EQ_MAX_DB;
    }
    return db;
}

static bool sample_rate_valid(double fs_hz) {
    return isfinite(fs_hz) && fs_hz > (2.0 * (double)AIC3204_DJM_EQ_HIGH_HZ);
}

static void unity_biquad(aic3204_dac_biquad_t *out) {
    out->n0 = AIC3204_DAC_COEFF_MAX;
    out->n1 = 0;
    out->n2 = 0;
    out->d1 = 0;
    out->d2 = 0;
}

static rbj_biquad_t design_low_shelf(double fs_hz, double f_hz, double gain_db) {
    const double a = pow(10.0, gain_db / 40.0);
    const double w0 = 2.0 * DJM_PI * f_hz / fs_hz;
    const double sw = sin(w0);
    const double cw = cos(w0);
    /* Cookbook (1/S - 1) term with S = 1.0 (maximally-flat shelf) is zero;
     * kept in the general form so a future slope change stays correct. */
    // NOLINTNEXTLINE(misc-redundant-expression)
    const double alpha = (sw / 2.0) * sqrt(((a + (1.0 / a)) * ((1.0 / SHELF_SLOPE) - 1.0)) + 2.0);
    const double sqrt_a = sqrt(a);

    const double b0 = a * ((a + 1.0) - ((a - 1.0) * cw) + (2.0 * sqrt_a * alpha));
    const double b1 = 2.0 * a * ((a - 1.0) - ((a + 1.0) * cw));
    const double b2 = a * ((a + 1.0) - ((a - 1.0) * cw) - (2.0 * sqrt_a * alpha));
    const double a0 = (a + 1.0) + ((a - 1.0) * cw) + (2.0 * sqrt_a * alpha);
    const double a1 = -2.0 * ((a - 1.0) + ((a + 1.0) * cw));
    const double a2 = (a + 1.0) + ((a - 1.0) * cw) - (2.0 * sqrt_a * alpha);

    return (rbj_biquad_t){b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

static rbj_biquad_t design_peaking(double fs_hz, double f_hz, double gain_db) {
    const double a = pow(10.0, gain_db / 40.0);
    const double w0 = 2.0 * DJM_PI * f_hz / fs_hz;
    const double sw = sin(w0);
    const double cw = cos(w0);
    const double alpha = sw / (2.0 * MID_Q);

    const double b0 = 1.0 + (alpha * a);
    const double b1 = -2.0 * cw;
    const double b2 = 1.0 - (alpha * a);
    const double a0 = 1.0 + (alpha / a);
    const double a1 = -2.0 * cw;
    const double a2 = 1.0 - (alpha / a);

    return (rbj_biquad_t){b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

static rbj_biquad_t design_high_shelf(double fs_hz, double f_hz, double gain_db) {
    const double a = pow(10.0, gain_db / 40.0);
    const double w0 = 2.0 * DJM_PI * f_hz / fs_hz;
    const double sw = sin(w0);
    const double cw = cos(w0);
    /* Cookbook (1/S - 1) term with S = 1.0 (maximally-flat shelf) is zero;
     * kept in the general form so a future slope change stays correct. */
    // NOLINTNEXTLINE(misc-redundant-expression)
    const double alpha = (sw / 2.0) * sqrt(((a + (1.0 / a)) * ((1.0 / SHELF_SLOPE) - 1.0)) + 2.0);
    const double sqrt_a = sqrt(a);

    const double b0 = a * ((a + 1.0) + ((a - 1.0) * cw) + (2.0 * sqrt_a * alpha));
    const double b1 = -2.0 * a * ((a - 1.0) + ((a + 1.0) * cw));
    const double b2 = a * ((a + 1.0) + ((a - 1.0) * cw) - (2.0 * sqrt_a * alpha));
    const double a0 = (a + 1.0) - ((a - 1.0) * cw) + (2.0 * sqrt_a * alpha);
    const double a1 = 2.0 * ((a - 1.0) - ((a + 1.0) * cw));
    const double a2 = (a + 1.0) - ((a - 1.0) * cw) - (2.0 * sqrt_a * alpha);

    return (rbj_biquad_t){b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

static int32_t quantize_q23(double value) {
    if (value >= (double)AIC3204_DAC_COEFF_MAX) {
        return AIC3204_DAC_COEFF_MAX;
    }
    if (value <= (double)AIC3204_DAC_COEFF_MIN) {
        return AIC3204_DAC_COEFF_MIN;
    }
    return (int32_t)lround(value);
}

static bool denominator_valid(const rbj_biquad_t *rbj) {
    const double d1 = -rbj->a1 * Q23_SCALE / 2.0;
    const double d2 = -rbj->a2 * Q23_SCALE;

    return d1 >= (double)AIC3204_DAC_COEFF_MIN && d1 <= (double)AIC3204_DAC_COEFF_MAX &&
           d2 >= (double)AIC3204_DAC_COEFF_MIN && d2 <= (double)AIC3204_DAC_COEFF_MAX;
}

static double biquad_numerator_scale(const rbj_biquad_t *rbj) {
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

static aic3204_status_t quantize_biquad(const rbj_biquad_t *rbj, aic3204_dac_biquad_t *out,
                                        double *scale_out) {
    const double scale = biquad_numerator_scale(rbj);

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

static int8_t makeup_gain_to_half_db(double db) {
    long half_db = lround(db * 2.0);

    if (half_db < -127) {
        half_db = -127;
    }
    if (half_db > 48) {
        half_db = 48;
    }
    return (int8_t)half_db;
}

aic3204_status_t aic3204_djm_eq_build(float sample_rate_hz, const aic3204_djm_eq_t *eq,
                                      aic3204_djm_eq_plan_t *plan) {
    if (eq == NULL || plan == NULL || !sample_rate_valid((double)sample_rate_hz)) {
        return AIC3204_ERR_ARG;
    }

    const float requested[AIC3204_DJM_EQ_BAND_COUNT] = {
        eq->low_db,
        eq->mid_db,
        eq->high_db,
    };
    double total_scale = 1.0;

    for (uint8_t i = 0; i < AIC3204_DJM_EQ_BAND_COUNT; ++i) {
        if (!isfinite((double)requested[i])) {
            return AIC3204_ERR_ARG;
        }
        plan->applied_db[i] = clamp_gain_db(requested[i]);
    }

    for (uint8_t i = 0; i < AIC3204_DJM_EQ_BAND_COUNT; ++i) {
        const double gain_db = (double)plan->applied_db[i];
        double scale = 1.0;
        rbj_biquad_t rbj;

        if (fabs((double)plan->applied_db[i]) < (double)ZERO_DB_EPS) {
            unity_biquad(&plan->biquads[i]);
            continue;
        }

        if (i == (uint8_t)AIC3204_DJM_EQ_LOW) {
            rbj = design_low_shelf((double)sample_rate_hz, (double)AIC3204_DJM_EQ_LOW_HZ, gain_db);
        } else if (i == (uint8_t)AIC3204_DJM_EQ_MID) {
            rbj = design_peaking((double)sample_rate_hz, (double)AIC3204_DJM_EQ_MID_HZ, gain_db);
        } else {
            rbj =
                design_high_shelf((double)sample_rate_hz, (double)AIC3204_DJM_EQ_HIGH_HZ, gain_db);
        }

        aic3204_status_t st = quantize_biquad(&rbj, &plan->biquads[i], &scale);
        if (st != AIC3204_OK) {
            return st;
        }
        total_scale *= scale;
    }

    plan->makeup_gain_db = (total_scale < 1.0) ? (float)(-20.0 * log10(total_scale)) : 0.0f;
    plan->dac_volume_half_db = makeup_gain_to_half_db((double)plan->makeup_gain_db);
    return AIC3204_OK;
}

aic3204_status_t aic3204_djm_eq_apply(const aic3204_djm_eq_t *eq, bool switch_live) {
    aic3204_djm_eq_plan_t plan;
    aic3204_status_t st = aic3204_djm_eq_build(AIC3204_DJM_EQ_SAMPLE_RATE_HZ, eq, &plan);
    if (st != AIC3204_OK) {
        return st;
    }

    /* PRB_P11 (resource class 8) like the boot default and the PEQ path, so
     * mode switches never reprogram P0R60 on a live DAC. P11's six biquads
     * cover the three DJ bands; the unused biquads and first-order IIR keep
     * their flat defaults. DRC (the only P8 feature P11 lacks) was never
     * configured. The board clock budget MDAC * DOSR / 32 = 8 also rules
     * out any block above resource class 8 (SLAA557 §2.4.6). */
    const aic3204_dac_processing_config_t config = {
        .prb = AIC3204_DAC_PRB_P11,
        .channels = AIC3204_DAC_CHANNEL_STEREO,
        .first_biquad = 0,
        .left_biquads = plan.biquads,
        .right_biquads = plan.biquads,
        .biquad_count = AIC3204_DJM_EQ_BAND_COUNT,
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
