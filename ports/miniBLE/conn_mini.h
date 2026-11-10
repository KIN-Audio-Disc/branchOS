/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef CONN_MINI_H
#define CONN_MINI_H

#include <stdint.h>

/* Connection-parameter parity with src/ble_peripheral.c s_connection_config:
 * preferred connection interval 15-30 ms (12-24 x 1.25 ms), slave latency 0,
 * supervision timeout 600 (x 10 ms = 6 s). The values below are asserted
 * equal to the s_connection_config fields by tests/test_arachnid.py
 * (ConnectionParameterParityTests), so the two hosts cannot drift apart. */
#define CONN_MINI_INTERVAL_MIN 12
#define CONN_MINI_INTERVAL_MAX 24
#define CONN_MINI_SLAVE_LATENCY 0
#define CONN_MINI_SUP_TIMEOUT 600

/* LE Set Data Length (0x2022): 251 octets / 2120 us
 * (s_connection_config.dataLenTxOctets/dataLenTxTime = 0x0848). */
#define CONN_MINI_TX_OCTETS 251
#define CONN_MINI_TX_TIME 2120

/* Preferred PHYs: 2M for both TX and RX (hci_le_set_phy tx_phys/rx_phys
 * bitmasks). */
#define CONN_MINI_PHY_2M 0x02

/* Apply the preferred connection parameters on a freshly established link:
 * connection update (15-30 ms / latency 0 / timeout 600), 2M PHY for both
 * directions, and the 251-octet data length. Wire into the CONN COMPLETE /
 * ENHANCED CONN handling (miniBLE.c). */
void conn_mini_on_connected(uint16_t conn_handle);

#endif
