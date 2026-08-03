/* SPDX-License-Identifier: BSD-3-Clause */
#include "radio_mini_mock.h"
#include "radio_mini.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define MAX_CAPTURED 256

static mock_pkt_t s_hci_tx[MAX_CAPTURED];
static int s_hci_tx_count;
static mock_pkt_t s_acl_tx[MAX_CAPTURED];
static int s_acl_tx_count;
static int s_sys_tx_count;

static uint8_t s_inject_buf[4096];
static uint16_t s_inject_len;
static bool s_inject_pending;

static radio_mini_rx_cb_t s_hci_cb;
static bool s_debug;

void mock_radio_reset(void) {
    s_hci_tx_count = 0;
    s_acl_tx_count = 0;
    s_sys_tx_count = 0;
    s_inject_len = 0;
    s_inject_pending = false;
    memset(s_hci_tx, 0, sizeof(s_hci_tx));
    memset(s_acl_tx, 0, sizeof(s_acl_tx));
}

int mock_radio_hci_send_count(void) { return s_hci_tx_count; }
int mock_radio_acl_send_count(void) { return s_acl_tx_count; }
int mock_radio_sys_send_count(void) { return s_sys_tx_count; }

const mock_pkt_t *mock_radio_last_hci(void) {
    return s_hci_tx_count > 0 ? &s_hci_tx[s_hci_tx_count - 1] : NULL;
}

const mock_pkt_t *mock_radio_last_acl(void) {
    return s_acl_tx_count > 0 ? &s_acl_tx[s_acl_tx_count - 1] : NULL;
}

const mock_pkt_t *mock_radio_hci_at(int index) {
    return (index >= 0 && index < s_hci_tx_count) ? &s_hci_tx[index] : NULL;
}

const mock_pkt_t *mock_radio_acl_at(int index) {
    return (index >= 0 && index < s_acl_tx_count) ? &s_acl_tx[index] : NULL;
}

void mock_radio_inject_evt(const uint8_t *evt, uint16_t len) {
    if (len > sizeof(s_inject_buf) - 1) len = sizeof(s_inject_buf) - 1;
    s_inject_buf[0] = 0x04;
    memcpy(s_inject_buf + 1, evt, len);
    s_inject_len = len + 1;
    s_inject_pending = true;
}

void mock_radio_inject_acl(uint16_t conn, const uint8_t *data, uint16_t len) {
    if (len > sizeof(s_inject_buf) - 5) len = sizeof(s_inject_buf) - 5;
    s_inject_buf[0] = 0x02;
    s_inject_buf[1] = conn & 0xFF;
    s_inject_buf[2] = ((conn >> 8) & 0x0F) | 0x30;
    s_inject_buf[3] = len & 0xFF;
    s_inject_buf[4] = (len >> 8) & 0xFF;
    memcpy(s_inject_buf + 5, data, len);
    s_inject_len = len + 5;
    s_inject_pending = true;
}

void mock_radio_poll(void) {
    if (s_inject_pending && s_hci_cb) {
        s_inject_pending = false;
        s_hci_cb(s_inject_buf, s_inject_len);
    }
}

void mock_radio_debug(bool on) { s_debug = on; }

/* ---- radio_mini.h API implementation ---- */

int radio_mini_init(radio_mini_rx_cb_t hci_cb, radio_mini_rx_cb_t sys_cb) {
    s_hci_cb = hci_cb;
    (void)sys_cb;
    mock_radio_reset();
    return 0;
}

void radio_mini_poll(void) { mock_radio_poll(); }

bool radio_mini_work_pending(void) { return s_inject_pending; }

int radio_mini_hci_send(const uint8_t *data, uint16_t len) {
    if (s_hci_tx_count >= MAX_CAPTURED) return -1;
    mock_pkt_t *pkt = &s_hci_tx[s_hci_tx_count++];
    pkt->len = len < sizeof(pkt->data) ? len : sizeof(pkt->data);
    memcpy(pkt->data, data, pkt->len);
    pkt->is_acl = false;
    if (s_debug) {
        printf("[MOCK HCI TX] opcode=0x%02x%02x len=%u\n", data[1], data[0], (unsigned)len);
    }
    return 0;
}

int radio_mini_acl_send(uint16_t conn_handle, const uint8_t *data, uint16_t len) {
    if (s_acl_tx_count >= MAX_CAPTURED) return -1;
    mock_pkt_t *pkt = &s_acl_tx[s_acl_tx_count++];
    pkt->len = len < sizeof(pkt->data) ? len : sizeof(pkt->data);
    memcpy(pkt->data, data, pkt->len);
    pkt->is_acl = true;
    pkt->conn_handle = conn_handle;
    if (s_debug) {
        printf("[MOCK ACL TX] conn=0x%04x len=%u\n", conn_handle, (unsigned)len);
    }
    return 0;
}

int radio_mini_sys_send(const uint8_t *data, uint16_t len) {
    (void)data; (void)len;
    s_sys_tx_count++;
    return 0;
}

void radio_mini_set_tx_power(int8_t dbm) { (void)dbm; }
