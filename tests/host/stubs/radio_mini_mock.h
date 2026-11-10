/* SPDX-License-Identifier: BSD-3-Clause */
/* Mock radio layer for host-side miniBLE testing.
 * Replaces the hardware register-level radio_mini.c with a test double
 * that captures outgoing packets and injects simulated responses. */
#ifndef RADIO_MINI_MOCK_H
#define RADIO_MINI_MOCK_H

#include <stdint.h>
#include <stdbool.h>

/* Queue of captured outgoing packets */
typedef struct {
    uint8_t  data[512];
    uint16_t len;
    bool     is_acl;
    uint16_t conn_handle;
} mock_pkt_t;

void mock_radio_reset(void);
int  mock_radio_hci_send_count(void);
int  mock_radio_acl_send_count(void);
int  mock_radio_sys_send_count(void);

/* Get captured outbound packets */
const mock_pkt_t *mock_radio_last_hci(void);
const mock_pkt_t *mock_radio_last_acl(void);
const mock_pkt_t *mock_radio_hci_at(int index);
const mock_pkt_t *mock_radio_acl_at(int index);

/* Inject an inbound HCI event as if from the CM4 controller */
void mock_radio_inject_evt(const uint8_t *evt, uint16_t len);
void mock_radio_inject_acl(uint16_t conn, const uint8_t *data, uint16_t len);

/* Run the radio poll loop to process injected events */
void mock_radio_poll(void);

/* Enable/disable debug printing */
void mock_radio_debug(bool on);

#endif
