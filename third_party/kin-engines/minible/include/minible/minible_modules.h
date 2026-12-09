/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef MINIBLE_MODULES_H
#define MINIBLE_MODULES_H

#include "minible/minible_abi.h"

/* src/minible_lifecycle.c — slot table and connect/disconnect/reset. */
void mb_lifecycle_init(mb_lifecycle_t *lc);
void mb_lifecycle_shutdown(mb_lifecycle_t *lc);
void mb_lifecycle_clear_bonds(mb_lifecycle_t *lc);
int32_t mb_lifecycle_step_state(mb_lifecycle_t *lc, const mb_event_t *event,
                                mb_action_t *actions, int32_t capacity,
                                mb_health_t *health);
int32_t mb_lifecycle_slot(const mb_lifecycle_t *lc, int32_t handle);
int32_t mb_lifecycle_accept_slot(const mb_lifecycle_t *lc, int32_t handle);
int32_t mb_lifecycle_take_intent_state(mb_lifecycle_t *lc, mb_action_t *out,
                                       mb_health_t *health);
const char *mb_state_name(int32_t state);

/* src/minible_hci.c — [code][plen][payload] normalization. */
void mb_hci_init(mb_hci_t *hci);
int32_t mb_hci_normalize_state(mb_hci_t *hci, const uint8_t *packet, int32_t len,
                               mb_hci_frame_t *out, mb_health_t *health);
int32_t mb_hci_frame_event(const mb_hci_frame_t *frame, mb_event_t *out);
const char *mb_hci_kind_name(int32_t kind);

/* src/minible_att.c — bounded appends and global handle-slot indexing. */
void mb_att_init_state(mb_att_t *att);
int32_t mb_att_register_handle(mb_att_t *att, int32_t handle,
                               const uint8_t *value, int32_t len);
int32_t mb_att_slot(int32_t handle);
int32_t mb_att_process_pdu(mb_att_t *att, int32_t handle,
                           const uint8_t *pdu, int32_t len,
                           uint8_t *rsp, int32_t cap, int32_t *rsp_len,
                           mb_event_t *events, int32_t event_cap, int32_t *event_count,
                           mb_health_t *health);
int32_t mb_att_cccd_bit(const mb_att_t *att, int32_t handle, int32_t bit);

/* src/minible_bond.c — key-mask/CCCD projection and LTK lookup intent. */
void mb_bond_init_state(mb_bond_t *bond);
int32_t mb_bond_store_event(mb_bond_t *bond, const mb_event_t *event,
                            const uint8_t *ltk, int32_t ltk_len, mb_health_t *health);
int32_t mb_bond_process_event(mb_bond_t *bond, const mb_event_t *event,
                              mb_action_t *actions, int32_t capacity,
                              uint8_t *ltk_out, int32_t ltk_cap, int32_t *ltk_len,
                              mb_health_t *health);
int32_t mb_bond_find_ltk(const mb_bond_t *bond, const uint8_t addr[MB_LIMIT_ADDR_LEN],
                         int32_t addr_type, uint8_t *out_ltk, int32_t out_cap);
const char *mb_bond_key_name(int32_t bit);

/* src/minible_recovery.c — detectors only; caller supplies clock and actions. */
void mb_recovery_init_state(mb_recovery_t *rec, uint32_t now_ms);
int32_t mb_recovery_on_event(mb_recovery_t *rec, const mb_event_t *event, uint32_t now_ms,
                             mb_action_t *actions, int32_t capacity, mb_health_t *health);
int32_t mb_recovery_on_tick(mb_recovery_t *rec, uint32_t now_ms,
                            mb_action_t *actions, int32_t capacity, mb_health_t *health);
void mb_recovery_on_rearm_done(mb_recovery_t *rec, uint32_t now_ms, mb_health_t *health);
int32_t mb_recovery_cause(const mb_recovery_t *rec);
const char *mb_recovery_cause_name(int32_t cause);

#endif /* MINIBLE_MODULES_H */
