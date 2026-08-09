/* SPDX-License-Identifier: BSD-3-Clause */
#include "trim_engine.h"

typedef struct {
    uint32_t start_ms;
    uint32_t end_ms;     /* 0 = play to end of file */
    uint32_t position_ms;
} trim_state_t;

static trim_state_t s_trim;

void trim_set_bounds(uint32_t start_ms, uint32_t end_ms) {
    s_trim.start_ms = start_ms;
    s_trim.end_ms = end_ms;
}

void trim_reset(void) {
    s_trim.start_ms = 0U;
    s_trim.end_ms = 0U;
    s_trim.position_ms = 0U;
}

void trim_set_position(uint32_t position_ms) {
    s_trim.position_ms = position_ms;
}

bool trim_exceeded(void) {
    /* Only meaningful when an end clamp is active. */
    return s_trim.end_ms != 0U && s_trim.position_ms >= s_trim.end_ms;
}

uint32_t trim_clamp(uint32_t position_ms) {
    if (position_ms < s_trim.start_ms) {
        return s_trim.start_ms;
    }
    if (s_trim.end_ms != 0U && position_ms >= s_trim.end_ms) {
        return s_trim.end_ms;
    }
    return position_ms;
}

uint32_t trim_duration(uint32_t track_duration_ms) {
    if (s_trim.end_ms != 0U) {
        return s_trim.end_ms >= s_trim.start_ms ? s_trim.end_ms - s_trim.start_ms : 0U;
    }
    return track_duration_ms >= s_trim.start_ms ? track_duration_ms - s_trim.start_ms
                                                : 0U;
}
