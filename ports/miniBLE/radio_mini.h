/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef RADIO_MINI_H
#define RADIO_MINI_H

#include <stdint.h>
#include <stdbool.h>

typedef void (*radio_mini_rx_cb_t)(const uint8_t *data, uint16_t len);

int  radio_mini_init(radio_mini_rx_cb_t hci_cb, radio_mini_rx_cb_t sys_cb);
void radio_mini_poll(void);
bool radio_mini_work_pending(void);

int  radio_mini_hci_send(const uint8_t *data, uint16_t len);
int  radio_mini_acl_send(uint16_t conn_handle, const uint8_t *data, uint16_t len);
int  radio_mini_sys_send(const uint8_t *data, uint16_t len);

void radio_mini_set_tx_power(int8_t dbm);

#endif
