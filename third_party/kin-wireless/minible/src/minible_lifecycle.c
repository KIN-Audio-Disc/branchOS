/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host-neutral connection lifecycle.
 *
 * The Lite defect was not the radio: the image kept a connection record after
 * the first disconnect, so the next CONNECT_IND found no free slot and was
 * refused. This module owns the slot table, the clear-on-disconnect rule,
 * stale-slot reclamation, advertising re-arm intents and the bond-aware
 * reconnect intent. It performs no HCI, knows no clock and allocates nothing.
 */
#include "minible/minible_modules.h"
#include "minible/minible_internal.h"

#include <string.h>

void mb_lifecycle_init(mb_lifecycle_t *lc) {
    if (lc == NULL) {
        return;
    }
    memset(lc, 0, sizeof(*lc));
    lc->state = MB_STATE_IDLE;
    for (int32_t i = 0; i < MB_LIMIT_SLOT_COUNT; ++i) {
        lc->slot[i] = MB_SLOT_FREE;
    }
}

void mb_lifecycle_shutdown(mb_lifecycle_t *lc) {
    if (lc == NULL) {
        return;
    }
    memset(lc, 0, sizeof(*lc));
    lc->state = MB_STATE_SHUTDOWN;
    for (int32_t i = 0; i < MB_LIMIT_SLOT_COUNT; ++i) {
        lc->slot[i] = MB_SLOT_FREE;
    }
}

void mb_lifecycle_clear_bonds(mb_lifecycle_t *lc) {
    if (lc == NULL) {
        return;
    }
    for (int32_t i = 0; i < MB_LIMIT_SLOT_COUNT; ++i) {
        lc->bonded[i] = 0;
    }
}

int32_t mb_lifecycle_slot(const mb_lifecycle_t *lc, int32_t handle) {
    if (lc == NULL || handle <= 0) {
        return -1;
    }
    for (int32_t i = 0; i < MB_LIMIT_SLOT_COUNT; ++i) {
        if (lc->slot[i] == MB_SLOT_ACTIVE && lc->handle[i] == handle) {
            return i;
        }
    }
    return -1;
}

int32_t mb_lifecycle_accept_slot(const mb_lifecycle_t *lc, int32_t handle) {
    return mb_lifecycle_slot(lc, handle) >= 0 ? 1 : 0;
}

static int32_t find_reclaim_slot(const mb_lifecycle_t *lc, const uint8_t addr[MB_LIMIT_ADDR_LEN]) {
    /* Prefer a stale slot for the same peer (bond-aware reconnect), then any
     * stale slot, and only then a free slot. A stale slot is never leaked: it
     * is usable again on the next CONNECT_IND. */
    for (int32_t i = 0; i < MB_LIMIT_SLOT_COUNT; ++i) {
        if (lc->slot[i] == MB_SLOT_STALE && mb_same_addr(lc->addr[i], addr)) {
            return i;
        }
    }
    for (int32_t i = 0; i < MB_LIMIT_SLOT_COUNT; ++i) {
        if (lc->slot[i] == MB_SLOT_STALE) {
            return i;
        }
    }
    for (int32_t i = 0; i < MB_LIMIT_SLOT_COUNT; ++i) {
        if (lc->slot[i] == MB_SLOT_FREE) {
            return i;
        }
    }
    return -1;
}

int32_t mb_lifecycle_step_state(mb_lifecycle_t *lc, const mb_event_t *event,
                                mb_action_t *actions, int32_t capacity,
                                mb_health_t *health) {
    if (lc == NULL || event == NULL) {
        return MB_ERR_BAD_ARG;
    }
    int32_t emitted = 0;

    switch (event->type) {
    case MB_EVT_ADV_STARTED:
        lc->state = MB_STATE_ADVERTISING;
        lc->adv_intent = 0;
        break;

    case MB_EVT_ADV_STOPPED:
        if (lc->connections == 0) {
            lc->state = MB_STATE_IDLE;
            lc->adv_intent = 1;
            emitted = mb_action_push(actions, capacity, emitted, MB_ACT_ADV_RESTART,
                                     0, lc->connections,
                                     health != NULL ? &health->recovery_actions : NULL);
            if (emitted == MB_ERR_FULL) {
                return MB_ERR_FULL;
            }
        }
        break;

    case MB_EVT_CONNECT_IND: {
        if (health != NULL) {
            ++health->connect_inds;
        }
        if (event->handle <= 0) {
            if (health != NULL) {
                ++health->connect_refusals;
            }
            return MB_ERR_BAD_ARG;
        }
        if (lc->state == MB_STATE_SHUTDOWN || mb_lifecycle_slot(lc, event->handle) >= 0) {
            if (health != NULL) {
                ++health->connect_refusals;
            }
            return MB_ERR_STATE;
        }
        const int32_t slot = find_reclaim_slot(lc, event->addr);
        if (slot < 0) {
            if (health != NULL) {
                ++health->connect_refusals;
            }
            return MB_ERR_FULL;
        }
        if (lc->slot[slot] == MB_SLOT_STALE) {
            --lc->stale;
            if (health != NULL) {
                if (mb_same_addr(lc->addr[slot], event->addr)) {
                    ++health->slot_reuses;
                } else {
                    ++health->stale_reclaims;
                }
            }
        }
        lc->slot[slot] = MB_SLOT_ACTIVE;
        lc->handle[slot] = event->handle;
        lc->addr_type[slot] = event->addr_type;
        lc->bonded[slot] = event->value != 0 ? 1 : 0;
        for (int32_t i = 0; i < MB_LIMIT_ADDR_LEN; ++i) {
            lc->addr[slot][i] = event->addr[i];
        }
        ++lc->connections;
        lc->last_slot = slot;
        lc->state = MB_STATE_CONNECTED;
        lc->adv_intent = 0;
        if (health != NULL) {
            ++health->connect_accepts;
            if (lc->bonded[slot]) {
                ++health->ltk_lookups;
            }
        }
        /* A bonded peer needs its LTK looked up before encryption can answer
         * the peer's request; the action is returned, never performed here. */
        if (lc->bonded[slot]) {
            emitted = mb_action_push(actions, capacity, emitted, MB_ACT_LTK_LOOKUP,
                                     event->handle, slot,
                                     health != NULL ? &health->recovery_actions : NULL);
            if (emitted == MB_ERR_FULL) {
                return MB_ERR_FULL;
            }
        }
        break;
    }

    case MB_EVT_DISCONNECT_IND: {
        const int32_t slot = mb_lifecycle_slot(lc, event->handle);
        if (slot < 0) {
            return MB_ERR_NOT_FOUND;
        }
        /* The last link's ADV_RESTART is mandatory. Refuse BEFORE clearing
         * the slot: a half-commit here made the retry look like a disconnect
         * for an unknown handle and left advertising off forever. */
        if (lc->connections == 1) {
            const int32_t room = mb_action_room(actions, capacity, emitted);
            if (room != MB_OK) {
                return room;
            }
        }
        lc->slot[slot] = MB_SLOT_FREE;
        lc->handle[slot] = 0;
        lc->addr_type[slot] = 0;
        lc->bonded[slot] = 0;
        memset(lc->addr[slot], 0, sizeof(lc->addr[slot]));
        --lc->connections;
        if (health != NULL) {
            ++health->disconnects;
        }
        lc->state = lc->connections > 0 ? MB_STATE_CONNECTED : MB_STATE_IDLE;
        if (lc->connections == 0) {
            /* This intent is the regression fix: advertising must be
             * re-armed after the last link closes, and the slot is already
             * free when the next CONNECT_IND arrives. */
            lc->adv_intent = 1;
            emitted = mb_action_push(actions, capacity, emitted, MB_ACT_ADV_RESTART,
                                     0, lc->connections,
                                     health != NULL ? &health->recovery_actions : NULL);
            if (emitted == MB_ERR_FULL) {
                return MB_ERR_FULL;
            }
        }
        break;
    }

    case MB_EVT_CONNECTION_STALE: {
        int32_t slot = mb_lifecycle_slot(lc, event->handle);
        if (event->handle == 0) {
            for (int32_t i = 0; i < MB_LIMIT_SLOT_COUNT; ++i) {
                if (lc->slot[i] == MB_SLOT_ACTIVE) {
                    slot = i;
                    break;
                }
            }
        }
        if (slot < 0) {
            return MB_ERR_NOT_FOUND;
        }
        lc->slot[slot] = MB_SLOT_STALE;
        --lc->connections;
        ++lc->stale;
        lc->state = lc->connections > 0 ? MB_STATE_CONNECTED : MB_STATE_IDLE;
        if (lc->connections == 0) {
            lc->adv_intent = 1;
            emitted = mb_action_push(actions, capacity, emitted, MB_ACT_ADV_RESTART,
                                     0, lc->connections,
                                     health != NULL ? &health->recovery_actions : NULL);
            if (emitted == MB_ERR_FULL) {
                return MB_ERR_FULL;
            }
        }
        break;
    }

    default:
        return 0;
    }
    return emitted;
}

int32_t mb_lifecycle_take_intent_state(mb_lifecycle_t *lc, mb_action_t *out,
                                       mb_health_t *health) {
    if (lc == NULL || out == NULL || lc->adv_intent == 0) {
        return MB_ERR_BAD_ARG;
    }
    out->type = MB_ACT_ADV_RESTART;
    out->handle = 0;
    out->value = lc->connections;
    lc->adv_intent = 0;
    if (health != NULL) {
        ++health->adv_restarts;
    }
    return 1;
}

const char *mb_state_name(int32_t state) {
    switch (state) {
    case MB_STATE_UNINIT: return "MB_STATE_UNINIT";
    case MB_STATE_IDLE: return "MB_STATE_IDLE";
    case MB_STATE_ADVERTISING: return "MB_STATE_ADVERTISING";
    case MB_STATE_CONNECTED: return "MB_STATE_CONNECTED";
    case MB_STATE_SHUTDOWN: return "MB_STATE_SHUTDOWN";
    default: return "MB_STATE_UNKNOWN";
    }
}
