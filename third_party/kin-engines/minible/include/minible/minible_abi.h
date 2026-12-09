/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * miniBLE portable engine — public C ABI.
 *
 * Host-neutral, allocation-free, integer/POD only. There is no HAL, radio,
 * clock read, allocator, float or callback issued by the engine itself: every
 * observable event/action is a fixed POD record supplied or returned by the
 * caller. The enum values, fixed widths and limits come from abi/abi.json via
 * the generated header; this file adds the C surface built on them.
 */
#ifndef MINIBLE_PUBLIC_ABI_H
#define MINIBLE_PUBLIC_ABI_H

#include <stdint.h>

/* The generated authority lives in this engine's abi/generated directory.
 * The relative include keeps the public header usable with only `include/`
 * on the consumer's include path. */
#include "../../abi/generated/minible_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int32_t type;      /* MB_EVT_* */
    int32_t handle;    /* connection handle, 0 when not link-specific */
    int32_t status;    /* HCI/SMP status or reason */
    int32_t addr_type; /* peer address type */
    int32_t value;     /* MTU, CCCD value, SMP key mask */
    uint8_t addr[MB_LIMIT_ADDR_LEN];
    uint8_t payload[MB_LIMIT_LTK_LEN];
} mb_event_t;

typedef struct {
    int32_t type;   /* MB_ACT_* */
    int32_t handle;
    int32_t value;  /* slot index / LTK length / cause */
} mb_action_t;

typedef struct {
    int32_t code;
    int32_t plen;
    int32_t subevent;
    int32_t kind;       /* MB_HCI_KIND_* */
    int32_t handle;
    int32_t status;
    int32_t payload_len;
    int32_t truncated;
    uint8_t payload[MB_LIMIT_HCI_FRAME_PAYLOAD_MAX];
} mb_hci_frame_t;

typedef struct {
    int32_t init_calls;
    int32_t shutdown_calls;
    int32_t connect_inds;
    int32_t connect_accepts;
    int32_t connect_refusals;
    int32_t disconnects;
    int32_t adv_restarts;
    int32_t slot_reuses;
    int32_t stale_reclaims;
    int32_t ltk_lookups;
    int32_t hci_frames;
    int32_t hci_truncated;
    int32_t att_pdus;
    int32_t bond_records;
    int32_t recovery_actions;
    int32_t resets;
} mb_health_t;

/* Fixed slot table. A disconnect clears the slot; a stale indication marks it
 * for reclamation instead of leaking it. This is the state that the Lite
 * image lost, which is why a second CONNECT_IND was refused. */
typedef struct {
    int32_t state; /* MB_STATE_* */
    int32_t slot[MB_LIMIT_SLOT_COUNT];       /* MB_SLOT_* */
    int32_t handle[MB_LIMIT_SLOT_COUNT];
    int32_t addr_type[MB_LIMIT_SLOT_COUNT];
    int32_t bonded[MB_LIMIT_SLOT_COUNT];
    uint8_t addr[MB_LIMIT_SLOT_COUNT][MB_LIMIT_ADDR_LEN];
    int32_t connections;
    int32_t stale;
    int32_t adv_intent;
    int32_t last_slot;
} mb_lifecycle_t;

typedef struct {
    int32_t frames;
    int32_t truncated;
    int32_t cmd_complete;
    int32_t disconnects;
    int32_t le_conn_complete;
} mb_hci_t;

typedef struct {
    int32_t mtu;
    int32_t registered[MB_LIMIT_ATTR_COUNT];
    int32_t is_cccd[MB_LIMIT_ATTR_COUNT];
    int32_t value_len[MB_LIMIT_ATTR_COUNT];
    int32_t cccd[MB_LIMIT_ATTR_COUNT];
    int32_t prep_active[MB_LIMIT_ATTR_COUNT];
    int32_t prep_len[MB_LIMIT_ATTR_COUNT];
    int32_t prep_offset[MB_LIMIT_ATTR_COUNT];
    uint8_t value[MB_LIMIT_ATTR_COUNT][MB_LIMIT_ATTR_VALUE_LEN];
    uint8_t prep[MB_LIMIT_ATTR_COUNT][MB_LIMIT_PREP_LEN];
} mb_att_t;

typedef struct {
    int32_t count;
    int32_t addr_type[MB_LIMIT_BOND_RECORDS];
    int32_t key_mask[MB_LIMIT_BOND_RECORDS];
    int32_t cccd[MB_LIMIT_BOND_RECORDS];
    uint8_t addr[MB_LIMIT_BOND_RECORDS][MB_LIMIT_ADDR_LEN];
    uint8_t ltk[MB_LIMIT_BOND_RECORDS][MB_LIMIT_LTK_LEN];
} mb_bond_t;

typedef struct {
    int32_t conn_drops;
    int32_t controller_resets;
    int32_t conn_stale_resets;
    int32_t hci_wedges;
    int32_t conn_drop_streak;
    int32_t link_healthy;
    int32_t advertising;
    int32_t hci_wedged;
    int32_t connections;
    int32_t adv_verify_resets;
    int32_t last_cause;
    uint32_t adv_verify_deadline;
    uint32_t conn_stale_deadline;
    uint32_t hci_alive_deadline;
} mb_recovery_t;

typedef struct {
    int32_t ready;
    mb_lifecycle_t lifecycle;
    mb_hci_t hci;
    mb_att_t att;
    mb_bond_t bond;
    mb_recovery_t recovery;
    mb_health_t health;
} mb_engine_t;

/* Lifecycle (init/shutdown). */
int32_t mb_init(mb_engine_t *engine);
int32_t mb_shutdown(mb_engine_t *engine);
int32_t mb_abi_version(void);

/* Lifecycle state machine. step() returns the number of actions written. */
int32_t mb_lifecycle_step(mb_engine_t *engine, const mb_event_t *event,
                          mb_action_t *actions, int32_t capacity);
int32_t mb_lifecycle_state(const mb_engine_t *engine, int32_t handle,
                           int32_t *out_state, int32_t *out_slot);
int32_t mb_lifecycle_accept(const mb_engine_t *engine, int32_t handle);
int32_t mb_lifecycle_take_intent(mb_engine_t *engine, mb_action_t *out);

/* HCI [code][plen][payload] normalization and event demux. */
int32_t mb_hci_normalize(mb_engine_t *engine, const uint8_t *packet, int32_t len,
                         mb_hci_frame_t *out);
int32_t mb_hci_to_event(const mb_hci_frame_t *frame, mb_event_t *out);

/* ATT/GATT: bounded responses, global handle-slot indexing, CCCD/MTU events. */
int32_t mb_att_register(mb_engine_t *engine, int32_t handle,
                        const uint8_t *value, int32_t len);
int32_t mb_att_process(mb_engine_t *engine, int32_t handle,
                       const uint8_t *pdu, int32_t len,
                       uint8_t *rsp, int32_t cap, int32_t *rsp_len,
                       mb_event_t *events, int32_t event_cap, int32_t *event_count);
int32_t mb_att_cccd_enabled(const mb_engine_t *engine, int32_t handle, int32_t bit);

/* Bond event projection, CCCD subscription and LTK lookup/reconnect intent. */
int32_t mb_bond_store(mb_engine_t *engine, const mb_event_t *event,
                      const uint8_t *ltk, int32_t ltk_len);
int32_t mb_bond_event(mb_engine_t *engine, const mb_event_t *event,
                      mb_action_t *actions, int32_t capacity,
                      uint8_t *ltk_out, int32_t ltk_cap, int32_t *ltk_len);
int32_t mb_bond_lookup(const mb_engine_t *engine, const uint8_t addr[MB_LIMIT_ADDR_LEN],
                       int32_t addr_type, uint8_t *out_ltk, int32_t out_cap);

/* Recovery detectors. now_ms is supplied by the caller; the engine never
 * reads a clock. Actions are returned, never performed here. */
int32_t mb_health_event(mb_engine_t *engine, const mb_event_t *event, uint32_t now_ms,
                        mb_action_t *actions, int32_t capacity);
int32_t mb_health_tick(mb_engine_t *engine, uint32_t now_ms,
                       mb_action_t *actions, int32_t capacity);
int32_t mb_health_rearm_done(mb_engine_t *engine, uint32_t now_ms);
int32_t mb_health_get(const mb_engine_t *engine, mb_health_t *out);

#ifdef __cplusplus
}
#endif

#endif /* MINIBLE_PUBLIC_ABI_H */
