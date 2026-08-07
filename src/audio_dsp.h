/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AUDIO_DSP_H
#define AUDIO_DSP_H

#include <stdbool.h>
#include <stdint.h>

#include "aic3204_peq.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * EQ preset system.
 *
 * Two modes:
 *   - PRESET: one of a small set of named curves (flat/warm/bright).
 *   - ADVANCED: six user-tunable bands, all neutral (0 dB) by default.
 *
 * Every mutation re-derives the AIC3204 PEQ plan via aic3204_peq_build(), so
 * the plan handed to audio_dsp_get_plan() is always coherent with `bands`.
 */

#define AUDIO_DSP_DEFAULT_SAMPLE_RATE_HZ 48000.0f

/* Advanced-band clamp ranges. */
#define AUDIO_DSP_FREQ_MIN_HZ 20.0f
#define AUDIO_DSP_FREQ_MAX_HZ 20000.0f
#define AUDIO_DSP_GAIN_MIN_DB (-12.0f)
#define AUDIO_DSP_GAIN_MAX_DB 12.0f
#define AUDIO_DSP_Q_MIN       0.1f
#define AUDIO_DSP_Q_MAX       10.0f

typedef enum {
    AUDIO_DSP_PRESET_FLAT = 0,
    AUDIO_DSP_PRESET_WARM,
    AUDIO_DSP_PRESET_BRIGHT,
    AUDIO_DSP_PRESET_COUNT,
} audio_dsp_preset_id_t;

typedef enum {
    AUDIO_DSP_BAND_LOW_SHELF = 0,
    AUDIO_DSP_BAND_LOW_MID,
    AUDIO_DSP_BAND_MID,
    AUDIO_DSP_BAND_HIGH_MID,
    AUDIO_DSP_BAND_HIGH_SHELF,
    AUDIO_DSP_BAND_EXTRA,
    AUDIO_DSP_BAND_COUNT,
} audio_dsp_band_id_t;

typedef enum {
    AUDIO_DSP_MODE_PRESET = 0,
    AUDIO_DSP_MODE_ADVANCED,
} audio_dsp_mode_t;

/* One user-facing EQ band. `type` is the AIC3204 filter shape to build. */
typedef struct {
    float freq_hz;
    float gain_db;
    float q;
    aic3204_peq_band_type_t type;
} audio_dsp_band_params_t;

typedef struct {
    audio_dsp_mode_t mode;
    audio_dsp_preset_id_t preset;
    audio_dsp_band_params_t bands[AUDIO_DSP_BAND_COUNT];
    aic3204_peq_plan_t peq_plan;
    bool plan_valid;
} audio_dsp_t;

/* Initialises to the flat preset and builds the (unity) plan. */
void audio_dsp_init(audio_dsp_t *dsp);

/* Selects a named preset; returns false for an invalid id. */
bool audio_dsp_set_preset(audio_dsp_t *dsp, audio_dsp_preset_id_t preset);

/* Cycles to the next preset (wrapping) and returns it. */
audio_dsp_preset_id_t audio_dsp_next_preset(audio_dsp_t *dsp);

/* "Flat" / "Warm" / "Bright"; NULL for an invalid id. */
const char *audio_dsp_preset_name(audio_dsp_preset_id_t preset);

/*
 * Switches to advanced mode. `bands` (optional) seeds the six bands verbatim;
 * NULL restores the neutral defaults (peaking, 0 dB, at
 * 100/500/1000/3000/5000/10000 Hz).
 */
bool audio_dsp_set_advanced(audio_dsp_t *dsp, const audio_dsp_band_params_t *bands);

/* Edits one advanced band, clamping freq/gain/Q to the AUDIO_DSP_* ranges. */
bool audio_dsp_set_band(audio_dsp_t *dsp,
                        audio_dsp_band_id_t band,
                        float freq_hz,
                        float gain_db,
                        float q);

const audio_dsp_band_params_t *audio_dsp_get_band(const audio_dsp_t *dsp,
                                                  audio_dsp_band_id_t band);

/* Re-derives the PEQ plan from `bands` at the given sample rate. */
bool audio_dsp_build(audio_dsp_t *dsp, float sample_rate_hz);

const aic3204_peq_plan_t *audio_dsp_get_plan(const audio_dsp_t *dsp);

audio_dsp_mode_t audio_dsp_get_mode(const audio_dsp_t *dsp);
audio_dsp_preset_id_t audio_dsp_get_preset(const audio_dsp_t *dsp);

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_DSP_H */
