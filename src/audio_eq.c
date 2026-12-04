/* SPDX-License-Identifier: BSD-3-Clause */
/* audio_eq.c — preset id -> AIC3204 register frames, with no second EQ table.
 *
 * The curve comes from audio_dsp (flat/warm/bright) and its coefficients come
 * from aic3204_peq_build. This file only packs those coefficients into the
 * codec's documented 24-bit coefficient registers and replays the result over
 * the caller's I2C vtable. It never touches a real bus, so a host fake sees
 * exactly the frames the device would receive.
 */
#include "audio_eq.h"

#include "aic3204_dsp.h"

/* PRB + (6 biquads * 2 channels * 5 coefficients * 3 bytes) + L/R volume. */
#define EQ_STEP_CAPACITY (1U + (2U * AIC3204_PEQ_MAX_BANDS * 5U * 3U) + 2U)

static void eq_report_reset(aic3204_init_report_t *report) {
    if (report != NULL) {
        report->steps_written = 0U;
        report->writes_emitted = 0U;
        report->failed_page = AIC3204_NO_PAGE;
        report->failed_reg = 0U;
    }
}

static int32_t coeff_value(const aic3204_dac_biquad_t *bq, aic3204_biquad_coeff_t coeff) {
    switch (coeff) {
    case AIC3204_BIQUAD_COEFF_N0:
        return bq->n0;
    case AIC3204_BIQUAD_COEFF_N1:
        return bq->n1;
    case AIC3204_BIQUAD_COEFF_N2:
        return bq->n2;
    case AIC3204_BIQUAD_COEFF_D1:
        return bq->d1;
    case AIC3204_BIQUAD_COEFF_D2:
        return bq->d2;
    default:
        return 0;
    }
}

aic3204_status_t aic3204_eq_apply_preset(const aic3204_i2c_hal_t *hal,
                                         audio_dsp_preset_id_t preset,
                                         aic3204_init_report_t *report) {
    eq_report_reset(report);

    /* Validate everything before the first bus call: an unknown id must not
     * leave a half-written coefficient image. */
    if (hal == NULL || hal->select_page == NULL || hal->write_reg == NULL ||
        preset >= AUDIO_DSP_PRESET_COUNT) {
        return AIC3204_ERR_ARG;
    }

    audio_dsp_t dsp;
    audio_dsp_init(&dsp);
    if (preset != AUDIO_DSP_PRESET_FLAT && !audio_dsp_set_preset(&dsp, preset)) {
        return AIC3204_ERR_ARG;
    }

    const aic3204_peq_plan_t *plan = audio_dsp_get_plan(&dsp);
    if (plan == NULL) {
        return AIC3204_ERR_ARG;
    }

    aic3204_reg_step_t steps[EQ_STEP_CAPACITY];
    size_t count = 0U;

    /* Reaffirm the block selected by the cold-start sequence. This bridge does
     * not change PRB: the resource-class trade at 48 kHz is documented in
     * docs/AUDIO.md and stays a separate decision. */
    steps[count++] = (aic3204_reg_step_t){0U, AIC3204_REG_DAC_PRB, AIC3204_PRB_P1};

    /* Buffer A is written in full, every time, with no adaptive buffer toggle.
     * That is what makes a re-apply byte-identical. */
    for (uint8_t ch = 0U; ch < 2U; ++ch) {
        const uint8_t channel = (ch == 0U) ? AIC3204_DAC_CHANNEL_LEFT : AIC3204_DAC_CHANNEL_RIGHT;
        for (uint8_t band = 0U; band < AIC3204_PEQ_MAX_BANDS; ++band) {
            for (uint8_t c = 0U; c < 5U; ++c) {
                uint8_t coeff_index;
                aic3204_coeff_location_t loc;
                uint8_t packed[3];

                if (!aic3204_dac_biquad_coeff_index(channel, band, (aic3204_biquad_coeff_t)c,
                                                    &coeff_index) ||
                    !aic3204_dac_coeff_location(AIC3204_DAC_COEFF_BUFFER_A, coeff_index, &loc)) {
                    return AIC3204_ERR_ARG;
                }
                aic3204_dac_pack_coeff24(coeff_value(&plan->biquads[band],
                                                     (aic3204_biquad_coeff_t)c),
                                         packed);
                for (uint8_t b = 0U; b < 3U; ++b) {
                    steps[count++] = (aic3204_reg_step_t){loc.page, (uint8_t)(loc.reg + b),
                                                          packed[b]};
                }
            }
        }
    }

    /* Make-up gain from the same plan, as the PEQ apply helper does. */
    const uint8_t volume = (uint8_t)plan->dac_volume_half_db;
    steps[count++] = (aic3204_reg_step_t){0U, AIC3204_REG_DAC_L_GAIN, volume};
    steps[count++] = (aic3204_reg_step_t){0U, AIC3204_REG_DAC_R_GAIN, volume};

    return aic3204_i2c_run_sequence(hal, steps, count, report);
}
