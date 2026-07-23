/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include <stdint.h>
#include <string.h>

// Cordio headers require their platform types first.
// clang-format off
#include "wsf_types.h"
#include "wsf_timer.h"
// clang-format on

void SysTick_Handler(void);

uint32_t SystemCoreClock = 96000000U;
static unsigned int s_lock_depth;
static unsigned int s_ready_count;
static wsfTaskEvent_t s_ready_events;

uint32_t SysTick_Config(uint32_t ticks) {
    assert(ticks == 96000U);
    return 0U;
}

void WsfCsEnter(void) {
    s_lock_depth++;
}

void WsfCsExit(void) {
    assert(s_lock_depth != 0U);
    s_lock_depth--;
}

void WsfTaskLock(void) {
    WsfCsEnter();
}

void WsfTaskUnlock(void) {
    WsfCsExit();
}

void WsfTaskSetReady(wsfHandlerId_t handler_id, wsfTaskEvent_t event) {
    (void)handler_id;
    s_ready_count++;
    s_ready_events |= event;
}

static void reset_fixture(void) {
    s_lock_depth = 0U;
    s_ready_count = 0U;
    s_ready_events = 0U;
    WsfTimerInit();
}

static void test_empty_queue(void) {
    bool_t running = TRUE;
    reset_fixture();
    assert(WsfTimerNextExpiration(&running) == 0U);
    assert(running == FALSE);
    assert(WsfTimerServiceExpired(0U) == NULL);
}

static void test_ordering_rounding_and_expiration(void) {
    wsfTimer_t fast;
    wsfTimer_t slow;
    bool_t running = FALSE;
    memset(&fast, 0, sizeof(fast));
    memset(&slow, 0, sizeof(slow));
    fast.handlerId = 1U;
    slow.handlerId = 2U;
    reset_fixture();

    WsfTimerStartMs(&slow, 25U);
    WsfTimerStartMs(&fast, 1U);
    assert(fast.isStarted == TRUE);
    assert(slow.isStarted == TRUE);
    assert(WsfTimerNextExpiration(&running) == 1U);
    assert(running == TRUE);

    WsfTimerUpdate(1U);
    assert(s_ready_count == 1U);
    assert((s_ready_events & WSF_TIMER_EVENT) != 0U);
    assert(WsfTimerServiceExpired(0U) == &fast);
    assert(fast.isStarted == FALSE);
    assert(WsfTimerNextExpiration(&running) == 2U);

    WsfTimerUpdate(99U);
    assert(WsfTimerServiceExpired(0U) == &slow);
    assert(WsfTimerServiceExpired(0U) == NULL);
}

static void test_restart_and_stop(void) {
    wsfTimer_t timer;
    bool_t running = FALSE;
    memset(&timer, 0, sizeof(timer));
    reset_fixture();

    WsfTimerStop(&timer);
    WsfTimerStartSec(&timer, 2U);
    assert(WsfTimerNextExpiration(&running) == 200U);
    WsfTimerStartMs(&timer, 50U);
    assert(WsfTimerNextExpiration(&running) == 5U);
    WsfTimerStop(&timer);
    assert(timer.isStarted == FALSE);
    assert(WsfTimerNextExpiration(&running) == 0U);
    assert(running == FALSE);
}

static void test_systick_accumulation(void) {
    wsfTimer_t timer;
    memset(&timer, 0, sizeof(timer));
    reset_fixture();
    WsfTimerStartMs(&timer, 10U);

    for (unsigned int tick = 0U; tick < 9U; ++tick) {
        SysTick_Handler();
    }
    WsfTimerUpdateTicks();
    assert(s_ready_count == 0U);
    SysTick_Handler();
    WsfTimerUpdateTicks();
    assert(s_ready_count == 1U);
    assert(WsfTimerServiceExpired(0U) == &timer);
}

int main(void) {
    test_empty_queue();
    test_ordering_rounding_and_expiration();
    test_restart_and_stop();
    test_systick_accumulation();
    assert(s_lock_depth == 0U);
    return 0;
}
