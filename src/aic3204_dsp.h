/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AIC3204_DSP_H
#define AIC3204_DSP_H

#include <stdbool.h>
#include <stdint.h>

#include "aic3204.h"

#define AIC3204_DAC_COEFF_MIN  (-8388608)
#define AIC3204_DAC_COEFF_MAX  8388607

typedef enum {
    AIC3204_BIQUAD_COEFF_N0 = 0,
    AIC3204_BIQUAD_COEFF_N1 = 1,
    AIC3204_BIQUAD_COEFF_N2 = 2,
    AIC3204_BIQUAD_COEFF_D1 = 3,
    AIC3204_BIQUAD_COEFF_D2 = 4,
} aic3204_biquad_coeff_t;

typedef struct {
    uint8_t page;
    uint8_t reg;
} aic3204_coeff_location_t;

bool aic3204_dac_coeff24_valid(int32_t value);
void aic3204_dac_pack_coeff24(int32_t value, uint8_t out[3]);
bool aic3204_dac_coeff_location(aic3204_dac_coeff_buffer_t buffer,
                                uint8_t coeff_index,
                                aic3204_coeff_location_t *location);
bool aic3204_dac_biquad_coeff_index(uint8_t channel,
                                    uint8_t biquad,
                                    aic3204_biquad_coeff_t coeff,
                                    uint8_t *coeff_index);
bool aic3204_dac_iir_coeff_index(uint8_t channel,
                                 uint8_t coeff,
                                 uint8_t *coeff_index);

#endif /* AIC3204_DSP_H */
