/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "audio_dsp.h"

int main(void) {
    audio_dsp_t dsp;

    /* Test 1: Init sets flat preset */
    audio_dsp_init(&dsp);
    assert(dsp.mode == AUDIO_DSP_MODE_PRESET);
    assert(dsp.preset == AUDIO_DSP_PRESET_FLAT);
    assert(dsp.plan_valid);

    /* Test 2: Flat preset has all bands disabled */
    for (int i = 0; i < AUDIO_DSP_BAND_COUNT; i++) {
        assert(dsp.bands[i].type == AIC3204_PEQ_BAND_DISABLED);
    }

    /* Test 3: Flat preset produces unity biquads */
    const aic3204_peq_plan_t *plan = audio_dsp_get_plan(&dsp);
    assert(plan != NULL);
    for (unsigned int i = 0; i < AIC3204_PEQ_MAX_BANDS; i++) {
        assert(plan->biquads[i].n0 == 8388607); /* Q23 max = unity */
        assert(plan->biquads[i].n1 == 0);
        assert(plan->biquads[i].n2 == 0);
        assert(plan->biquads[i].d1 == 0);
        assert(plan->biquads[i].d2 == 0);
    }

    /* Test 4: Set warm preset */
    assert(audio_dsp_set_preset(&dsp, AUDIO_DSP_PRESET_WARM));
    assert(dsp.preset == AUDIO_DSP_PRESET_WARM);
    assert(dsp.mode == AUDIO_DSP_MODE_PRESET);
    /* Low shelf should be active */
    assert(dsp.bands[AUDIO_DSP_BAND_LOW_SHELF].type == AIC3204_PEQ_BAND_LOW_SHELF);
    assert(fabsf(dsp.bands[AUDIO_DSP_BAND_LOW_SHELF].gain_db - 3.0f) < 0.01f);

    /* Test 5: Next preset cycles */
    audio_dsp_preset_id_t p = audio_dsp_next_preset(&dsp);
    assert(p == AUDIO_DSP_PRESET_BRIGHT);
    p = audio_dsp_next_preset(&dsp);
    assert(p == AUDIO_DSP_PRESET_FLAT);

    /* Test 6: Preset names */
    assert(strcmp(audio_dsp_preset_name(AUDIO_DSP_PRESET_FLAT), "Flat") == 0);
    assert(strcmp(audio_dsp_preset_name(AUDIO_DSP_PRESET_WARM), "Warm") == 0);
    assert(strcmp(audio_dsp_preset_name(AUDIO_DSP_PRESET_BRIGHT), "Bright") == 0);
    assert(audio_dsp_preset_name(AUDIO_DSP_PRESET_COUNT) == NULL);

    /* Test 7: Advanced mode */
    audio_dsp_set_advanced(&dsp, NULL);
    assert(dsp.mode == AUDIO_DSP_MODE_ADVANCED);
    /* All bands should be at 0 dB gain (neutral defaults) */
    for (int i = 0; i < AUDIO_DSP_BAND_COUNT; i++) {
        assert(fabsf(dsp.bands[i].gain_db) < 0.01f);
    }

    /* Test 8: Set band with clamping */
    audio_dsp_set_band(&dsp, AUDIO_DSP_BAND_MID, 1000.0f, 6.0f, 1.0f);
    assert(fabsf(dsp.bands[AUDIO_DSP_BAND_MID].freq_hz - 1000.0f) < 0.01f);
    assert(fabsf(dsp.bands[AUDIO_DSP_BAND_MID].gain_db - 6.0f) < 0.01f);

    /* Test 9: Band clamping */
    audio_dsp_set_band(&dsp, AUDIO_DSP_BAND_MID, 50000.0f, 20.0f, 20.0f);
    assert(dsp.bands[AUDIO_DSP_BAND_MID].freq_hz == 20000.0f);
    assert(dsp.bands[AUDIO_DSP_BAND_MID].gain_db == 12.0f);
    assert(dsp.bands[AUDIO_DSP_BAND_MID].q == 10.0f);

    /* Test 10: Invalid preset */
    assert(!audio_dsp_set_preset(&dsp, (audio_dsp_preset_id_t)99));

    /* Test 11: NULL safety */
    audio_dsp_init(NULL);
    assert(!audio_dsp_set_preset(NULL, AUDIO_DSP_PRESET_WARM));
    assert(audio_dsp_next_preset(NULL) == AUDIO_DSP_PRESET_FLAT);
    assert(audio_dsp_preset_name((audio_dsp_preset_id_t)99) == NULL);
    assert(audio_dsp_get_plan(NULL) == NULL);
    assert(audio_dsp_get_band(NULL, AUDIO_DSP_BAND_MID) == NULL);
    assert(!audio_dsp_build(NULL, 48000.0f));

    printf("test_audio_dsp: PASS\n");
    return 0;
}
