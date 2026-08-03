/* SPDX-License-Identifier: BSD-3-Clause */
/* Comprehensive miniBLE test suite.
 * Tests all layers: HCI, ATT/GATT, SMP — with mock radio.
 * Run: ./test_miniBLE  (returns 0 on success, non-zero on failure) */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gatt_mini.h"
#include "hci_mini.h"
#include "miniBLE.h"
#include "radio_mini.h"
#include "smp_mini.h"

/* The mock radio replaces the real radio_mini.c at link time */
#include "radio_mini_mock.h"

static int s_passed;
static int s_failed;

#define TEST(name, func)                                                                           \
    do {                                                                                           \
        printf("  %-50s ", name);                                                                  \
        func();                                                                                    \
        printf("PASS\n");                                                                          \
        s_passed++;                                                                                \
    } while (0)

#define FAIL(msg)                                                                                  \
    do {                                                                                           \
        printf("FAIL at %s:%d: %s\n", __FILE__, __LINE__, msg);                                    \
        s_failed++;                                                                                \
        return;                                                                                    \
    } while (0)

#define ASSERT_EQ(a, b)                                                                            \
    do {                                                                                           \
        if ((a) != (b)) {                                                                          \
            printf("FAIL at %s:%d: expected %d got %d\n", __FILE__, __LINE__, (int)(b), (int)(a)); \
            s_failed++;                                                                            \
            return;                                                                                \
        }                                                                                          \
    } while (0)

#define ASSERT_MEM(a, b, n)                                                                        \
    do {                                                                                           \
        if (memcmp((a), (b), (n)) != 0) {                                                          \
            printf("FAIL at %s:%d: memory mismatch\n", __FILE__, __LINE__);                        \
            s_failed++;                                                                            \
            return;                                                                                \
        }                                                                                          \
    } while (0)

/* ========== HCI LAYER TESTS ========== */

static int s_evt_count;
static uint8_t s_last_evt[256];
static uint16_t s_last_evt_len;
static int s_acl_count;
static uint16_t s_last_acl_conn;
static uint8_t s_last_acl[256];
static uint16_t s_last_acl_len;

static void test_evt_cb(const uint8_t *evt, uint16_t len) {
    s_evt_count++;
    s_last_evt_len = len < sizeof(s_last_evt) ? len : sizeof(s_last_evt);
    memcpy(s_last_evt, evt, s_last_evt_len);
}

static void test_acl_cb(uint16_t conn, const uint8_t *data, uint16_t len) {
    s_acl_count++;
    s_last_acl_conn = conn;
    s_last_acl_len = len < sizeof(s_last_acl) ? len : sizeof(s_last_acl);
    memcpy(s_last_acl, data, s_last_acl_len);
}

static void test_hci_setup(void) {
    mock_radio_reset();
    s_evt_count = 0;
    s_acl_count = 0;
    hci_mini_init(test_evt_cb);
    radio_mini_init(hci_mini_radio_rx, NULL);
    hci_mini_set_acl_cb(test_acl_cb);
}

static void inject_cmd_complete(uint16_t opcode, uint8_t status, const uint8_t *params,
                                uint16_t plen) {
    uint8_t evt[6 + plen];
    evt[0] = 0x0E;
    evt[1] = plen + 3;
    evt[2] = 1;
    evt[3] = opcode & 0xFF;
    evt[4] = (opcode >> 8) & 0xFF;
    evt[5] = status;
    if (plen > 0)
        memcpy(evt + 6, params, plen);
    mock_radio_inject_evt(evt, 6 + plen);
}

/* ---- HCI Command Encoding ---- */
static void test_hci_reset(void) {
    test_hci_setup();
    /* Inject cmd complete so sync doesn't time out */
    inject_cmd_complete(0x0C03, 0, NULL, 0);
    int ret = hci_reset();
    ASSERT_EQ(ret, 0);
    const mock_pkt_t *pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x03);
    ASSERT_EQ(pkt->data[1], 0x0C);
}

static void test_hci_set_adv_params(void) {
    test_hci_setup();
    const uint8_t peer[6] = {0};
    hci_le_set_adv_params(0x00A0, 0x00A0, 0, 0, 0, peer, 0x07, 0);
    const mock_pkt_t *pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x06);
    ASSERT_EQ(pkt->data[1], 0x20);
    ASSERT_EQ(pkt->len, 17);
    ASSERT_EQ(pkt->len - 2, 15);
    ASSERT_EQ(pkt->data[2], 0xA0);
    ASSERT_EQ(pkt->data[3], 0x00);
    ASSERT_EQ(pkt->data[4], 0xA0);
    ASSERT_EQ(pkt->data[15], 0x07);
}

static void test_hci_set_adv_enable(void) {
    test_hci_setup();
    hci_le_set_adv_enable(true);
    const mock_pkt_t *pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x0A);
    ASSERT_EQ(pkt->data[1], 0x20);
    ASSERT_EQ(pkt->len, 3);
    ASSERT_EQ(pkt->data[2], 1);
}

static void test_hci_disconnect(void) {
    test_hci_setup();
    hci_disconnect(0x0042, 0x13);
    const mock_pkt_t *pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x06);
    ASSERT_EQ(pkt->data[1], 0x04);
    ASSERT_EQ(pkt->len, 5);
    ASSERT_EQ(pkt->data[2], 0x42);
    ASSERT_EQ(pkt->data[3], 0x00);
    ASSERT_EQ(pkt->data[4], 0x13);
}

static void test_hci_le_rand(void) {
    test_hci_setup();
    uint8_t rand_buf[8];
    int ret = hci_le_rand(rand_buf);
    ASSERT_EQ(ret, -4);
    const mock_pkt_t *pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x17);
    ASSERT_EQ(pkt->data[1], 0x20);

    inject_cmd_complete(0x2017, 0, (uint8_t[]){0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08}, 8);
    ret = hci_le_rand(rand_buf);
    ASSERT_EQ(ret, 0);
    ASSERT_EQ(rand_buf[0], 0x01);
    ASSERT_EQ(rand_buf[7], 0x08);
}

static void test_hci_le_encrypt(void) {
    test_hci_setup();
    uint8_t key[16], plain[16], cipher[16];
    memset(key, 0xAA, 16);
    memset(plain, 0xBB, 16);

    uint8_t resp[16];
    for (int i = 0; i < 16; i++)
        resp[i] = i;
    inject_cmd_complete(0x2018, 0, resp, 16);

    int ret = hci_le_encrypt(key, plain, cipher);
    ASSERT_EQ(ret, 0);
    const mock_pkt_t *pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x18);
    ASSERT_EQ(pkt->data[1], 0x20);
    ASSERT_EQ(pkt->len, 34);
    ASSERT_MEM(pkt->data + 2, key, 16);
    ASSERT_MEM(pkt->data + 18, plain, 16);
    ASSERT_EQ(cipher[0], 0);
    ASSERT_EQ(cipher[15], 15);
}

static void test_hci_event_parsing(void) {
    test_hci_setup();
    uint8_t conn_evt[] = {0x3E, 0x13, 0x01, 0x00, 0x2A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                          0x00, 0x01, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0xC8, 0x00};
    mock_radio_inject_evt(conn_evt, sizeof(conn_evt));
    mock_radio_poll();
    ASSERT_EQ(s_evt_count, 1);
    ASSERT_EQ(s_last_evt[0], 0x3E);
    ASSERT_EQ(s_last_evt[2], 0x01);
}

/* ========== ATT/GATT LAYER TESTS ========== */

static int s_write_count;
static uint16_t s_last_write_handle;
static uint8_t s_last_write_val[64];
static uint16_t s_last_write_len;

static int test_read_handler(uint16_t conn, uint16_t attr, uint8_t *buf, uint16_t *len) {
    (void)conn;
    (void)attr;
    const char *val = "hello";
    memcpy(buf, val, 6);
    *len = 6;
    return 0;
}

static int test_write_handler(uint16_t conn, uint16_t attr, const uint8_t *data, uint16_t len) {
    (void)conn;
    s_write_count++;
    s_last_write_handle = attr;
    s_last_write_len = len < sizeof(s_last_write_val) ? len : sizeof(s_last_write_val);
    memcpy(s_last_write_val, data, s_last_write_len);
    return 0;
}

static const gatt_attr_def_t test_attrs[] = {
    {0x2800, NULL, 0x0001, 0, 0, NULL, NULL},
    {0x2803, NULL, 0x0002, 0, 0, NULL, NULL},
    {0x1001, NULL, 0x0003, GATT_PERM_READ | GATT_PERM_NOTIFY, 64, test_read_handler, NULL},
    {0x2902, NULL, 0x0004, GATT_PERM_READ | GATT_PERM_WRITE, 2, NULL, NULL},
    {0x2803, NULL, 0x0005, 0, 0, NULL, NULL},
    {0x1002, NULL, 0x0006, GATT_PERM_READ | GATT_PERM_WRITE, 20, NULL, test_write_handler},
};

static void test_gatt_setup(void) {
    mock_radio_reset();
    gatt_mini_init();
    s_write_count = 0;
    s_last_write_handle = 0;
    s_last_write_len = 0;
    memset(s_last_write_val, 0, sizeof(s_last_write_val));
}

static void test_gatt_mtu(void) {
    test_gatt_setup();
    uint8_t mtu_req[] = {0x02, 0xFB, 0x00};
    gatt_mini_process_acl(0x0042, mtu_req, 3);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->conn_handle, 0x0042);
    ASSERT_EQ(pkt->data[2], 0x04);
    ASSERT_EQ(pkt->data[3], 0x00);
    ASSERT_EQ(pkt->data[4], 0x03);
    ASSERT_EQ(pkt->data[5], 0xF7);
    ASSERT_EQ(pkt->data[6], 0x00);
}

static void test_gatt_read_by_group(void) {
    test_gatt_setup();
    gatt_mini_register_service(
        &(gatt_service_t){.service_handle = 0x0001, .num_attrs = 6, .attrs = test_attrs});
    uint8_t req[] = {0x10, 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x28};
    gatt_mini_process_acl(0x0042, req, 7);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x11);
    ASSERT_EQ(pkt->data[5], 0x06);
    ASSERT_EQ(pkt->data[6], 0x01);
    ASSERT_EQ(pkt->data[7], 0x00);
    ASSERT_EQ(pkt->data[8], 0x06);
    ASSERT_EQ(pkt->data[9], 0x00);
}

static void test_gatt_read_req(void) {
    test_gatt_setup();
    gatt_mini_register_service(
        &(gatt_service_t){.service_handle = 0x0001, .num_attrs = 6, .attrs = test_attrs});
    uint8_t req[] = {0x0A, 0x03, 0x00};
    gatt_mini_process_acl(0x0042, req, 3);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x0B);
    ASSERT_EQ(pkt->data[5], 'h');
    ASSERT_EQ(pkt->data[6], 'e');
    ASSERT_EQ(pkt->data[7], 'l');
}

static void test_gatt_write_req(void) {
    test_gatt_setup();
    gatt_mini_register_service(
        &(gatt_service_t){.service_handle = 0x0001, .num_attrs = 6, .attrs = test_attrs});
    uint8_t req[] = {0x12, 0x06, 0x00, 't', 'e', 's', 't'};
    gatt_mini_process_acl(0x0042, req, 7);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x13);
    ASSERT_EQ(s_write_count, 1);
    ASSERT_EQ(s_last_write_handle, 0x0006);
    ASSERT_EQ(s_last_write_val[0], 't');
}

static void test_gatt_write_cccd(void) {
    test_gatt_setup();
    gatt_mini_register_service(
        &(gatt_service_t){.service_handle = 0x0001, .num_attrs = 6, .attrs = test_attrs});
    uint8_t req[] = {0x12, 0x04, 0x00, 0x01, 0x00};
    gatt_mini_process_acl(0x0042, req, 5);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x13);
}

static void test_gatt_notify(void) {
    test_gatt_setup();
    uint8_t data[] = {0xAA, 0xBB};
    int ret = gatt_mini_send_notify(0x0042, 0x0003, data, 2);
    ASSERT_EQ(ret, 0);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->conn_handle, 0x0042);
    ASSERT_EQ(pkt->data[2], 0x04);
    ASSERT_EQ(pkt->data[3], 0x00);
    ASSERT_EQ(pkt->data[4], 0x05);
    ASSERT_EQ(pkt->data[5], 0x00);
    ASSERT_EQ(pkt->data[6], 0x04);
    ASSERT_EQ(pkt->data[7], 0x00);
    ASSERT_EQ(pkt->data[8], 0x1B);
    ASSERT_EQ(pkt->data[9], 0x03);
    ASSERT_EQ(pkt->data[10], 0x00);
    ASSERT_EQ(pkt->data[11], 0xAA);
    ASSERT_EQ(pkt->data[12], 0xBB);
}

/* ---- 128-bit UUID discovery ---- */

static const uint8_t test_uuid128_svc[16] = {0x00, 0x00, 0x18, 0x0F, 0x00, 0x00, 0x10, 0x00,
                                             0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB};

static void test_gatt_read_by_group_128(void) {
    test_gatt_setup();
    static const gatt_attr_def_t attrs128[] = {
        {0x2800, test_uuid128_svc, 0x0001, 0, 0, NULL, NULL},
        {0x2803, NULL, 0x0002, 0, 0, NULL, NULL},
        {0x2B88, NULL, 0x0003, GATT_PERM_READ, 64, test_read_handler, NULL},
    };
    gatt_mini_register_service(
        &(gatt_service_t){.service_handle = 0x0001, .num_attrs = 3, .attrs = attrs128});
    uint8_t req[] = {0x10, 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x28};
    gatt_mini_process_acl(0x0042, req, 7);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    /* elem size = 4 + 16 = 20 */
    ASSERT_EQ(pkt->data[4], 0x11);
    ASSERT_EQ(pkt->data[5], 20);
    ASSERT_EQ(pkt->data[6], 0x01);
    ASSERT_EQ(pkt->data[7], 0x00);
    ASSERT_EQ(pkt->data[8], 0x03);
    ASSERT_EQ(pkt->data[9], 0x00);
    ASSERT_MEM(pkt->data + 10, test_uuid128_svc, 16);
}

static void test_gatt_find_info_128(void) {
    test_gatt_setup();
    static const gatt_attr_def_t attrs128[] = {
        {0x2800, test_uuid128_svc, 0x0001, 0, 0, NULL, NULL},
        {0x2803, NULL, 0x0002, 0, 0, NULL, NULL},
        {0x2B88, NULL, 0x0003, GATT_PERM_READ, 64, test_read_handler, NULL},
    };
    gatt_mini_register_service(
        &(gatt_service_t){.service_handle = 0x0001, .num_attrs = 3, .attrs = attrs128});
    uint8_t req[] = {0x04, 0x01, 0x00, 0xFF, 0xFF};
    gatt_mini_process_acl(0x0042, req, 5);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x05);
    ASSERT_EQ(pkt->data[5], 0x02); /* format 2 = 128-bit */
    /* handle 0x0001 + 16-byte UUID */
    ASSERT_EQ(pkt->data[6], 0x01);
    ASSERT_EQ(pkt->data[7], 0x00);
    ASSERT_MEM(pkt->data + 8, test_uuid128_svc, 16);
}

/* ---- Long reads (Read Blob) ---- */

static void test_gatt_read_blob(void) {
    test_gatt_setup();
    gatt_mini_register_service(
        &(gatt_service_t){.service_handle = 0x0001, .num_attrs = 6, .attrs = test_attrs});
    /* "hello" (6 bytes) read at offset 2 -> "llo" */
    uint8_t req[] = {0x0C, 0x03, 0x00, 0x02, 0x00};
    gatt_mini_process_acl(0x0042, req, 5);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x0D);
    ASSERT_EQ(pkt->data[5], 'l');
    ASSERT_EQ(pkt->data[6], 'l');
    ASSERT_EQ(pkt->data[7], 'o');
}

/* ---- Long writes (Prepare/Execute) ---- */

static void test_gatt_long_write(void) {
    test_gatt_setup();
    gatt_mini_register_service(
        &(gatt_service_t){.service_handle = 0x0001, .num_attrs = 6, .attrs = test_attrs});
    /* First chunk: offset 0, "AB" */
    uint8_t prep1[] = {0x16, 0x06, 0x00, 0x00, 0x00, 'A', 'B'};
    gatt_mini_process_acl(0x0042, prep1, 7);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x17);
    ASSERT_EQ(pkt->data[5], 0x06);
    ASSERT_EQ(pkt->data[6], 0x00);
    ASSERT_EQ(pkt->data[7], 0x00);
    ASSERT_EQ(pkt->data[8], 0x00);
    /* Second chunk: offset 2, "CD" */
    uint8_t prep2[] = {0x16, 0x06, 0x00, 0x02, 0x00, 'C', 'D'};
    gatt_mini_process_acl(0x0042, prep2, 7);
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x17);
    ASSERT_EQ(pkt->data[7], 0x02);
    /* Execute write */
    uint8_t exec[] = {0x18, 0x01};
    gatt_mini_process_acl(0x0042, exec, 2);
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x19);
    ASSERT_EQ(s_write_count, 1);
    ASSERT_EQ(s_last_write_handle, 0x0006);
    ASSERT_EQ(s_last_write_len, 4);
    ASSERT_MEM(s_last_write_val, "ABCD", 4);
}

/* ---- Indications ---- */

static void test_gatt_indicate(void) {
    test_gatt_setup();
    uint8_t data[] = {0x11, 0x22, 0x33};
    int ret = gatt_mini_send_indicate(0x0042, 0x0003, data, 3);
    ASSERT_EQ(ret, 0);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x06); /* L2CAP len: 3 ATT bytes + 3 header */
    ASSERT_EQ(pkt->data[5], 0x00);
    ASSERT_EQ(pkt->data[8], 0x1D); /* ATT Handle Value Indication */
    ASSERT_EQ(pkt->data[9], 0x03);
    ASSERT_EQ(pkt->data[10], 0x00);
    ASSERT_EQ(pkt->data[11], 0x11);
    ASSERT_EQ(pkt->data[12], 0x22);
    ASSERT_EQ(pkt->data[13], 0x33);
}

/* ========== SMP LAYER TESTS ========== */

static void test_smp_pairing_req(void) {
    mock_radio_reset();
    smp_mini_init(&(smp_config_t){.io_caps = 3,
                                  .oob_flag = 0,
                                  .auth_req = 1,
                                  .max_key_size = 16,
                                  .init_key_dist = 2,
                                  .resp_key_dist = 3});
    hci_mini_init(test_evt_cb);
    uint8_t req[] = {0x01, 0x03, 0x00, 0x01, 0x10, 0x02, 0x03};
    smp_mini_process_pdu(0x0042, req, 7);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[2], 0x06);
    ASSERT_EQ(pkt->data[3], 0x00);
    ASSERT_EQ(pkt->data[4], 0x02);
    ASSERT_EQ(pkt->data[5], 0x03);
    ASSERT_EQ(pkt->data[6], 0x00);
}

static void test_smp_pairing_flow(void) {
    mock_radio_reset();
    hci_mini_init(test_evt_cb);
    smp_mini_init(&(smp_config_t){.io_caps = 3,
                                  .oob_flag = 0,
                                  .auth_req = 1,
                                  .max_key_size = 16,
                                  .init_key_dist = 0,
                                  .resp_key_dist = 0});

    uint8_t pair_req[] = {0x01, 0x03, 0x00, 0x01, 0x10, 0x00, 0x00};
    smp_mini_process_pdu(0x0042, pair_req, 7);
    ASSERT_EQ(mock_radio_acl_send_count(), 1);

    uint8_t confirm_req[] = {0x03, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    smp_mini_process_pdu(0x0042, confirm_req, 17);
    ASSERT_EQ(mock_radio_acl_send_count(), 2);

    /* RANDOM handler runs AES confirm-check + STK + rand via sync HCI.
     * Inject zero responses so the flow is deterministic: AES(0, mrand) = 0
     * matches the all-zero mconfirm from the confirm PDU above. */
    uint8_t aes_zero[16] = {0};
    uint8_t rand_zero[8] = {0};
    inject_cmd_complete(0x2017, 0, rand_zero, 8);
    inject_cmd_complete(0x2018, 0, aes_zero, 16);
    inject_cmd_complete(0x2018, 0, aes_zero, 16);

    uint8_t rand_req[] = {0x04, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    smp_mini_process_pdu(0x0042, rand_req, 17);
    /* RANDOM rsp + ENCRYPT_INFO rsp = 2 more ACL packets */
    ASSERT_EQ(mock_radio_acl_send_count(), 4);
}

/* ========== END-TO-END SCENARIO TESTS ========== */

static void test_scenario_adv_connect_disconnect(void) {
    mock_radio_reset();
    hci_mini_init(test_evt_cb);

    mini_ble_err_t ret = mini_ble_adv_start(200);
    ASSERT_EQ(ret, MINI_BLE_OK);

    ret = mini_ble_adv_stop();
    ASSERT_EQ(ret, MINI_BLE_OK);
}

static void test_scenario_connection_handle(void) {
    mock_radio_reset();
    s_evt_count = 0;
    hci_mini_init(test_evt_cb);
    radio_mini_init(hci_mini_radio_rx, NULL);

    uint8_t conn_evt[] = {0x3E, 0x13, 0x01, 0x00, 0x2A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                          0x00, 0x01, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0xC8, 0x00};
    mock_radio_inject_evt(conn_evt, sizeof(conn_evt));
    mock_radio_poll();
    ASSERT_EQ(s_evt_count, 1);
}

/* ========== MAIN ========== */

int main(void) {
    printf("\n=== miniBLE Test Suite ===\n\n");

    printf("--- HCI Layer ---\n");
    TEST("hci_reset", test_hci_reset);
    TEST("hci_set_adv_params", test_hci_set_adv_params);
    TEST("hci_set_adv_enable", test_hci_set_adv_enable);
    TEST("hci_disconnect", test_hci_disconnect);
    TEST("hci_le_rand", test_hci_le_rand);
    TEST("hci_le_encrypt", test_hci_le_encrypt);
    TEST("hci_event_parsing", test_hci_event_parsing);

    printf("\n--- ATT/GATT Layer ---\n");
    TEST("gatt_mtu", test_gatt_mtu);
    TEST("gatt_read_by_group", test_gatt_read_by_group);
    TEST("gatt_read_by_group_128", test_gatt_read_by_group_128);
    TEST("gatt_find_info_128", test_gatt_find_info_128);
    TEST("gatt_read_req", test_gatt_read_req);
    TEST("gatt_read_blob", test_gatt_read_blob);
    TEST("gatt_write_req", test_gatt_write_req);
    TEST("gatt_write_cccd", test_gatt_write_cccd);
    TEST("gatt_long_write", test_gatt_long_write);
    TEST("gatt_notify", test_gatt_notify);
    TEST("gatt_indicate", test_gatt_indicate);

    printf("\n--- SMP Layer ---\n");
    TEST("smp_pairing_req", test_smp_pairing_req);
    TEST("smp_pairing_flow", test_smp_pairing_flow);

    printf("\n--- End-to-End Scenarios ---\n");
    TEST("scenario_adv_connect", test_scenario_adv_connect_disconnect);
    TEST("scenario_conn_handle", test_scenario_connection_handle);

    printf("\n=== Results: %d passed, %d failed ===\n\n", s_passed, s_failed);
    return s_failed > 0 ? 1 : 0;
}
