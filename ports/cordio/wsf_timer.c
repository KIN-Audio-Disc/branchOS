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

#include "wsf_platform.h"

#define AP510_MS_TO_WSF_TICKS(ms) (((ms) + WSF_MS_PER_TICK - 1U) / WSF_MS_PER_TICK)
#define AP510_SEC_TO_WSF_TICKS(sec) ((1000U / WSF_MS_PER_TICK) * (sec))

wsfQueue_t wsfTimerTimerQueue;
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

void WsfTimerInit(void) {
    WSF_QUEUE_INIT(&wsfTimerTimerQueue);
    /*
     * Anchor to the current time rather than zero. The kernel tick is already
     * running by the time BLE initialises, so starting from zero would make the
     * first WsfTimerUpdateTicks() believe the entire uptime had elapsed and
     * expire every pending timer at once.
     */
    s_last_update_ms = wsf_platform_now_ms();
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
    const uint32_t now = wsf_platform_now_ms();
    /* Unsigned subtraction, so a wrap of the platform clock is handled without
     * a special case. */
    const uint32_t elapsed_ms = now - s_last_update_ms;
    const wsfTimerTicks_t elapsed_ticks = elapsed_ms / WSF_MS_PER_TICK;
    if (elapsed_ticks != 0U) {
        s_last_update_ms += elapsed_ticks * WSF_MS_PER_TICK;
        WsfTimerUpdate(elapsed_ticks);
    }
}
