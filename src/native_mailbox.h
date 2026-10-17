/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_NATIVE_MAILBOX_H
#define AP510_NATIVE_MAILBOX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NATIVE_MAILBOX_CAPACITY 32U

typedef enum {
    NATIVE_EVENT_NONE = 0,
    NATIVE_EVENT_I2S_HALF,
    NATIVE_EVENT_I2S_FULL,
    NATIVE_EVENT_PDM_HALF,
    NATIVE_EVENT_PDM_FULL,
    NATIVE_EVENT_USB_RX,
    NATIVE_EVENT_USB_TX,
} native_event_type_t;

typedef struct {
    native_event_type_t type;
    uint8_t channel;
    uint16_t frames;
    uintptr_t buffer;
    uint32_t timestamp;
} native_event_t;

typedef struct {
    volatile native_event_t events[NATIVE_MAILBOX_CAPACITY];
    volatile uint32_t write_index;
    volatile uint32_t read_index;
    volatile uint32_t dropped;
} native_mailbox_t;

void native_mailbox_init(native_mailbox_t *mailbox);
/*
 * Single-producer requirement: at most one ISR may call push_from_isr. The
 * write_index check-and-bump is not atomic across producers, so concurrent
 * callers can lose events or corrupt the ring. A second producer needs a
 * protocol change (e.g. a lock or per-producer queues), not another call site.
 */
bool native_mailbox_push_from_isr(native_mailbox_t *mailbox, const native_event_t *event);
bool native_mailbox_pop(native_mailbox_t *mailbox, native_event_t *event);
size_t native_mailbox_pending(const native_mailbox_t *mailbox);
uint32_t native_mailbox_dropped(const native_mailbox_t *mailbox);

#endif
