/* SPDX-License-Identifier: BSD-3-Clause */
#include "aic3204_dsp.h"

#include <stddef.h>

typedef struct {
    char interpolation_filter;
    uint8_t channels;
    uint8_t biquad_count;
    uint8_t resource_class;
    bool has_first_order_iir;
    bool has_drc;
    bool has_3d;
    bool has_beep;
} prb_info_row_t;

static const prb_info_row_t k_prb_info[25] = {
    {'A', AIC3204_DAC_CHANNEL_STEREO, 3u,  8u, false, false, false, false},
    {'A', AIC3204_DAC_CHANNEL_STEREO, 6u, 12u, true,  true,  false, false},
    {'A', AIC3204_DAC_CHANNEL_STEREO, 6u, 10u, true,  false, false, false},
    {'A', AIC3204_DAC_CHANNEL_LEFT,   3u,  4u, false, false, false, false},
    {'A', AIC3204_DAC_CHANNEL_LEFT,   6u,  6u, true,  true,  false, false},
    {'A', AIC3204_DAC_CHANNEL_LEFT,   6u,  6u, true,  false, false, false},
    {'B', AIC3204_DAC_CHANNEL_STEREO, 0u,  6u, true,  false, false, false},
    {'B', AIC3204_DAC_CHANNEL_STEREO, 4u,  8u, false, true,  false, false},
    {'B', AIC3204_DAC_CHANNEL_STEREO, 4u,  8u, false, false, false, false},
    {'B', AIC3204_DAC_CHANNEL_STEREO, 6u, 10u, true,  true,  false, false},
    {'B', AIC3204_DAC_CHANNEL_STEREO, 6u,  8u, true,  false, false, false},
    {'B', AIC3204_DAC_CHANNEL_LEFT,   0u,  3u, true,  false, false, false},
    {'B', AIC3204_DAC_CHANNEL_LEFT,   4u,  4u, false, true,  false, false},
    {'B', AIC3204_DAC_CHANNEL_LEFT,   4u,  4u, false, false, false, false},
    {'B', AIC3204_DAC_CHANNEL_LEFT,   6u,  6u, true,  true,  false, false},
    {'B', AIC3204_DAC_CHANNEL_LEFT,   6u,  4u, true,  false, false, false},
    {'C', AIC3204_DAC_CHANNEL_STEREO, 0u,  3u, true,  false, false, false},
    {'C', AIC3204_DAC_CHANNEL_STEREO, 4u,  6u, true,  true,  false, false},
    {'C', AIC3204_DAC_CHANNEL_STEREO, 4u,  4u, true,  false, false, false},
    {'C', AIC3204_DAC_CHANNEL_LEFT,   0u,  2u, true,  false, false, false},
    {'C', AIC3204_DAC_CHANNEL_LEFT,   4u,  3u, true,  true,  false, false},
    {'C', AIC3204_DAC_CHANNEL_LEFT,   4u,  2u, true,  false, false, false},
    {'A', AIC3204_DAC_CHANNEL_STEREO, 2u,  8u, false, false, true,  false},
    {'A', AIC3204_DAC_CHANNEL_STEREO, 5u, 12u, true,  true,  true,  false},
    {'A', AIC3204_DAC_CHANNEL_STEREO, 5u, 12u, true,  true,  true,  true },
};

bool aic3204_dac_prb_info(aic3204_dac_prb_t prb,
                          aic3204_dac_prb_info_t *info)
{
    const uint8_t prb_index = (uint8_t)prb;
    if (info == NULL || prb_index < 1u || prb_index > 25u) {
        return false;
    }

    const prb_info_row_t *row = &k_prb_info[prb_index - 1u];
    info->interpolation_filter = row->interpolation_filter;
    info->channels = row->channels;
    info->biquad_count = row->biquad_count;
    info->resource_class = row->resource_class;
    info->has_first_order_iir = row->has_first_order_iir;
    info->has_drc = row->has_drc;
    info->has_3d = row->has_3d;
    info->has_beep = row->has_beep;
    return true;
}

bool aic3204_dac_coeff24_valid(int32_t value)
{
    return value >= AIC3204_DAC_COEFF_MIN &&
           value <= AIC3204_DAC_COEFF_MAX;
}

void aic3204_dac_pack_coeff24(int32_t value, uint8_t out[3])
{
    const uint32_t raw = (uint32_t)value & 0x00FFFFFFu;

    out[0] = (uint8_t)((raw >> 16) & 0xFFu);
    out[1] = (uint8_t)((raw >> 8) & 0xFFu);
    out[2] = (uint8_t)(raw & 0xFFu);
}

bool aic3204_dac_coeff_location(aic3204_dac_coeff_buffer_t buffer,
                                uint8_t coeff_index,
                                aic3204_coeff_location_t *location)
{
    if (location == NULL) {
        return false;
    }

    const uint8_t page_base =
        (buffer == AIC3204_DAC_COEFF_BUFFER_A) ? 44u :
        (buffer == AIC3204_DAC_COEFF_BUFFER_B) ? 62u : 0u;
    if (page_base == 0u) {
        return false;
    }

    location->page = (uint8_t)(page_base + (coeff_index / 30u));
    location->reg = (uint8_t)(8u + ((coeff_index % 30u) * 4u));
    return true;
}

bool aic3204_dac_biquad_coeff_index(uint8_t channel,
                                    uint8_t biquad,
                                    aic3204_biquad_coeff_t coeff,
                                    uint8_t *coeff_index)
{
    if (coeff_index == NULL ||
        biquad >= AIC3204_DAC_MAX_BIQUADS ||
        (uint8_t)coeff > (uint8_t)AIC3204_BIQUAD_COEFF_D2) {
        return false;
    }

    if (channel == AIC3204_DAC_CHANNEL_LEFT) {
        *coeff_index = (uint8_t)(1u + (5u * biquad) + (uint8_t)coeff);
        return true;
    }
    if (channel == AIC3204_DAC_CHANNEL_RIGHT) {
        *coeff_index = (uint8_t)(33u + (5u * biquad) + (uint8_t)coeff);
        return true;
    }

    return false;
}

bool aic3204_dac_iir_coeff_index(uint8_t channel,
                                 uint8_t coeff,
                                 uint8_t *coeff_index)
{
    if (coeff_index == NULL || coeff > 2u) {
        return false;
    }
    if (channel == AIC3204_DAC_CHANNEL_LEFT) {
        *coeff_index = (uint8_t)(65u + coeff);
        return true;
    }
    if (channel == AIC3204_DAC_CHANNEL_RIGHT) {
        *coeff_index = (uint8_t)(68u + coeff);
        return true;
    }
    return false;
}
