/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_BLE_HOST_H
#define AP510_BLE_HOST_H

/* BLE device identity (names + UUIDs), single-sourced from tools/ble_ids.py
 * (docs/AUDIT_ARCH_DRAFT.md findings F-06/F-07) via src/ble_ids.h. */
#include "ble_ids.h"

#include <stdint.h>

typedef enum {
    AP510_BLE_OK = 0,
    AP510_BLE_ERR_SERVICE = 1,
    AP510_BLE_ERR_RADIO = 2,
    AP510_BLE_ERR_BOND_STORE = 3,
} ap510_ble_status_t;

ap510_ble_status_t ap510_ble_init(void);
void ap510_ble_poll(void);
void ap510_ble_poll_cm4_probe(void);
void ap510_ble_idle(void);
uint32_t ap510_ble_connection_count(void);
void ap510_ble_print_diagnostics(void);

/* Boot diagnostic: stage of ap510_ble_init() that failed (0=ok, see
 * the host init (ble_mini_host.c), probe-readable when SWO is unavailable. */
int ap510_ble_diag_stage(void);
int ap510_ble_diag_status(void);

/* CONN_DROP / recovery counters (docs/BLE_RADIO_RECOVERY.md): connections
 * that opened and closed without reaching a usable state, the current streak,
 * and how many times the host re-armed the controller with DmDevReset. The
 * RTT heartbeat and the health tool read these to prove the wedge no longer
 * recurs across repeated connect/disconnect cycles. */
uint32_t ap510_ble_conn_drops(void);
uint32_t ap510_ble_controller_resets(void);
uint32_t ap510_ble_conn_drop_streak(void);

/* Of those controller re-arms, how many came from the connection-stale
 * watchdog — i.e. a half-open connection the controller never reported as
 * closed (docs/BLE_RADIO_RECOVERY.md §6.3). Lets the health tool tell that
 * wedge form apart from a silent-advertising one. */
uint32_t ap510_ble_conn_stale_resets(void);
/* Times the controller stopped answering HCI commands entirely (the CM4 IPC
 * wedge). Distinct from the reset counters: nothing on the M55 recovers this,
 * so a non-zero value means the radio needed, or still needs, a power cycle. */
uint32_t ap510_ble_hci_wedges(void);

#endif
