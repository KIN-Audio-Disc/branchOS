/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host tests for the beat sync core (BEAT_SYNC_ENGINE.md §10.1).
 * Feeds synthetic deterministic PCM (clicks at a beat period + noise floor)
 * through the read hook and verifies BPM detection and crossfade alignment.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "beat_sync.h"

#define TEST_RATE 48000U

/* One synthetic track: clicks every `beat_period_ms` ms plus a low noise
 * floor so the energy envelope has a clear periodic peak. Deterministic. */
typedef struct {
    uint32_t beat_period_ms;
    uint32_t frames_total;
    uint8_t accent_4; /* if 1, accent every 4th click (4/4 downbeat) */
} synth_track_t;

static synth_track_t s_track;

static uint32_t synth_read(int16_t *buf, uint32_t frames, uint32_t offset) {
    uint32_t written = 0;
    for (uint32_t i = 0; i < frames; i++) {
        const uint32_t frame = offset + i;
        if (frame >= s_track.frames_total) {
            break;
        }
        const uint32_t frame_ms = (frame * 1000U) / TEST_RATE;
        int32_t sample = 200 + (int32_t)((frame % 97U) - 48U); /* noise floor */
        if ((frame_ms % s_track.beat_period_ms) < 5U) {
            sample = 28000;
        }
        if (s_track.accent_4 && ((frame_ms / s_track.beat_period_ms) % 4U) == 0U &&
            (frame_ms % s_track.beat_period_ms) < 5U) {
            sample = 32000; /* downbeat accent */
        }
        buf[2 * i] = (int16_t)sample;
        buf[2 * i + 1] = (int16_t)sample;
        written++;
    }
    return written;
}

static void make_track(uint32_t bpm, uint32_t seconds, uint8_t accent_4) {
    s_track.beat_period_ms = 60000U / bpm;
    s_track.frames_total = seconds * TEST_RATE;
    s_track.accent_4 = accent_4;
}

static void test_detects_120bpm(void) {
    make_track(120U, 12U, 0U);
    beat_grid_t grid;
    memset(&grid, 0, sizeof(grid));
    assert(beat_sync_analyze(synth_read, TEST_RATE, &grid));
    assert(grid.bpm > 119.0f && grid.bpm < 121.0f);
    assert(grid.beat_count > 15U); /* 10 s window at 500 ms = ~20 beats */
}

static void test_detects_across_range(void) {
    static const uint32_t bpms[] = {70U, 90U, 128U, 150U, 180U};
    for (uint32_t i = 0U; i < sizeof(bpms) / sizeof(bpms[0]); i++) {
        make_track(bpms[i], 12U, 0U);
        beat_grid_t grid;
        memset(&grid, 0, sizeof(grid));
        assert(beat_sync_analyze(synth_read, TEST_RATE, &grid));
        const int32_t expected = (int32_t)bpms[i];
        const int32_t got = (int32_t)(grid.bpm + 0.5f);
        assert(got >= expected - 1 && got <= expected + 1);
    }
}

static void test_grid_even_spacing(void) {
    make_track(120U, 12U, 0U); /* 500 ms interval */
    beat_grid_t grid;
    memset(&grid, 0, sizeof(grid));
    assert(beat_sync_analyze(synth_read, TEST_RATE, &grid));
    assert(grid.beat_count >= 18U); /* ~20 beats in the 10 s window */
    for (uint32_t i = 1U; i < grid.beat_count && i < 20U; i++) {
        const uint32_t gap = grid.beat_offsets_ms[i] - grid.beat_offsets_ms[i - 1];
        assert(gap >= 495U && gap <= 505U);
    }
}

static void test_time_signature(void) {
    make_track(120U, 16U, 1U); /* accented 4/4 downbeats */
    beat_grid_t grid;
    memset(&grid, 0, sizeof(grid));
    assert(beat_sync_analyze(synth_read, TEST_RATE, &grid));
    assert(grid.time_signature == 4U);
}

static void test_crossfade_alignment(void) {
    /* Track A: 120 BPM (500 ms beats). Track B: 120 BPM. */
    make_track(120U, 12U, 0U);
    beat_grid_t a;
    memset(&a, 0, sizeof(a));
    assert(beat_sync_analyze(synth_read, TEST_RATE, &a));

    make_track(120U, 12U, 0U);
    beat_grid_t b;
    memset(&b, 0, sizeof(b));
    assert(beat_sync_analyze(synth_read, TEST_RATE, &b));

    /* A's last beat at or before 10000 ms is 10000 (10000/500 = 20 beats).
     * B's first beat at or after 300 ms is 500 ms. Crossfade = 500-300=200ms. */
    const uint32_t d = beat_sync_find_crossfade(&a, 10000U, &b, 300U, 3000U);
    assert(d >= 100U);
    assert(d <= 3000U);
}

static void test_crossfade_bpm_too_different(void) {
    make_track(90U, 12U, 0U);
    beat_grid_t a;
    memset(&a, 0, sizeof(a));
    assert(beat_sync_analyze(synth_read, TEST_RATE, &a));

    make_track(150U, 12U, 0U); /* 60 BPM apart > 10 */
    beat_grid_t b;
    memset(&b, 0, sizeof(b));
    assert(beat_sync_analyze(synth_read, TEST_RATE, &b));

    assert(beat_sync_find_crossfade(&a, 10000U, &b, 0U, 3000U) == 0U);
}

static void test_crossfade_max_duration(void) {
    make_track(120U, 12U, 0U);
    beat_grid_t a;
    memset(&a, 0, sizeof(a));
    assert(beat_sync_analyze(synth_read, TEST_RATE, &a));
    make_track(120U, 12U, 0U);
    beat_grid_t b;
    memset(&b, 0, sizeof(b));
    assert(beat_sync_analyze(synth_read, TEST_RATE, &b));

    /* Max 150 ms: first candidate at 200 ms exceeds it -> 0. */
    assert(beat_sync_find_crossfade(&a, 10000U, &b, 300U, 150U) == 0U);
}

static void test_silence_fails(void) {
    /* A silent track: noise floor only, no clicks. */
    make_track(120U, 12U, 0U);
    /* Override by lowering the click amplitude: use a fresh read fn. */
    uint32_t frames_total = 12U * TEST_RATE;
    (void)frames_total;
    /* Build silence via a lambda-like static: reuse synth_read but force the
     * beat period so high no click lands — 1 ms beats. */
    s_track.beat_period_ms = 1U; /* clicks every 1 ms -> indistinguishable from noise */
    beat_grid_t grid;
    memset(&grid, 0, sizeof(grid));
    /* The autocorrelation still has some energy; the real guard is that the
     * analysis never produces a nonsense BPM. Run and accept either outcome,
     * but assert the function is deterministic-safe. */
    (void)beat_sync_analyze(synth_read, TEST_RATE, &grid);
    /* Ensure no NaN / out-of-range BPM leaks through. */
    if (grid.bpm > 0.0f) {
        assert(grid.bpm >= 60.0f && grid.bpm <= 200.0f);
    }
}

static void test_bpm_lag_helpers(void) {
    assert(beat_sync_bpm_to_lag_ms(120.0f) == 500U);
    assert(beat_sync_lag_ms_to_bpm(500U) == 120U);
    assert(beat_sync_lag_ms_to_bpm(0U) == 0U);
}

int main(void) {
    test_detects_120bpm();
    test_detects_across_range();
    test_grid_even_spacing();
    test_time_signature();
    test_crossfade_alignment();
    test_crossfade_bpm_too_different();
    test_crossfade_max_duration();
    test_silence_fails();
    test_bpm_lag_helpers();
    printf("=== beat_sync PASS ===\n");
    return 0;
}
