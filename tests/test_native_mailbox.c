/* SPDX-License-Identifier: BSD-3-Clause */
#include <assert.h>
#include <stdint.h>

#include "native_mailbox.h"

int main(void) {
    native_mailbox_t mailbox;
    native_mailbox_init(&mailbox);
    assert(native_mailbox_pending(&mailbox) == 0U);

    for (uint32_t i = 0; i < NATIVE_MAILBOX_CAPACITY; ++i) {
        const native_event_t event = {
            .type = NATIVE_EVENT_I2S_HALF,
            .channel = (uint8_t)i,
            .frames = 128U,
            .buffer = (uintptr_t)(0x20080000U + i * 256U),
            .timestamp = i,
        };
        assert(native_mailbox_push_from_isr(&mailbox, &event));
    }

    const native_event_t overflow = {.type = NATIVE_EVENT_USB_RX};
    assert(!native_mailbox_push_from_isr(&mailbox, &overflow));
    assert(native_mailbox_dropped(&mailbox) == 1U);

    for (uint32_t i = 0; i < NATIVE_MAILBOX_CAPACITY; ++i) {
        native_event_t event;
        assert(native_mailbox_pop(&mailbox, &event));
        assert(event.timestamp == i);
        assert(event.channel == (uint8_t)i);
    }
    assert(native_mailbox_pending(&mailbox) == 0U);
    assert(!native_mailbox_pop(&mailbox, &(native_event_t){0}));
    assert(!native_mailbox_push_from_isr(NULL, &overflow));
    return 0;
}
