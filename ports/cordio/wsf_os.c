/* SPDX-License-Identifier: BSD-3-Clause */
/* Cooperative Cordio WSF scheduler port for Apollo510L. */

#include <string.h>

/* Cordio headers are not self-contained; types must be included first. */
// clang-format off
#include "wsf_types.h"
#include "am_mcu_apollo.h"
#include "wsf_assert.h"
#include "wsf_buf.h"
#include "wsf_cs.h"
#include "wsf_msg.h"
#include "wsf_os.h"
#include "wsf_queue.h"
#include "wsf_timer.h"
#include "wsf_trace.h"
// clang-format on

#ifndef WSF_MAX_HANDLERS
#define WSF_MAX_HANDLERS 12
#endif

typedef struct {
    wsfEventHandler_t handlers[WSF_MAX_HANDLERS];
    wsfEventMask_t handler_events[WSF_MAX_HANDLERS];
    wsfQueue_t messages;
    wsfTaskEvent_t events;
    uint8_t handler_count;
} ap510_wsf_state_t;

uint8_t csNesting;
static uint32_t s_saved_primask;
static ap510_wsf_state_t s_wsf;

void WsfCsEnter(void) {
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    if (csNesting == 0U) {
        s_saved_primask = primask;
    }
    WSF_ASSERT(csNesting != UINT8_MAX);
    csNesting++;
}

void WsfCsExit(void) {
    WSF_ASSERT(csNesting != 0U);
    csNesting--;
    if ((csNesting == 0U) && (s_saved_primask == 0U)) {
        __enable_irq();
    }
}

void WsfTaskLock(void) {
    WsfCsEnter();
}

void WsfTaskUnlock(void) {
    WsfCsExit();
}

void WsfSetEvent(wsfHandlerId_t handler_id, wsfEventMask_t event) {
    WSF_ASSERT(WSF_HANDLER_FROM_ID(handler_id) < WSF_MAX_HANDLERS);
    WSF_CS_INIT(cs);
    WSF_CS_ENTER(cs);
    s_wsf.handler_events[WSF_HANDLER_FROM_ID(handler_id)] |= event;
    s_wsf.events |= WSF_HANDLER_EVENT;
    WSF_CS_EXIT(cs);
}

void WsfTaskSetReady(wsfHandlerId_t handler_id, wsfTaskEvent_t event) {
    (void)handler_id;
    WSF_CS_INIT(cs);
    WSF_CS_ENTER(cs);
    s_wsf.events |= event;
    WSF_CS_EXIT(cs);
}

wsfQueue_t *WsfTaskMsgQueue(wsfHandlerId_t handler_id) {
    (void)handler_id;
    return &s_wsf.messages;
}

wsfHandlerId_t WsfOsSetNextHandler(wsfEventHandler_t handler) {
    const wsfHandlerId_t id = s_wsf.handler_count++;
    WSF_ASSERT(id < WSF_MAX_HANDLERS);
    s_wsf.handlers[id] = handler;
    return id;
}

bool_t wsfOsReadyToSleep(void) {
    return s_wsf.events == 0U;
}

void WsfOsInit(void) {
    memset(&s_wsf, 0, sizeof(s_wsf));
    csNesting = 0U;
    s_saved_primask = 0U;
}

void wsfOsDispatcher(void) {
    WsfTimerUpdateTicks();

    for (;;) {
        wsfTaskEvent_t events;
        WSF_CS_INIT(cs);
        WSF_CS_ENTER(cs);
        events = s_wsf.events;
        s_wsf.events = 0U;
        WSF_CS_EXIT(cs);

        if (events == 0U) {
            break;
        }

        if ((events & WSF_MSG_QUEUE_EVENT) != 0U) {
            void *message;
            wsfHandlerId_t id;
            while ((message = WsfMsgDeq(&s_wsf.messages, &id)) != NULL) {
                WSF_ASSERT((id < WSF_MAX_HANDLERS) && (s_wsf.handlers[id] != NULL));
                s_wsf.handlers[id](0U, message);
                WsfMsgFree(message);
            }
        }

        if ((events & WSF_TIMER_EVENT) != 0U) {
            wsfTimer_t *timer;
            while ((timer = WsfTimerServiceExpired(0U)) != NULL) {
                WSF_ASSERT((timer->handlerId < WSF_MAX_HANDLERS) &&
                           (s_wsf.handlers[timer->handlerId] != NULL));
                s_wsf.handlers[timer->handlerId](0U, &timer->msg);
            }
        }

        if ((events & WSF_HANDLER_EVENT) != 0U) {
            for (uint8_t id = 0U; id < WSF_MAX_HANDLERS; ++id) {
                wsfEventMask_t handler_events;
                WSF_CS_ENTER(cs);
                handler_events = s_wsf.handler_events[id];
                s_wsf.handler_events[id] = 0U;
                WSF_CS_EXIT(cs);
                if ((handler_events != 0U) && (s_wsf.handlers[id] != NULL)) {
                    s_wsf.handlers[id](handler_events, NULL);
                }
            }
        }
    }

    WsfTimerUpdateTicks();
}
