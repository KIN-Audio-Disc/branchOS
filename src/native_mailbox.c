/* SPDX-License-Identifier: BSD-3-Clause */
#include "native_mailbox.h"

#include <string.h>

#if (NATIVE_MAILBOX_CAPACITY == 0) ||                                                              \
    ((NATIVE_MAILBOX_CAPACITY & (NATIVE_MAILBOX_CAPACITY - 1U)) != 0)
#error "NATIVE_MAILBOX_CAPACITY must be a power of two"
#endif

static void mailbox_barrier(void) {
#if defined(__arm__)
    __asm volatile("dmb" ::: "memory");
#else
    __asm volatile("" ::: "memory");
#endif
}

void native_mailbox_init(native_mailbox_t *mailbox) {
    if (mailbox != NULL) {
        memset(mailbox, 0, sizeof(*mailbox));
    }
}

bool native_mailbox_push_from_isr(native_mailbox_t *mailbox, const native_event_t *event) {
    if (mailbox == NULL || event == NULL) {
        return false;
    }

    const uint32_t write_index = mailbox->write_index;
    if ((write_index - mailbox->read_index) >= NATIVE_MAILBOX_CAPACITY) {
        ++mailbox->dropped;
        return false;
    }

    mailbox->events[write_index & (NATIVE_MAILBOX_CAPACITY - 1U)] = *event;
    mailbox_barrier();
    mailbox->write_index = write_index + 1U;
    return true;
}

bool native_mailbox_pop(native_mailbox_t *mailbox, native_event_t *event) {
    if (mailbox == NULL || event == NULL) {
        return false;
    }

    const uint32_t read_index = mailbox->read_index;
    if (read_index == mailbox->write_index) {
        return false;
    }

    *event = mailbox->events[read_index & (NATIVE_MAILBOX_CAPACITY - 1U)];
    mailbox_barrier();
    mailbox->read_index = read_index + 1U;
    return true;
}

size_t native_mailbox_pending(const native_mailbox_t *mailbox) {
    if (mailbox == NULL) {
        return 0;
    }
    return (size_t)(mailbox->write_index - mailbox->read_index);
}

uint32_t native_mailbox_dropped(const native_mailbox_t *mailbox) {
    return mailbox == NULL ? 0U : mailbox->dropped;
}
