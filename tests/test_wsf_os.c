/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include <stdint.h>

// Cordio headers require their platform types first.
// clang-format off
#include "wsf_types.h"
#include "wsf_cs.h"
#include "wsf_os.h"
#include "wsf_timer.h"
// clang-format on

static uint32_t s_primask;
static unsigned int s_disable_count;
static unsigned int s_enable_count;
static unsigned int s_timer_updates;
static unsigned int s_message_frees;
static void *s_queued_message;
static wsfHandlerId_t s_queued_handler;
static wsfTimer_t *s_expired_timer;
static unsigned int s_handler_calls;
static wsfEventMask_t s_last_event;
static wsfMsgHdr_t *s_last_message;
static wsfHandlerId_t s_handler_id;

uint32_t test_get_primask(void) {
    return s_primask;
}

void test_disable_irq(void) {
    s_disable_count++;
    s_primask = 1U;
}

void test_enable_irq(void) {
    s_enable_count++;
    s_primask = 0U;
}

void WsfTimerUpdateTicks(void) {
    s_timer_updates++;
}

wsfTimer_t *WsfTimerServiceExpired(wsfTaskId_t task_id) {
    (void)task_id;
    wsfTimer_t *timer = s_expired_timer;
    s_expired_timer = NULL;
    return timer;
}

void *WsfMsgDeq(wsfQueue_t *queue, wsfHandlerId_t *handler_id) {
    (void)queue;
    void *message = s_queued_message;
    if (message != NULL) {
        *handler_id = s_queued_handler;
        s_queued_message = NULL;
    }
    return message;
}

void WsfMsgFree(void *message) {
    assert(message != NULL);
    s_message_frees++;
}

static void handler(wsfEventMask_t event, wsfMsgHdr_t *message) {
    s_handler_calls++;
    s_last_event = event;
    s_last_message = message;
}

static void reset_fixture(void) {
    s_primask = 0U;
    s_disable_count = 0U;
    s_enable_count = 0U;
    s_timer_updates = 0U;
    s_message_frees = 0U;
    s_queued_message = NULL;
    s_expired_timer = NULL;
    s_handler_calls = 0U;
    s_last_event = 0U;
    s_last_message = NULL;
    WsfOsInit();
    s_handler_id = WsfOsSetNextHandler(handler);
}

static void test_handler_event(void) {
    reset_fixture();
    assert(wsfOsReadyToSleep() == TRUE);
    WsfSetEvent(s_handler_id, 0x20U);
    assert(wsfOsReadyToSleep() == FALSE);
    wsfOsDispatcher();
    assert(s_handler_calls == 1U);
    assert(s_last_event == 0x20U);
    assert(s_last_message == NULL);
    assert(wsfOsReadyToSleep() == TRUE);
    assert(s_timer_updates == 2U);
}

static void test_message_dispatch(void) {
    wsfMsgHdr_t message = {.param = 7U, .event = 8U, .status = 9U};
    reset_fixture();
    s_queued_message = &message;
    s_queued_handler = s_handler_id;
    WsfTaskSetReady(s_handler_id, WSF_MSG_QUEUE_EVENT);
    wsfOsDispatcher();
    assert(s_handler_calls == 1U);
    assert(s_last_event == 0U);
    assert(s_last_message == &message);
    assert(s_message_frees == 1U);
}

static void test_timer_dispatch(void) {
    wsfTimer_t timer = {.msg = {.param = 3U}, .handlerId = 0U};
    reset_fixture();
    timer.handlerId = s_handler_id;
    s_expired_timer = &timer;
    WsfTaskSetReady(s_handler_id, WSF_TIMER_EVENT);
    wsfOsDispatcher();
    assert(s_handler_calls == 1U);
    assert(s_last_event == 0U);
    assert(s_last_message == &timer.msg);
}

static void test_nested_critical_section_restores_prior_state(void) {
    reset_fixture();
    WsfCsEnter();
    WsfCsEnter();
    WsfCsExit();
    WsfCsExit();
    assert(s_disable_count == 2U);
    assert(s_enable_count == 1U);

    s_primask = 1U;
    WsfCsEnter();
    WsfCsExit();
    assert(s_enable_count == 1U);
}

int main(void) {
    test_handler_event();
    test_message_dispatch();
    test_timer_dispatch();
    test_nested_critical_section_restores_prior_state();
    return 0;
}
