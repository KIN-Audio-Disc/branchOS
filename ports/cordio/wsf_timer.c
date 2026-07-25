/* SPDX-License-Identifier: BSD-3-Clause */
/* SysTick-backed timer service for the cooperative Apollo510L WSF port. */

/* Cordio headers are not self-contained; types must be included first. */
// clang-format off
#include "wsf_types.h"
#include "am_mcu_apollo.h"
#include "wsf_assert.h"
#include "wsf_os.h"
#include "wsf_queue.h"
#include "wsf_trace.h"
#include "wsf_timer.h"
// clang-format on

#define AP510_MS_TO_WSF_TICKS(ms) (((ms) + WSF_MS_PER_TICK - 1U) / WSF_MS_PER_TICK)
#define AP510_SEC_TO_WSF_TICKS(sec) ((1000U / WSF_MS_PER_TICK) * (sec))

wsfQueue_t wsfTimerTimerQueue;
static volatile uint32_t s_milliseconds;
static uint32_t s_last_update_ms;

static void remove_timer(wsfTimer_t *timer) {
    wsfTimer_t *previous = NULL;
    wsfTimer_t *current = (wsfTimer_t *)wsfTimerTimerQueue.pHead;
    while ((current != NULL) && (current != timer)) {
        previous = current;
        current = current->pNext;
    }
    if (current != NULL) {
        WsfQueueRemove(&wsfTimerTimerQueue, timer, previous);
        timer->isStarted = FALSE;
    }
}

static void insert_timer(wsfTimer_t *timer, wsfTimerTicks_t ticks) {
    wsfTimer_t *previous = NULL;
    wsfTimer_t *current;
    WsfTaskLock();
    if (timer->isStarted) {
        remove_timer(timer);
    }
    timer->isStarted = TRUE;
    timer->ticks = ticks;
    current = (wsfTimer_t *)wsfTimerTimerQueue.pHead;
    while ((current != NULL) && (timer->ticks >= current->ticks)) {
        previous = current;
        current = current->pNext;
    }
    WsfQueueInsert(&wsfTimerTimerQueue, timer, previous);
    WsfTaskUnlock();
}

void SysTick_Handler(void) {
    s_milliseconds++;
}

void WsfTimerInit(void) {
    WSF_QUEUE_INIT(&wsfTimerTimerQueue);
    s_milliseconds = 0U;
    s_last_update_ms = 0U;
    /* Keep the SysTick_Config() call out of WSF_ASSERT(): the macro expands to
     * nothing whenever WSF_ASSERT_ENABLED is FALSE, which is every non-debug
     * build, and it would take the call with it. SysTick would then never
     * start and no WSF timer would ever expire. */
    const uint32_t systick_status = SysTick_Config(SystemCoreClock / 1000U);
    WSF_ASSERT(systick_status == 0U);
    (void)systick_status;
}

void WsfTimerStartSec(wsfTimer_t *timer, wsfTimerTicks_t seconds) {
    insert_timer(timer, AP510_SEC_TO_WSF_TICKS(seconds));
}

void WsfTimerStartMs(wsfTimer_t *timer, wsfTimerTicks_t milliseconds) {
    insert_timer(timer, AP510_MS_TO_WSF_TICKS(milliseconds));
}

void WsfTimerStop(wsfTimer_t *timer) {
    WsfTaskLock();
    remove_timer(timer);
    WsfTaskUnlock();
}

void WsfTimerUpdate(wsfTimerTicks_t ticks) {
    WsfTaskLock();
    for (wsfTimer_t *timer = (wsfTimer_t *)wsfTimerTimerQueue.pHead; timer != NULL;
         timer = timer->pNext) {
        if (timer->ticks > ticks) {
            timer->ticks -= ticks;
        } else {
            timer->ticks = 0U;
            WsfTaskSetReady(timer->handlerId, WSF_TIMER_EVENT);
        }
    }
    WsfTaskUnlock();
}

wsfTimerTicks_t WsfTimerNextExpiration(bool_t *running) {
    wsfTimerTicks_t ticks;
    WsfTaskLock();
    if (wsfTimerTimerQueue.pHead == NULL) {
        *running = FALSE;
        ticks = 0U;
    } else {
        *running = TRUE;
        ticks = ((wsfTimer_t *)wsfTimerTimerQueue.pHead)->ticks;
    }
    WsfTaskUnlock();
    return ticks;
}

wsfTimer_t *WsfTimerServiceExpired(wsfTaskId_t task_id) {
    (void)task_id;
    WsfTaskLock();
    wsfTimer_t *timer = (wsfTimer_t *)wsfTimerTimerQueue.pHead;
    if ((timer == NULL) || (timer->ticks != 0U)) {
        WsfTaskUnlock();
        return NULL;
    }
    WsfQueueRemove(&wsfTimerTimerQueue, timer, NULL);
    timer->isStarted = FALSE;
    WsfTaskUnlock();
    return timer;
}

void WsfTimerUpdateTicks(void) {
    const uint32_t now = s_milliseconds;
    const uint32_t elapsed_ms = now - s_last_update_ms;
    const wsfTimerTicks_t elapsed_ticks = elapsed_ms / WSF_MS_PER_TICK;
    if (elapsed_ticks != 0U) {
        s_last_update_ms += elapsed_ticks * WSF_MS_PER_TICK;
        WsfTimerUpdate(elapsed_ticks);
    }
}
