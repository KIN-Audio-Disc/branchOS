/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_NSX_BLE_COMPAT_H
#define AP510_NSX_BLE_COMPAT_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "am_mcu_apollo.h"
#include "nsx_core.h"

#define NSX_BLE_COMPAT_H
#define ns_lp_printf nsx_low_power_printf
#define ns_interrupt_master_enable nsx_interrupt_master_enable
#define ns_interrupt_master_disable nsx_interrupt_master_disable
#define ns_malloc malloc
#define ns_free free
#define NS_STATUS_SUCCESS NSX_STATUS_SUCCESS
#define NS_STATUS_FAILURE NSX_STATUS_FAILURE
#define NS_TRY(function, message) NSX_TRY_ABORT(function, message)
#define NS_SAFE_MEMCPY memcpy

typedef nsx_core_api_t ns_core_api_t;

int ap510_ble_tx_power_compat(int power);

#endif
