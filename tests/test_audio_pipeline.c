/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "aic3204_djm_eq.h"
#include "aic3204_peq.h"
#include "audio_service.h"

int main(void) {
    /* Test 1: audio_service init */
    audio_service_t svc;
    audio_service_init(&svc);
    assert(svc.i2s_dma_events == 0);
    assert(svc.pdm_dma_events == 0);
    assert(svc.usb_events == 0);
    assert(!audio_service_hardware_ready(&svc));

    /* Test 2: PEQ flat produces unity biquads */
    aic3204_peq_t eq = {0};
    eq.band_count = 0;
    aic3204_peq_plan_t plan;
    aic3204_status_t st = aic3204_peq_build(48000.0f, &eq, &plan);
    assert(st == AIC3204_OK);
    for (unsigned int i = 0; i < AIC3204_PEQ_MAX_BANDS; i++) {
        assert(plan.biquads[i].n0 == 8388607);
        assert(plan.biquads[i].n1 == 0);
        assert(plan.biquads[i].n2 == 0);
    }

    /* Test 3: PEQ warm preset (low shelf +3 dB at 300 Hz) */
    eq.band_count = 1;
    eq.bands[0].type = AIC3204_PEQ_BAND_LOW_SHELF;
    eq.bands[0].freq_hz = 300.0f;
    eq.bands[0].gain_db = 3.0f;
    eq.bands[0].q = 0.7f;
    eq.bands[0].slope = 1.0f;
    st = aic3204_peq_build(48000.0f, &eq, &plan);
    assert(st == AIC3204_OK);
    /* Low shelf should produce non-unity biquads */
    assert(plan.biquads[0].n0 != 8388607 || plan.biquads[0].d1 != 0);
    assert(plan.makeup_gain_db >= 0.0f);

    /* Test 4: DJM EQ flat */
    aic3204_djm_eq_t djm = AIC3204_DJM_EQ_FLAT;
    aic3204_djm_eq_plan_t djm_plan;
    st = aic3204_djm_eq_build(48000.0f, &djm, &djm_plan);
    assert(st == AIC3204_OK);
    for (int i = 0; i < 3; i++) {
        assert(djm_plan.biquads[i].n0 == 8388607);
    }

    /* Test 5: DJM EQ with gains */
    djm.low_db = -6.0f;
    djm.mid_db = 3.0f;
    djm.high_db = -3.0f;
    st = aic3204_djm_eq_build(48000.0f, &djm, &djm_plan);
    assert(st == AIC3204_OK);
    /* At least one band should differ from unity */
    int changed = 0;
    for (int i = 0; i < 3; i++) {
        if (djm_plan.biquads[i].n0 != 8388607)
            changed++;
    }
    assert(changed > 0);

    /* Test 6: Event processing */
    native_event_t ev = {.type = NATIVE_EVENT_I2S_HALF};
    audio_service_process_native_event(&svc, &ev);
    assert(svc.i2s_dma_events == 1);
    ev.type = NATIVE_EVENT_I2S_FULL;
    audio_service_process_native_event(&svc, &ev);
    assert(svc.i2s_dma_events == 2);
    ev.type = NATIVE_EVENT_PDM_HALF;
    audio_service_process_native_event(&svc, &ev);
    assert(svc.pdm_dma_events == 1);

    printf("test_audio_pipeline: PASS\n");
    return 0;
}
