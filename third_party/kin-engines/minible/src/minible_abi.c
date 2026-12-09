/* SPDX-License-Identifier: BSD-3-Clause */
/* Public miniBLE ABI: thin, fixed-surface wrappers over the portable modules.
 * No module performs hardware I/O; all state is caller-owned POD. */
#include "minible/minible_abi.h"
#include "minible/minible_modules.h"

#include <string.h>

int32_t mb_abi_version(void) {
    return (MB_ABI_VERSION_MAJOR << 16) | (MB_ABI_VERSION_MINOR << 8) |
           MB_ABI_VERSION_PATCH;
}

int32_t mb_init(mb_engine_t *engine) {
    if (engine == NULL) {
        return MB_ERR_BAD_ARG;
    }
    memset(engine, 0, sizeof(*engine));
    mb_lifecycle_init(&engine->lifecycle);
    mb_hci_init(&engine->hci);
    mb_att_init_state(&engine->att);
    mb_bond_init_state(&engine->bond);
    mb_recovery_init_state(&engine->recovery, 0U);
    engine->health.init_calls = 1;
    engine->ready = 1;
    return MB_OK;
}

int32_t mb_shutdown(mb_engine_t *engine) {
    if (engine == NULL) {
        return MB_ERR_BAD_ARG;
    }
    mb_health_t health = engine->health;
    memset(engine, 0, sizeof(*engine));
    mb_lifecycle_shutdown(&engine->lifecycle);
    engine->health = health;
    ++engine->health.shutdown_calls;
    engine->ready = 0;
    return MB_OK;
}

int32_t mb_lifecycle_step(mb_engine_t *engine, const mb_event_t *event,
                          mb_action_t *actions, int32_t capacity) {
    if (engine == NULL || !engine->ready) {
        return MB_ERR_STATE;
    }
    return mb_lifecycle_step_state(&engine->lifecycle, event, actions, capacity,
                                   &engine->health);
}

int32_t mb_lifecycle_state(const mb_engine_t *engine, int32_t handle,
                           int32_t *out_state, int32_t *out_slot) {
    if (engine == NULL || out_state == NULL) {
        return MB_ERR_BAD_ARG;
    }
    *out_state = engine->lifecycle.state;
    const int32_t slot = mb_lifecycle_slot(&engine->lifecycle, handle);
    if (out_slot != NULL) {
        *out_slot = slot;
    }
    return MB_OK;
}

int32_t mb_lifecycle_accept(const mb_engine_t *engine, int32_t handle) {
    if (engine == NULL) {
        return MB_ERR_BAD_ARG;
    }
    return mb_lifecycle_accept_slot(&engine->lifecycle, handle);
}

int32_t mb_lifecycle_take_intent(mb_engine_t *engine, mb_action_t *out) {
    if (engine == NULL || !engine->ready) {
        return MB_ERR_STATE;
    }
    return mb_lifecycle_take_intent_state(&engine->lifecycle, out, &engine->health);
}

int32_t mb_hci_normalize(mb_engine_t *engine, const uint8_t *packet, int32_t len,
                         mb_hci_frame_t *out) {
    if (engine == NULL || !engine->ready) {
        return MB_ERR_STATE;
    }
    return mb_hci_normalize_state(&engine->hci, packet, len, out, &engine->health);
}

int32_t mb_hci_to_event(const mb_hci_frame_t *frame, mb_event_t *out) {
    return mb_hci_frame_event(frame, out);
}

int32_t mb_att_register(mb_engine_t *engine, int32_t handle,
                        const uint8_t *value, int32_t len) {
    if (engine == NULL || !engine->ready) {
        return MB_ERR_STATE;
    }
    return mb_att_register_handle(&engine->att, handle, value, len);
}

int32_t mb_att_process(mb_engine_t *engine, int32_t handle,
                       const uint8_t *pdu, int32_t len,
                       uint8_t *rsp, int32_t cap, int32_t *rsp_len,
                       mb_event_t *events, int32_t event_cap, int32_t *event_count) {
    if (engine == NULL || !engine->ready) {
        return MB_ERR_STATE;
    }
    return mb_att_process_pdu(&engine->att, handle, pdu, len, rsp, cap, rsp_len,
                              events, event_cap, event_count, &engine->health);
}

int32_t mb_att_cccd_enabled(const mb_engine_t *engine, int32_t handle, int32_t bit) {
    if (engine == NULL) {
        return 0;
    }
    return mb_att_cccd_bit(&engine->att, handle, bit);
}

int32_t mb_bond_store(mb_engine_t *engine, const mb_event_t *event,
                      const uint8_t *ltk, int32_t ltk_len) {
    if (engine == NULL || !engine->ready) {
        return MB_ERR_STATE;
    }
    return mb_bond_store_event(&engine->bond, event, ltk, ltk_len, &engine->health);
}

int32_t mb_bond_event(mb_engine_t *engine, const mb_event_t *event,
                      mb_action_t *actions, int32_t capacity,
                      uint8_t *ltk_out, int32_t ltk_cap, int32_t *ltk_len) {
    if (engine == NULL || !engine->ready) {
        return MB_ERR_STATE;
    }
    return mb_bond_process_event(&engine->bond, event, actions, capacity,
                                 ltk_out, ltk_cap, ltk_len, &engine->health);
}

int32_t mb_bond_lookup(const mb_engine_t *engine, const uint8_t addr[MB_LIMIT_ADDR_LEN],
                       int32_t addr_type, uint8_t *out_ltk, int32_t out_cap) {
    if (engine == NULL) {
        return MB_ERR_BAD_ARG;
    }
    return mb_bond_find_ltk(&engine->bond, addr, addr_type, out_ltk, out_cap);
}

int32_t mb_health_event(mb_engine_t *engine, const mb_event_t *event, uint32_t now_ms,
                        mb_action_t *actions, int32_t capacity) {
    if (engine == NULL || !engine->ready) {
        return MB_ERR_STATE;
    }
    return mb_recovery_on_event(&engine->recovery, event, now_ms, actions, capacity,
                                &engine->health);
}

int32_t mb_health_tick(mb_engine_t *engine, uint32_t now_ms,
                       mb_action_t *actions, int32_t capacity) {
    if (engine == NULL || !engine->ready) {
        return MB_ERR_STATE;
    }
    return mb_recovery_on_tick(&engine->recovery, now_ms, actions, capacity,
                               &engine->health);
}

int32_t mb_health_rearm_done(mb_engine_t *engine, uint32_t now_ms) {
    if (engine == NULL || !engine->ready) {
        return MB_ERR_STATE;
    }
    mb_recovery_on_rearm_done(&engine->recovery, now_ms, &engine->health);
    return MB_OK;
}

int32_t mb_health_get(const mb_engine_t *engine, mb_health_t *out) {
    if (engine == NULL || out == NULL) {
        return MB_ERR_BAD_ARG;
    }
    *out = engine->health;
    return MB_OK;
}
