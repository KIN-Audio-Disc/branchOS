/* SPDX-License-Identifier: BSD-3-Clause */
#include "beat_sync.h"

#include <string.h>

#define BEAT_SYNC_ANALYSIS_RATE 1000U /* envelope samples per second */
#define BEAT_SYNC_ANALYSIS_SECONDS 10U
#define BEAT_SYNC_ENV_MAX (BEAT_SYNC_ANALYSIS_RATE * BEAT_SYNC_ANALYSIS_SECONDS)
#define BEAT_SYNC_MIN_BPM 60U
#define BEAT_SYNC_MAX_BPM 200U
#define BEAT_SYNC_MIN_CROSSFADE_MS 100U

/*
 * Static analysis workspace, reused across calls (one analysis at a time).
 * env holds the ~1 kHz energy envelope (~40 KB); autocorrelation is computed
 * in-place over env to bound RAM far below the 176 KB budget in the spec.
 */
static float s_env[BEAT_SYNC_ENV_MAX];

uint32_t beat_sync_bpm_to_lag_ms(float bpm) {
    if (bpm <= 0.0f) {
        return 0U;
    }
    return (uint32_t)(60000.0f / bpm + 0.5f);
}

uint32_t beat_sync_lag_ms_to_bpm(uint32_t lag_ms) {
    if (lag_ms == 0U) {
        return 0U;
    }
    return (60000U + lag_ms / 2U) / lag_ms;
}

/*
 * Compute the ~1 kHz mono energy envelope of the first ~10 s of `read_fn`
 * output. Each envelope sample is the mean squared magnitude over one
 * ~1 ms block, so it peaks on transients (drum hits / onsets).
 * Returns the number of envelope samples, or 0 on failure.
 */
static uint32_t build_envelope(beat_sync_read_fn read_fn, uint32_t sample_rate) {
    if (read_fn == NULL || sample_rate < 8000U) {
        return 0U;
    }
    const uint32_t decim = sample_rate / BEAT_SYNC_ANALYSIS_RATE;
    if (decim == 0U) {
        return 0U;
    }
    uint32_t count = 0U;
    int16_t frame[2];
    uint32_t offset = 0U;
    int16_t block[512]; /* decim block buffer, bounded by max 48 kHz/1 kHz */

    while (count < BEAT_SYNC_ENV_MAX) {
        /* Read one decimation block: decim interleaved stereo frames. */
        const uint32_t need = decim;
        uint32_t got = 0U;
        while (got < need) {
            const uint32_t chunk = (need - got < 256U) ? (need - got) : 256U;
            uint32_t n = read_fn(block, chunk, offset);
            if (n == 0U) {
                break;
            }
            for (uint32_t i = 0U; i < n; i++) {
                frame[0] = block[2 * i];
                frame[1] = block[2 * i + 1];
                const float l = (float)frame[0] / 32768.0f;
                const float r = (float)frame[1] / 32768.0f;
                s_env[count] += l * l + r * r;
                offset++;
            }
            got += n;
            if (n < chunk) {
                break;
            }
        }
        if (got == 0U) {
            break; /* EOF */
        }
        s_env[count] /= (float)got;
        count++;
        if (got < need) {
            break; /* EOF mid-block */
        }
    }
    return count;
}

/* Autocorrelation at one lag: sum of env[k]*env[k+lag] over valid k. */
static float autocorr_at_lag(const float *env, uint32_t n, uint32_t lag) {
    float sum = 0.0f;
    for (uint32_t k = 0U; k + lag < n; k++) {
        sum += env[k] * env[k + lag];
    }
    return sum;
}

/* Parabolic peak refinement between (i-1, i, i+1). Returns sub-sample peak. */
static float refine_peak(const float *env, uint32_t n, uint32_t center) {
    if (center == 0U || center + 1U >= n) {
        return (float)center;
    }
    const float y0 = autocorr_at_lag(env, n, center - 1U);
    const float y1 = autocorr_at_lag(env, n, center);
    const float y2 = autocorr_at_lag(env, n, center + 1U);
    const float denom = y0 - 2.0f * y1 + y2;
    if (denom == 0.0f) {
        return (float)center;
    }
    const float delta = 0.5f * (y0 - y2) / denom;
    return (float)center + delta;
}

bool beat_sync_analyze(beat_sync_read_fn read_fn, uint32_t sample_rate,
                       beat_grid_t *grid_out) {
    if (grid_out == NULL) {
        return false;
    }
    memset(grid_out, 0, sizeof(*grid_out));
    memset(s_env, 0, sizeof(s_env));

    const uint32_t n = build_envelope(read_fn, sample_rate);
    if (n < BEAT_SYNC_ANALYSIS_RATE * 2U) {
        return false; /* not enough audio (< 2 s) */
    }

    /* Lag range in envelope samples for 60-200 BPM at 1 kHz. */
    const uint32_t lag_min = BEAT_SYNC_ANALYSIS_RATE * 60U / BEAT_SYNC_MAX_BPM; /* 300 */
    const uint32_t lag_max = BEAT_SYNC_ANALYSIS_RATE * 60U / BEAT_SYNC_MIN_BPM; /* 1000 */
    if (lag_max >= n) {
        return false;
    }

    /* Coarse scan for the autocorrelation peak in the BPM range. */
    uint32_t best_lag = lag_min;
    float best_val = -1.0f;
    for (uint32_t lag = lag_min; lag <= lag_max; lag++) {
        const float v = autocorr_at_lag(s_env, n, lag);
        if (v > best_val) {
            best_val = v;
            best_lag = lag;
        }
    }
    if (best_val <= 0.0f) {
        return false; /* silence or degenerate input */
    }

    /* Parabolic refinement. */
    const float refined = refine_peak(s_env, n, best_lag);
    if (refined <= 1.0f) {
        return false;
    }
    const float bpm = (float)(BEAT_SYNC_ANALYSIS_RATE * 60U) / refined;

    /* Double-time / harmonic disambiguation (§3.2): if the half-period
     * candidate has comparable energy, prefer it (the fundamental). */
    const uint32_t half = best_lag / 2U;
    if (half >= lag_min) {
        const float half_val = autocorr_at_lag(s_env, n, half);
        if (half_val > best_val * 0.85f) {
            /* The true BPM is likely the lower one. */
            const float bpm_half = (float)(BEAT_SYNC_ANALYSIS_RATE * 60U) /
                                   (float)half;
            grid_out->bpm = bpm_half;
        } else {
            grid_out->bpm = bpm;
        }
    } else {
        grid_out->bpm = bpm;
    }
    if (grid_out->bpm < BEAT_SYNC_MIN_BPM || grid_out->bpm > BEAT_SYNC_MAX_BPM) {
        return false;
    }

    grid_out->beat_interval_ms = 60000.0f / grid_out->bpm;
    grid_out->first_downbeat_ms = 0U;

    /* Build the beat grid (§4.2 periodic form). Beat count bounded. */
    uint32_t t = 0U;
    uint32_t count = 0U;
    const uint32_t step = (uint32_t)(grid_out->beat_interval_ms + 0.5f);
    while (t < n * 1000U / BEAT_SYNC_ANALYSIS_RATE && count < BEAT_GRID_MAX) {
        grid_out->beat_offsets_ms[count] = t;
        count++;
        t += step;
    }
    grid_out->beat_count = count;

    grid_out->time_signature = beat_grid_detect_time_signature(grid_out);
    return true;
}

uint8_t beat_grid_detect_time_signature(const beat_grid_t *grid) {
    if (grid == NULL || grid->beat_count == 0U) {
        return 0U;
    }
    /* Bar-level period candidates in envelope samples at 1 kHz. */
    const uint32_t beat = (uint32_t)(grid->beat_interval_ms + 0.5f);
    if (beat == 0U) {
        return 4U;
    }
    const uint32_t bar3 = beat * 3U;
    const uint32_t bar4 = beat * 4U;
    /* Use the strongest periodic energy at 3 vs 4 beats. Default to 4/4. */
    const float e3 = (bar3 < BEAT_SYNC_ENV_MAX) ? autocorr_at_lag(s_env, 8000U, bar3) : 0.0f;
    const float e4 = (bar4 < BEAT_SYNC_ENV_MAX) ? autocorr_at_lag(s_env, 8000U, bar4) : 0.0f;
    if (e3 > e4 * 1.5f && e3 > 0.0f) {
        return 3U;
    }
    return 4U;
}

uint32_t beat_sync_find_crossfade(const beat_grid_t *grid_a, uint32_t a_end_ms,
                                  const beat_grid_t *grid_b, uint32_t b_start_ms,
                                  uint32_t max_crossfade_ms) {
    if (grid_a == NULL || grid_b == NULL || max_crossfade_ms < BEAT_SYNC_MIN_CROSSFADE_MS) {
        return 0U;
    }

    /* BPM compatibility (§5.5): >10 BPM apart -> no beat sync. */
    const float diff = grid_a->bpm > grid_b->bpm ? grid_a->bpm - grid_b->bpm
                                                 : grid_b->bpm - grid_a->bpm;
    if (diff > 10.0f) {
        return 0U;
    }

    /* Track A: last downbeat at or before a_end_ms. */
    uint32_t a_exit = 0U;
    for (uint32_t i = 0U; i < grid_a->beat_count; i++) {
        if (grid_a->beat_offsets_ms[i] <= a_end_ms) {
            a_exit = grid_a->beat_offsets_ms[i];
        } else {
            break;
        }
    }

    /* Track B: first downbeat at or after b_start_ms. */
    uint32_t b_entry = UINT32_MAX;
    for (uint32_t i = 0U; i < grid_b->beat_count; i++) {
        if (grid_b->beat_offsets_ms[i] >= b_start_ms) {
            b_entry = grid_b->beat_offsets_ms[i];
            break;
        }
    }
    if (b_entry == UINT32_MAX) {
        return 0U;
    }

    /* Crossfade duration: time from B's first audible downbeat back to the
     * start of the fade-in, i.e. how long B plays before its first beat. */
    const uint32_t d = b_entry - b_start_ms;
    if (d < BEAT_SYNC_MIN_CROSSFADE_MS || d > max_crossfade_ms) {
        return 0U;
    }
    /* Also require the outgoing track to have room to fade out to its exit
     * downbeat within the same window. */
    if (a_end_ms - a_exit > max_crossfade_ms) {
        return 0U;
    }
    return d;
}
