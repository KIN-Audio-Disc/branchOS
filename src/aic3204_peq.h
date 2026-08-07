/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AIC3204_PEQ_H
#define AIC3204_PEQ_H

#include "aic3204.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AIC3204_PEQ_SAMPLE_RATE_HZ 46875.0f
#define AIC3204_PEQ_MAX_BANDS      AIC3204_DAC_MAX_BIQUADS

typedef enum {
    AIC3204_PEQ_BAND_DISABLED = 0,
    AIC3204_PEQ_BAND_PEAK,
    AIC3204_PEQ_BAND_LOW_SHELF,
    AIC3204_PEQ_BAND_HIGH_SHELF,
    AIC3204_PEQ_BAND_LOW_PASS,
    AIC3204_PEQ_BAND_HIGH_PASS,
} aic3204_peq_band_type_t;

typedef struct {
    aic3204_peq_band_type_t type;
    float freq_hz;
    float gain_db;
    float q;
    float slope;
} aic3204_peq_band_t;

typedef struct {
    aic3204_peq_band_t bands[AIC3204_PEQ_MAX_BANDS];
    uint8_t band_count;
} aic3204_peq_t;

/* Fully clean default: no active bands. aic3204_peq_build() emits unity biquads
 * for every slot and 0 dB make-up. Brace-list form for static initializers. */
#define AIC3204_PEQ_FLAT { .band_count = 0u }

typedef struct {
    aic3204_dac_biquad_t biquads[AIC3204_PEQ_MAX_BANDS];
    float makeup_gain_db;
    int8_t dac_volume_half_db;
    uint8_t band_count;
} aic3204_peq_plan_t;

aic3204_status_t aic3204_peq_build(float sample_rate_hz,
                                   const aic3204_peq_t *eq,
                                   aic3204_peq_plan_t *plan);

/* Applies the most complete stereo parametric EQ block this clock tree can
 * run: PRB_P11 (resource class 8 = MDAC * DOSR / 32), six stereo biquads,
 * adaptive switch when `switch_live` is true. */
aic3204_status_t aic3204_peq_apply(const aic3204_peq_t *eq,
                                   bool switch_live);

#ifdef __cplusplus
}
#endif

#endif /* AIC3204_PEQ_H */
