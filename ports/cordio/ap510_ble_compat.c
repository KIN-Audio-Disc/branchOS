/* SPDX-License-Identifier: BSD-3-Clause */
// clang-format off
#include "wsf_types.h"
#include "wsf_os.h"
// clang-format on

#include "hci_drv_510L_radio.h"

int ap510_ble_tx_power_compat(int power) {
    HciVscUpdateTxpwrLevel((txPowerLevel_t)power);
    return 1;
}
