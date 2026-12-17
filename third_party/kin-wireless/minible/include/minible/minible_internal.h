/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef MINIBLE_INTERNAL_H
#define MINIBLE_INTERNAL_H

#include "minible/minible_abi.h"

#include <stddef.h>

/* Bounded response/event/action appenders. No write occurs when the element
 * does not fit, so a rejected append cannot leave a partial record behind. */
static inline int32_t mb_append(uint8_t *dst, int32_t cap, int32_t *index,
                                const uint8_t *src, int32_t len) {
    if (dst == NULL || src == NULL || index == NULL || len < 0 ||
        *index < 0 || *index > cap || len > cap - *index) {
        return MB_ERR_FULL;
    }
    for (int32_t i = 0; i < len; ++i) {
        dst[*index + i] = src[i];
    }
    *index += len;
    return MB_OK;
}

static inline int32_t mb_append_u8(uint8_t *dst, int32_t cap, int32_t *index, int32_t value) {
    const uint8_t byte = (uint8_t)value;
    return mb_append(dst, cap, index, &byte, 1);
}

static inline int32_t mb_append_u16(uint8_t *dst, int32_t cap, int32_t *index, int32_t value) {
    const uint8_t bytes[2] = {(uint8_t)(value & 0xFF), (uint8_t)((value >> 8) & 0xFF)};
    return mb_append(dst, cap, index, bytes, 2);
}

/* Preflight the next append. Mandatory steps must consult this BEFORE they
 * mutate state, so a refusal leaves the state machine untouched and a retry
 * cannot fail with MB_ERR_NOT_FOUND. */
static inline int32_t mb_action_room(const mb_action_t *actions, int32_t capacity,
                                     int32_t count) {
    if (actions == NULL || count < 0 || count >= capacity) {
        return MB_ERR_FULL;
    }
    return MB_OK;
}

static inline int32_t mb_action_push(mb_action_t *actions, int32_t capacity, int32_t count,
                                     int32_t type, int32_t handle, int32_t value,
                                     int32_t *health_actions) {
    if (type == MB_ACT_NONE) {
        return count;
    }
    {
        const int32_t room = mb_action_room(actions, capacity, count);
        if (room != MB_OK) {
            return room;
        }
    }
    actions[count].type = type;
    actions[count].handle = handle;
    actions[count].value = value;
    ++count;
    if (health_actions != NULL) {
        ++(*health_actions);
    }
    return count;
}

static inline int32_t mb_same_addr(const uint8_t a[MB_LIMIT_ADDR_LEN],
                                   const uint8_t b[MB_LIMIT_ADDR_LEN]) {
    for (int32_t i = 0; i < MB_LIMIT_ADDR_LEN; ++i) {
        if (a[i] != b[i]) {
            return 0;
        }
    }
    return 1;
}

/* Wrap-safe deadline test for a free-running 32-bit millisecond counter. */
static inline int32_t mb_deadline_passed(uint32_t now_ms, uint32_t deadline_ms) {
    return deadline_ms != 0U && (int32_t)(now_ms - deadline_ms) >= 0;
}

static inline uint32_t mb_deadline_arm(uint32_t now_ms, uint32_t delay_ms) {
    const uint32_t deadline = now_ms + delay_ms;
    return deadline == 0U ? 1U : deadline;
}

#endif /* MINIBLE_INTERNAL_H */
