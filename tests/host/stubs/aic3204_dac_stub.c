/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host stub for the AIC3204 DAC HAL entry points referenced by the PEQ/DJM
 * coefficient-builder _apply() helpers (aic3204_peq_apply,
 * aic3204_djm_eq_apply). The host tests exercise the coefficient math only;
 * the codec I2C/IOM control path is out of scope and stubbed to a no-op
 * success.
 */

#include "aic3204.h"

aic3204_status_t aic3204_dac_apply_processing(const aic3204_dac_processing_config_t *config)
{
    (void)config;
    return AIC3204_OK;
}

aic3204_status_t aic3204_dac_set_digital_volume_half_db(int8_t half_db)
{
    (void)half_db;
    return AIC3204_OK;
}
