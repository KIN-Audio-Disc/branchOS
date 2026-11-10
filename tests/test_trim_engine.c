/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host tests for the trim engine (TRACK_TRANSITIONS.md §3).
 */
#include <assert.h>
#include <stdio.h>

#include "trim_engine.h"

static void test_defaults_full_track(void) {
    trim_reset();
    assert(!trim_exceeded()); /* end_ms == 0, no clamp */
    assert(trim_clamp(1000U) == 1000U);
    assert(trim_duration(180000U) == 180000U);
}

static void test_trim_bounds(void) {
    trim_set_bounds(15000U, 90000U);
    assert(trim_duration(180000U) == 75000U); /* 90s - 15s */
    assert(!trim_exceeded());                 /* position not yet set */
    assert(trim_clamp(0U) == 15000U);         /* before start -> start */
    assert(trim_clamp(15000U) == 15000U);
    assert(trim_clamp(50000U) == 50000U);
    assert(trim_clamp(90000U) == 90000U);
    assert(trim_clamp(200000U) == 90000U); /* past end -> end */
}

static void test_exceed_semantics(void) {
    trim_set_bounds(0U, 5000U);
    trim_set_position(4000U);
    assert(!trim_exceeded());
    trim_set_position(4999U);
    assert(!trim_exceeded());
    trim_set_position(5000U);
    assert(trim_exceeded());
    trim_set_position(9999U);
    assert(trim_exceeded());
}

static void test_end_zero_never_exceeds(void) {
    trim_set_bounds(1000U, 0U); /* open-ended trim */
    trim_set_position(999999U);
    assert(!trim_exceeded());
    assert(trim_duration(60000U) == 59000U); /* 60s - 1s */
}

static void test_repeated_set(void) {
    trim_set_bounds(0U, 1000U);
    trim_set_position(500U);
    assert(!trim_exceeded());
    trim_set_bounds(0U, 2000U); /* re-arm: position now below new end */
    assert(!trim_exceeded());
}

int main(void) {
    test_defaults_full_track();
    test_trim_bounds();
    test_exceed_semantics();
    test_end_zero_never_exceeds();
    test_repeated_set();
    printf("=== trim_engine PASS ===\n");
    return 0;
}
