/* SPDX-License-Identifier: BSD-3-Clause */
#include "conn_mini.h"
#include "hci_mini.h"
#include "miniBLE.h" /* for the MINI_BLE_SHIFT_WORKAROUND gate (was invisible) */

void conn_mini_on_connected(uint16_t conn_handle) {
    /* TEMP workaround (CM4 dispatcher shift at 0x1f52e): 0x2013/0x2032/0x2022
     * are parameter-bearing and read 2 bytes early; also a divergence from the
     * working Cordio reference, which does NOT blast param/PHY changes at
     * connect-time from the peripheral (the central's CONNECT_REQ params stand
     * until the central requests an update). Skip until both are resolved;
     * the controller's negotiated defaults are acceptable for the GATT gate.
     * FIXME: restore when the dispatcher fix lands. */
#if defined(MINI_BLE_SHIFT_WORKAROUND)
    (void)conn_handle;
#else
    /* Preferred connection parameters (15-30 ms, latency 0, 6 s supervision
     * timeout — s_connection_config parity). min/max CE length 0 = no
     * preference; the controller fills them. */
    hci_le_conn_update(conn_handle, CONN_MINI_INTERVAL_MIN, CONN_MINI_INTERVAL_MAX,
                       CONN_MINI_SLAVE_LATENCY, CONN_MINI_SUP_TIMEOUT, 0, 0);
    /* Advertise 2M PHY capability for both directions. */
    hci_le_set_phy(conn_handle, CONN_MINI_PHY_2M, CONN_MINI_PHY_2M, 0);
    /* Data-length negotiation: 251 octets / 2120 us. */
    hci_le_set_data_length(conn_handle, CONN_MINI_TX_OCTETS, CONN_MINI_TX_TIME);
#endif
}
