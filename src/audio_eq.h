/* SPDX-License-Identifier: BSD-3-Clause */
/* audio_eq.h — the one bridge from the EQ preset authority to AIC3204 registers.
 *
 * The preset curves and their coefficient plans live in src/audio_dsp.c and
 * src/aic3204_peq.c. This module only turns the chosen plan into an ordered
 * register-step list and replays it through aic3204_i2c_hal_t, so the same
 * bytes go to the codec on the device and to the recording fake in the host
 * test. No second EQ table and no hardware dependency live here.
 */
#ifndef AP510_AUDIO_EQ_H
#define AP510_AUDIO_EQ_H

#include "aic3204_i2c.h"
#include "audio_dsp.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Apply one named preset by id through `hal`.
 *
 * Refuses an unknown id or a missing vtable with AIC3204_ERR_ARG *before* any
 * bus call, so a refusal never leaves a partial EQ image behind. The write
 * order is fixed: PRB (reaffirming the cold-start value), six stereo biquads
 * from the authority's plan into coefficient buffer A, then the plan's DAC
 * make-up volume. Applying the same id twice therefore emits the same frames
 * byte for byte. `report` is optional and follows aic3204_i2c_run_sequence().
 */
aic3204_status_t aic3204_eq_apply_preset(const aic3204_i2c_hal_t *hal,
                                         audio_dsp_preset_id_t preset,
                                         aic3204_init_report_t *report);

#ifdef __cplusplus
}
#endif

#endif /* AP510_AUDIO_EQ_H */
