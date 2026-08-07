/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AIC3204_DJM_EQ_H
#define AIC3204_DJM_EQ_H

#include "aic3204.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AIC3204_DJM_EQ_SAMPLE_RATE_HZ 46875.0f
#define AIC3204_DJM_EQ_BAND_COUNT     3u

/* DJM-style 3-band isolator crossovers. The LOW/MID split sits near 300 Hz and
 * the MID/HIGH split near 3 kHz, with the MID bell centred at their geometric
 * mean (~950 Hz). These are the audible bands a club EQ actually moves; the old
 * 20 Hz / 16.8 kHz shelves only touched the inaudible extremes, so even full
 * deflection barely perturbed the coefficients (and the music). */
#define AIC3204_DJM_EQ_LOW_HZ         300.0f
#define AIC3204_DJM_EQ_MID_HZ         950.0f
#define AIC3204_DJM_EQ_HIGH_HZ        3000.0f

/* Asymmetric range like a real DJM: modest boost, deep cut toward "kill".
 * -40 dB is ~1/100 amplitude — effectively silencing a band. */
#define AIC3204_DJM_EQ_MIN_DB         (-40.0f)
#define AIC3204_DJM_EQ_MAX_DB         6.0f

typedef enum {
    AIC3204_DJM_EQ_LOW = 0,
    AIC3204_DJM_EQ_MID = 1,
    AIC3204_DJM_EQ_HIGH = 2,
} aic3204_djm_eq_band_t;

typedef struct {
    float low_db;
    float mid_db;
    float high_db;
} aic3204_djm_eq_t;

/* Fully clean default: every band at 0 dB — no boost, cut, or make-up gain.
 * aic3204_djm_eq_build() emits unity biquads and 0 dB make-up for this.
 * Brace-list form so it works in static/aggregate initializers. */
#define AIC3204_DJM_EQ_FLAT { 0.0f, 0.0f, 0.0f }

typedef struct {
    aic3204_dac_biquad_t biquads[AIC3204_DJM_EQ_BAND_COUNT];
    float applied_db[AIC3204_DJM_EQ_BAND_COUNT];
    float makeup_gain_db;
    int8_t dac_volume_half_db;
} aic3204_djm_eq_plan_t;

/* Builds the three DAC biquads for a DJM-style 3-band EQ:
 *   LOW  = low shelf at 300 Hz
 *   MID  = Q=0.7 peaking EQ at 950 Hz
 *   HIGH = high shelf at 3 kHz
 *
 * Gains are clamped to [-40, +6] dB. `makeup_gain_db` compensates for any
 * numerator scaling required by the AIC3204 signed-Q23 coefficient range.
 */
aic3204_status_t aic3204_djm_eq_build(float sample_rate_hz,
                                      const aic3204_djm_eq_t *eq,
                                      aic3204_djm_eq_plan_t *plan);

/* Applies the DJM EQ to stereo HPL/HPR playback using PRB_P11 and DAC adaptive
 * coefficient switching when `switch_live` is true. This is a control-path API;
 * do not call it from the audio ISR. */
aic3204_status_t aic3204_djm_eq_apply(const aic3204_djm_eq_t *eq,
                                      bool switch_live);

#ifdef __cplusplus
}
#endif

#endif /* AIC3204_DJM_EQ_H */
