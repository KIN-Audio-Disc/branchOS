/* SPDX-License-Identifier: BSD-3-Clause */
#include "audio_dsp.h"

#include <string.h>

/* Neutral advanced-mode defaults: peaking bands, 0 dB, geometric spread. */
static const float k_default_band_freq[AUDIO_DSP_BAND_COUNT] = {
    100.0f, 500.0f, 1000.0f, 3000.0f, 5000.0f, 10000.0f,
};

static float clampf_band(float value, float lo, float hi)
{
    if (value < lo) {
        return lo;
    }
    if (value > hi) {
        return hi;
    }
    return value;
}

/* Fills `dsp->bands` from the named preset; does not rebuild the plan. */
static void apply_preset(audio_dsp_t *dsp, audio_dsp_preset_id_t preset)
{
    audio_dsp_band_params_t bands[AUDIO_DSP_BAND_COUNT] = {0};

    switch (preset) {
        case AUDIO_DSP_PRESET_FLAT:
            /* All bands stay DISABLED (zero-init). */
            break;
        case AUDIO_DSP_PRESET_WARM:
            bands[AUDIO_DSP_BAND_LOW_SHELF] = (audio_dsp_band_params_t){
                .freq_hz = 300.0f,
                .gain_db = 3.0f,
                .q = 0.7f,
                .type = AIC3204_PEQ_BAND_LOW_SHELF,
            };
            break;
        case AUDIO_DSP_PRESET_BRIGHT:
            bands[AUDIO_DSP_BAND_HIGH_SHELF] = (audio_dsp_band_params_t){
                .freq_hz = 3000.0f,
                .gain_db = 3.0f,
                .q = 0.7f,
                .type = AIC3204_PEQ_BAND_HIGH_SHELF,
            };
            break;
        default:
            break;
    }

    memcpy(dsp->bands, bands, sizeof(dsp->bands));
    dsp->preset = preset;
}

void audio_dsp_init(audio_dsp_t *dsp)
{
    if (dsp == NULL) {
        return;
    }

    memset(dsp, 0, sizeof(*dsp));
    dsp->mode = AUDIO_DSP_MODE_PRESET;
    apply_preset(dsp, AUDIO_DSP_PRESET_FLAT);
    (void)audio_dsp_build(dsp, AUDIO_DSP_DEFAULT_SAMPLE_RATE_HZ);
}

bool audio_dsp_set_preset(audio_dsp_t *dsp, audio_dsp_preset_id_t preset)
{
    if (dsp == NULL || preset >= AUDIO_DSP_PRESET_COUNT) {
        return false;
    }

    dsp->mode = AUDIO_DSP_MODE_PRESET;
    apply_preset(dsp, preset);
    (void)audio_dsp_build(dsp, AUDIO_DSP_DEFAULT_SAMPLE_RATE_HZ);
    return true;
}

audio_dsp_preset_id_t audio_dsp_next_preset(audio_dsp_t *dsp)
{
    if (dsp == NULL) {
        return AUDIO_DSP_PRESET_FLAT;
    }

    const audio_dsp_preset_id_t next =
        (audio_dsp_preset_id_t)(((int)dsp->preset + 1) % AUDIO_DSP_PRESET_COUNT);
    (void)audio_dsp_set_preset(dsp, next);
    return next;
}

const char *audio_dsp_preset_name(audio_dsp_preset_id_t preset)
{
    static const char *const k_names[AUDIO_DSP_PRESET_COUNT] = {
        "Flat",
        "Warm",
        "Bright",
    };

    if (preset >= AUDIO_DSP_PRESET_COUNT) {
        return NULL;
    }
    return k_names[preset];
}

bool audio_dsp_set_advanced(audio_dsp_t *dsp, const audio_dsp_band_params_t *bands)
{
    if (dsp == NULL) {
        return false;
    }

    dsp->mode = AUDIO_DSP_MODE_ADVANCED;

    if (bands != NULL) {
        memcpy(dsp->bands, bands, sizeof(dsp->bands));
    } else {
        for (audio_dsp_band_id_t i = 0; i < AUDIO_DSP_BAND_COUNT; i++) {
            dsp->bands[i] = (audio_dsp_band_params_t){
                .freq_hz = k_default_band_freq[i],
                .gain_db = 0.0f,
                .q = 1.0f,
                .type = AIC3204_PEQ_BAND_PEAK,
            };
        }
    }

    (void)audio_dsp_build(dsp, AUDIO_DSP_DEFAULT_SAMPLE_RATE_HZ);
    return true;
}

bool audio_dsp_set_band(audio_dsp_t *dsp,
                        audio_dsp_band_id_t band,
                        float freq_hz,
                        float gain_db,
                        float q)
{
    if (dsp == NULL || band >= AUDIO_DSP_BAND_COUNT) {
        return false;
    }

    audio_dsp_band_params_t *b = &dsp->bands[band];
    b->freq_hz = clampf_band(freq_hz, AUDIO_DSP_FREQ_MIN_HZ, AUDIO_DSP_FREQ_MAX_HZ);
    b->gain_db = clampf_band(gain_db, AUDIO_DSP_GAIN_MIN_DB, AUDIO_DSP_GAIN_MAX_DB);
    b->q = clampf_band(q, AUDIO_DSP_Q_MIN, AUDIO_DSP_Q_MAX);
    b->type = AIC3204_PEQ_BAND_PEAK;

    (void)audio_dsp_build(dsp, AUDIO_DSP_DEFAULT_SAMPLE_RATE_HZ);
    return true;
}

const audio_dsp_band_params_t *audio_dsp_get_band(const audio_dsp_t *dsp,
                                                  audio_dsp_band_id_t band)
{
    if (dsp == NULL || band >= AUDIO_DSP_BAND_COUNT) {
        return NULL;
    }
    return &dsp->bands[band];
}

bool audio_dsp_build(audio_dsp_t *dsp, float sample_rate_hz)
{
    if (dsp == NULL) {
        return false;
    }

    aic3204_peq_t eq = {0};
    eq.band_count = AUDIO_DSP_BAND_COUNT;

    for (audio_dsp_band_id_t i = 0; i < AUDIO_DSP_BAND_COUNT; i++) {
        eq.bands[i].type = dsp->bands[i].type;
        eq.bands[i].freq_hz = dsp->bands[i].freq_hz;
        eq.bands[i].gain_db = dsp->bands[i].gain_db;
        eq.bands[i].q = dsp->bands[i].q;
        eq.bands[i].slope = 1.0f;
    }

    const aic3204_status_t st = aic3204_peq_build(sample_rate_hz, &eq, &dsp->peq_plan);
    dsp->plan_valid = (st == AIC3204_OK);
    return dsp->plan_valid;
}

const aic3204_peq_plan_t *audio_dsp_get_plan(const audio_dsp_t *dsp)
{
    if (dsp == NULL || !dsp->plan_valid) {
        return NULL;
    }
    return &dsp->peq_plan;
}

audio_dsp_mode_t audio_dsp_get_mode(const audio_dsp_t *dsp)
{
    return (dsp != NULL) ? dsp->mode : AUDIO_DSP_MODE_PRESET;
}

audio_dsp_preset_id_t audio_dsp_get_preset(const audio_dsp_t *dsp)
{
    return (dsp != NULL) ? dsp->preset : AUDIO_DSP_PRESET_FLAT;
}
