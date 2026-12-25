/* SPDX-License-Identifier: BSD-3-Clause */
/* Comprehensive miniBLE test suite.
 * Tests all layers: HCI, ATT/GATT, SMP — with mock radio.
 * Run: ./test_miniBLE  (returns 0 on success, non-zero on failure) */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ble_ids.h" /* names + UUID byte arrays, single-sourced from tools/ble_ids.py */
#include "ble_mini_kdp.h"
#include "gatt_mini.h"
#include "hci_mini.h"
#include "iso_codec.h"
#include "kdp_stream.h"
#include "kdp_uplink.h"
#include "kin_input.h"
#include "le_audio_services.h"
#include "miniBLE.h"
#include "mini_cig.h"
#include "mini_iso.h"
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

#define ASSERT(cond)                                                                               \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            printf("FAIL at %s:%d: assertion failed\n", __FILE__, __LINE__);                       \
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

/* miniBLE application-level event capture (mini_ble_init callback). */
static mini_ble_evt_t s_app_evt;
static int s_app_evt_count;

__attribute__((unused)) static void test_app_cb(const mini_ble_evt_t *evt) {
    s_app_evt = *evt;
    s_app_evt_count++;
}

/* SMP pairing callback capture (smp_mini_set_pairing_cb). */
static int s_pairing_cb_count;
static uint16_t s_pairing_cb_conn;
static uint8_t s_pairing_cb_status;

__attribute__((unused)) static void test_pairing_cb(uint16_t conn, uint8_t status) {
    s_pairing_cb_count++;
    s_pairing_cb_conn = conn;
    s_pairing_cb_status = status;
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

/* ---- ISO (LE Audio) HCI command encoding ---- */

static void test_hci_le_set_cig_params(void) {
    test_hci_setup();
    static const hci_cis_params_t cis = {
        .cis_id = 0x00,
        .max_sdu_c_to_p = 40,
        .max_sdu_p_to_c = 0,
        .max_pdu_c_to_p = 6,
        .max_pdu_p_to_c = 0,
        .phy_c_to_p = HCI_ISO_PHY_2M,
        .phy_p_to_c = HCI_ISO_PHY_2M,
        .max_burst_c_to_p = 1,
        .max_burst_p_to_c = 0,
    };
    const hci_cig_params_t cig = {
        .cig_id = 0x00,
        .sdu_interval_c_to_p = 10000,
        .sdu_interval_p_to_c = 0,
        .worst_case_sca = 0,
        .packing = HCI_ISO_PACKING_SEQUENTIAL,
        .framing = HCI_ISO_FRAMING_UNFRAMED,
        .max_transport_latency_c_to_p = 20,
        .max_transport_latency_p_to_c = 0,
        .num_cis = 1,
        .cis = &cis,
    };
    int ret = hci_le_set_cig_params(&cig);
    ASSERT_EQ(ret, 0);
    const mock_pkt_t *pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x4B);
    ASSERT_EQ(pkt->data[1], 0x20);
    /* 15-byte header + 11-byte CIS block = 26 payload bytes */
    ASSERT_EQ(pkt->len, 28);
    /* CIG ID (payload[0] -> data[2]) */
    ASSERT_EQ(pkt->data[2], 0x00);
    /* SDU_Interval_C_To_P = 10000 (0x10 0x27 0x00 LE) -> payload[1..3] */
    ASSERT_EQ(pkt->data[3], 0x10);
    ASSERT_EQ(pkt->data[4], 0x27);
    ASSERT_EQ(pkt->data[5], 0x00);
    /* packing (payload[8]), framing (payload[9]) */
    ASSERT_EQ(pkt->data[10], HCI_ISO_PACKING_SEQUENTIAL);
    ASSERT_EQ(pkt->data[11], HCI_ISO_FRAMING_UNFRAMED);
    /* Num_CIS (payload[14]) */
    ASSERT_EQ(pkt->data[16], 1);
    /* per-CIS block starts at payload[15] -> data[17] */
    ASSERT_EQ(pkt->data[17], 0x00); /* CIS_ID */
    ASSERT_EQ(pkt->data[18], 0x28); /* Max_SDU_C_To_P lo = 40 */
    ASSERT_EQ(pkt->data[19], 0x00);
    ASSERT_EQ(pkt->data[22], 0x06);           /* Max_PDU_C_To_P */
    ASSERT_EQ(pkt->data[24], HCI_ISO_PHY_2M); /* PHY_C_To_P */
    ASSERT_EQ(pkt->data[26], 0x01);           /* Max_Burst_C_To_P */
}

static void test_hci_le_create_cis(void) {
    test_hci_setup();
    const hci_cis_conn_t cis[] = {
        {.cis_handle = 0x0040, .acl_handle = 0x0002},
    };
    int ret = hci_le_create_cis(1, cis);
    ASSERT_EQ(ret, 0);
    const mock_pkt_t *pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x4D);
    ASSERT_EQ(pkt->data[1], 0x20);
    ASSERT_EQ(pkt->len, 7); /* 1 + 4 */
    ASSERT_EQ(pkt->data[2], 1);
    ASSERT_EQ(pkt->data[3], 0x40);
    ASSERT_EQ(pkt->data[4], 0x00);
    ASSERT_EQ(pkt->data[5], 0x02);
    ASSERT_EQ(pkt->data[6], 0x00);
}

static void test_hci_le_remove_cig_accept_reject(void) {
    test_hci_setup();
    hci_le_remove_cig(0x03);
    const mock_pkt_t *pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x4E);
    ASSERT_EQ(pkt->data[1], 0x20);
    ASSERT_EQ(pkt->len, 3);
    ASSERT_EQ(pkt->data[2], 0x03);

    hci_le_accept_cis_request(0x0041);
    pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x4F);
    ASSERT_EQ(pkt->len, 4);
    ASSERT_EQ(pkt->data[2], 0x41);

    hci_le_reject_cis_request(0x0041, 0x0D);
    pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x50);
    ASSERT_EQ(pkt->len, 5);
    ASSERT_EQ(pkt->data[4], 0x0D);
}

static void test_hci_le_create_bis(void) {
    test_hci_setup();
    const hci_big_params_t big = {
        .big_handle = 0x00,
        .adv_handle = 0x01,
        .num_bis = 2,
        .sdu_interval = 10000,
        .max_sdu = 40,
        .max_transport_latency = 20,
        .rtn = 2,
        .phy = HCI_ISO_PHY_2M,
        .packing = HCI_ISO_PACKING_SEQUENTIAL,
        .framing = HCI_ISO_FRAMING_UNFRAMED,
        .encryption = 0,
        .broadcast_code = NULL,
    };
    int ret = hci_le_create_bis(&big);
    ASSERT_EQ(ret, 0);
    const mock_pkt_t *pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x51);
    ASSERT_EQ(pkt->data[1], 0x20);
    ASSERT_EQ(pkt->len, 33); /* 31 payload */
    /* payload[0..] = data[2..] */
    ASSERT_EQ(pkt->data[2], 0x00);            /* BIG_Handle */
    ASSERT_EQ(pkt->data[3], 0x01);            /* Advertising_Handle */
    ASSERT_EQ(pkt->data[4], 0x02);            /* Num_BIS */
    ASSERT_EQ(pkt->data[5], 0x10);            /* SDU_Interval lo (payload[3]) */
    ASSERT_EQ(pkt->data[8], 0x28);            /* Max_SDU lo = 40 (payload[6]) */
    ASSERT_EQ(pkt->data[10], 0x14);           /* Max_Transport_Latency lo = 20 (payload[8]) */
    ASSERT_EQ(pkt->data[12], 0x02);           /* RTN (payload[10]) */
    ASSERT_EQ(pkt->data[13], HCI_ISO_PHY_2M); /* PHY (payload[11]) */
    ASSERT_EQ(pkt->data[14], HCI_ISO_PACKING_SEQUENTIAL); /* Packing (payload[12]) */
    ASSERT_EQ(pkt->data[16], 0x00);                       /* Encryption = 0 (payload[14]) */
}

static void test_hci_le_big_create_sync(void) {
    test_hci_setup();
    const uint8_t bis[] = {1, 2};
    int ret = hci_le_big_create_sync(0x00, 0x0060, 0, NULL, 0, 1000, 2, bis);
    ASSERT_EQ(ret, 0);
    const mock_pkt_t *pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x6B);
    ASSERT_EQ(pkt->data[1], 0x20);
    /* 24-byte header + 2 BIS */
    ASSERT_EQ(pkt->len, 28);
    ASSERT_EQ(pkt->data[2], 0x00); /* BIG_Handle */
    ASSERT_EQ(pkt->data[3], 0x60); /* Sync_Handle lo */
    ASSERT_EQ(pkt->data[5], 0x00); /* Encryption = 0 */
    /* Broadcast_Code zeroed when not encrypted, at offset 6..21 */
    for (int i = 6; i < 22; i++)
        ASSERT_EQ(pkt->data[i], 0);
    ASSERT_EQ(pkt->data[22], 0x00); /* MSE */
    ASSERT_EQ(pkt->data[23], 0xE8); /* BIG_Sync_Timeout lo = 1000 */
    ASSERT_EQ(pkt->data[24], 0x03);
    ASSERT_EQ(pkt->data[25], 0x02); /* Num_BIS */
    ASSERT_EQ(pkt->data[26], 1);
    ASSERT_EQ(pkt->data[27], 2);
}

static void test_hci_le_setup_iso_data_path(void) {
    test_hci_setup();
    const uint8_t delay[3] = {0x00, 0x00, 0x00};
    /* LC3: coding format 0x06, company 0, vendor 0, no codec config */
    int ret = hci_le_setup_iso_data_path(0x0040, HCI_ISO_PATH_DIR_OUTPUT, HCI_ISO_PATH_HCI,
                                         HCI_CODING_FORMAT_LC3, 0x0000, 0x0000, delay, NULL, 0);
    ASSERT_EQ(ret, 0);
    const mock_pkt_t *pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x52);
    ASSERT_EQ(pkt->data[1], 0x20);
    /* 13-byte fixed payload + 0 config */
    ASSERT_EQ(pkt->len, 15);
    ASSERT_EQ(pkt->data[2], 0x40); /* Connection_Handle lo */
    ASSERT_EQ(pkt->data[4], HCI_ISO_PATH_DIR_OUTPUT);
    ASSERT_EQ(pkt->data[5], HCI_ISO_PATH_HCI);
    ASSERT_EQ(pkt->data[6], HCI_CODING_FORMAT_LC3);
    ASSERT_EQ(pkt->data[7], 0x00);  /* Company_ID lo */
    ASSERT_EQ(pkt->data[9], 0x00);  /* Vendor_Codec_ID lo */
    ASSERT_EQ(pkt->data[12], 0x00); /* Controller_Delay[2] */
    ASSERT_EQ(pkt->data[13], 0x00); /* Codec_Config_Length = 0 */
}

static void test_hci_le_remove_iso_data_path(void) {
    test_hci_setup();
    int ret = hci_le_remove_iso_data_path(0x0040, HCI_ISO_PATH_DIR_INPUT);
    ASSERT_EQ(ret, 0);
    const mock_pkt_t *pkt = mock_radio_last_hci();
    ASSERT_EQ(pkt->data[0], 0x53);
    ASSERT_EQ(pkt->data[1], 0x20);
    ASSERT_EQ(pkt->len, 5);
    ASSERT_EQ(pkt->data[4], HCI_ISO_PATH_DIR_INPUT);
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

/* Recovery-audit F1b closure: successful peer READ_REQ / WRITE_REQ / WRITE_CMD
 * (and the CCCD write path) must raise the activity callback; permission-
 * error responses must NOT (errors are not link-health signals). The host
 * turns these into MINI_BLE_EVT_READ/WRITE for on_link_activity. */
static unsigned int s_act_count;
static uint16_t s_act_conn;
static bool s_act_is_read;
static void test_att_activity_cb(uint16_t conn, bool is_read) {
    s_act_count++;
    s_act_conn = conn;
    s_act_is_read = is_read;
}

static void test_gatt_activity_events(void) {
    test_gatt_setup();
    gatt_mini_set_activity_cb(test_att_activity_cb);
    gatt_mini_register_service(
        &(gatt_service_t){.service_handle = 0x0001, .num_attrs = 6, .attrs = test_attrs});

    /* Read: activity with is_read=true. */
    uint8_t read_req[] = {0x0A, 0x03, 0x00};
    gatt_mini_process_acl(0x0042, read_req, 3);
    ASSERT_EQ(s_act_count, 1U);
    ASSERT_EQ(s_act_conn, 0x0042U);
    ASSERT_EQ(s_act_is_read, true);

    /* Write to the writable attr: activity with is_read=false. */
    uint8_t wr_req[] = {0x12, 0x06, 0x00, 't', 'e', 's', 't'};
    gatt_mini_process_acl(0x0042, wr_req, 7);
    ASSERT_EQ(s_act_count, 2U);
    ASSERT_EQ(s_act_is_read, false);

    /* CCCD write path: also activity, is_read=false. */
    uint8_t cccd[] = {0x12, 0x04, 0x00, 0x01, 0x00};
    gatt_mini_process_acl(0x0042, cccd, 5);
    ASSERT_EQ(s_act_count, 3U);
    ASSERT_EQ(s_act_is_read, false);

    /* Write-without-response to the writable attr: activity too. */
    uint8_t wcmd[] = {0x52, 0x06, 0x00, 'x'};
    gatt_mini_process_acl(0x0042, wcmd, 4);
    ASSERT_EQ(s_act_count, 4U);

    /* Write to a read-only attr (0x0003, READ|NOTIFY only): WRITE_NOT_PERM
     * error response, and NO activity — errors are not health signals. */
    uint8_t bad[] = {0x12, 0x03, 0x00, 'z'};
    gatt_mini_process_acl(0x0042, bad, 4);
    ASSERT_EQ(s_act_count, 4U);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x01); /* ATT Error Response */
}

static void test_gatt_notify(void) {
    test_gatt_setup();
    gatt_mini_register_service(
        &(gatt_service_t){.service_handle = 0x0001, .num_attrs = 6, .attrs = test_attrs});
    /* CCCD gate (P1): gatt_mini_send_notify() only fires when the client has
     * subscribed. Subscribe notify (0x0001) on the CCCD at value handle + 1
     * (0x0004) first so the gated send actually goes out. */
    uint8_t cccd[] = {0x12, 0x04, 0x00, 0x01, 0x00};
    gatt_mini_process_acl(0x0042, cccd, sizeof(cccd));
    uint8_t data[] = {0xAA, 0xBB};
    int ret = gatt_mini_send_notify(0x0042, 0x0003, data, 2);
    ASSERT_EQ(ret, 0);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->conn_handle, 0x0042);
    /* Single L2CAP frame: [len 2][CID 0x0004][ATT 0x1B][handle][data] — the
     * send path no longer double-wraps (the mock records the frame passed to
     * radio_mini_acl_send directly). */
    ASSERT_EQ(pkt->data[0], 0x05); /* L2CAP len: 3 ATT + 2 data */
    ASSERT_EQ(pkt->data[1], 0x00);
    ASSERT_EQ(pkt->data[2], 0x04); /* CID 0x0004 (ATT) */
    ASSERT_EQ(pkt->data[3], 0x00);
    ASSERT_EQ(pkt->data[4], 0x1B); /* Handle Value Notification */
    ASSERT_EQ(pkt->data[5], 0x03); /* handle 0x0003 */
    ASSERT_EQ(pkt->data[6], 0x00);
    ASSERT_EQ(pkt->data[7], 0xAA);
    ASSERT_EQ(pkt->data[8], 0xBB);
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

/* ---- Bounded responses / global handle slots (audit finding 1) ---- */

static const gatt_attr_def_t shared_slot_attrs[] = {
    {0x2800, NULL, 0x0000, 0, 0, NULL, NULL},
    {0x2803, NULL, 0x0000, 0, 0, NULL, NULL},
    {0x1001, NULL, 0x0000, GATT_PERM_READ | GATT_PERM_WRITE, 16, NULL, NULL},
};
static gatt_service_t shared_slot_a = {
    .service_handle = 0x0001, .num_attrs = 3, .attrs = shared_slot_attrs};
static gatt_service_t shared_slot_b = {
    .service_handle = 0x000C, .num_attrs = 3, .attrs = shared_slot_attrs};

/* Two services with the same local attribute indices must not share value
 * storage: per-handle pools are indexed by global handle. */
static void test_gatt_global_handle_indexing(void) {
    test_gatt_setup();
    gatt_mini_register_service(&shared_slot_a);
    gatt_mini_register_service(&shared_slot_b);

    uint8_t write_b[] = {0x12, 0x0E, 0x00, 0xA5, 0x5A};
    gatt_mini_process_acl(0x0042, write_b, sizeof(write_b));
    ASSERT_EQ(mock_radio_last_acl()->data[4], 0x13);

    uint8_t read_a[] = {0x0A, 0x03, 0x00};
    gatt_mini_process_acl(0x0042, read_a, sizeof(read_a));
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x0B);
    ASSERT_EQ(pkt->len, 4U + 1U); /* unwritten service A value is empty */

    uint8_t read_b[] = {0x0A, 0x0E, 0x00};
    gatt_mini_process_acl(0x0042, read_b, sizeof(read_b));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[5], 0xA5);
    ASSERT_EQ(pkt->data[6], 0x5A);
}

static int oversize_read_cb(uint16_t conn, uint16_t attr, uint8_t *buf, uint16_t *len) {
    (void)conn;
    (void)attr;
    memset(buf, 0x5A, 255);
    *len = 300; /* deliberately oversize */
    return 0;
}

static const gatt_attr_def_t oversize_attrs[] = {
    {0x2800, NULL, 0x0000, 0, 0, NULL, NULL},
    {0x1001, NULL, 0x0000, GATT_PERM_READ, 0, oversize_read_cb, NULL},
};
static gatt_service_t oversize_svc = {
    .service_handle = 0x0001, .num_attrs = 2, .attrs = oversize_attrs};

/* A malicious/buggy read callback reporting >255 bytes must not enlarge the
 * ATT response past the 256-byte response buffer. */
static void test_gatt_oversize_read_response(void) {
    test_gatt_setup();
    gatt_mini_register_service(&oversize_svc);
    uint8_t req[] = {0x0A, 0x02, 0x00};
    gatt_mini_process_acl(0x0042, req, sizeof(req));
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x0B);
    ASSERT_EQ(pkt->len, 4U + 256U);
    ASSERT_EQ(pkt->data[5], 0x5A);
}

static const gatt_attr_def_t many_uuid_attrs[12] = {
    {0x2800, test_uuid128_svc, 0x0000, 0, 0, NULL, NULL},
    {0x2803, test_uuid128_svc, 0x0000, 0, 0, NULL, NULL},
    {0x2B88, test_uuid128_svc, 0, 0, 0, NULL, NULL},
    {0x2B89, test_uuid128_svc, 0, 0, 0, NULL, NULL},
    {0x2B8A, test_uuid128_svc, 0, 0, 0, NULL, NULL},
    {0x2B8B, test_uuid128_svc, 0, 0, 0, NULL, NULL},
    {0x2B8C, test_uuid128_svc, 0, 0, 0, NULL, NULL},
    {0x2B8D, test_uuid128_svc, 0, 0, 0, NULL, NULL},
    {0x2B8E, test_uuid128_svc, 0, 0, 0, NULL, NULL},
    {0x2B8F, test_uuid128_svc, 0, 0, 0, NULL, NULL},
    {0x2B90, test_uuid128_svc, 0, 0, 0, NULL, NULL},
    {0x2B91, test_uuid128_svc, 0, 0, 0, NULL, NULL},
};
static gatt_service_t many_uuid_svcs[4] = {
    {.service_handle = 0x0001, .num_attrs = 12, .attrs = many_uuid_attrs},
    {.service_handle = 0x000D, .num_attrs = 12, .attrs = many_uuid_attrs},
    {.service_handle = 0x0019, .num_attrs = 12, .attrs = many_uuid_attrs},
    {.service_handle = 0x0025, .num_attrs = 12, .attrs = many_uuid_attrs},
};

/* 48 UUID128 entries would need 864 bytes: the 512-byte FIND_INFO response
 * must stop cleanly on an element boundary. */
static void test_gatt_find_info_bounded(void) {
    test_gatt_setup();
    for (size_t i = 0U; i < sizeof(many_uuid_svcs) / sizeof(many_uuid_svcs[0]); i++)
        gatt_mini_register_service(&many_uuid_svcs[i]);
    uint8_t req[] = {0x04, 0x01, 0x00, 0xFF, 0xFF};
    gatt_mini_process_acl(0x0042, req, sizeof(req));
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x05);
    ASSERT_EQ(pkt->data[5], 0x02); /* 128-bit format */
    ASSERT_EQ(pkt->data[6], 0x01); /* first handle */
    ASSERT(pkt->len <= 4U + 512U);
    ASSERT_EQ((pkt->len - 6U) % 18U, 0U); /* whole handle+UUID elements only */
}

/* 16 x 128-bit char declarations are 16 x 18 = 288 bytes of elements: only
 * 14 fit in the 256-byte ATT buffer (254 bytes after its 2-byte header).
 * The 15th must be dropped whole, never leaving an orphaned 2-byte handle. */
static void test_gatt_read_by_type_bounded(void) {
    test_gatt_setup();
    gatt_attr_def_t decl_attrs[16];
    for (size_t i = 0U; i < sizeof(decl_attrs) / sizeof(decl_attrs[0]); i++)
        decl_attrs[i] =
            (gatt_attr_def_t){GATT_UUID_CHAR_DECL, test_uuid128_svc, 0x0000, 0, 0, NULL, NULL};
    gatt_service_t svc = {.service_handle = 0x0001, .num_attrs = 16, .attrs = decl_attrs};
    gatt_mini_register_service(&svc);
    uint8_t req[21] = {0x08, 0x01, 0x00, 0xFF, 0xFF};
    memcpy(req + 5, test_uuid128_svc, 16);
    gatt_mini_process_acl(0x0042, req, sizeof(req));
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x09);
    ASSERT_EQ(pkt->data[5], 18U); /* handle + 128-bit UUID */
    ASSERT_EQ(pkt->len, 4U + 254U);
    ASSERT_EQ((pkt->len - 6U) % pkt->data[5], 0U); /* whole elements only */
}

static const gatt_attr_def_t prep_attrs[] = {
    {0x2800, NULL, 0x0000, 0, 0, NULL, NULL},
    {0x1002, NULL, 0x0000, GATT_PERM_WRITE, 20, NULL, NULL},
};
static gatt_service_t prep_svc = {.service_handle = 0x0001, .num_attrs = 2, .attrs = prep_attrs};

/* Prepare-write echo is bounded by MAX_PREP_LEN+5 (no VLA); an oversize
 * fragment is rejected with ATT Invalid Offset. */
static void test_gatt_prep_write_bounded(void) {
    uint8_t req[5U + 248U];

    test_gatt_setup();
    gatt_mini_register_service(&prep_svc);
    memset(req, 0xA5, sizeof(req));
    req[0] = 0x16;
    req[1] = 0x02;
    req[2] = 0x00;
    req[3] = 0x00;
    req[4] = 0x00;
    gatt_mini_process_acl(0x0042, req, 5U + 247U);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x17);
    ASSERT_EQ(pkt->len, 4U + 5U + 247U);
    ASSERT_EQ(pkt->data[9], 0xA5);

    test_gatt_setup();
    gatt_mini_register_service(&prep_svc);
    gatt_mini_process_acl(0x0042, req, sizeof(req));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x01); /* ATT Error Response */
    ASSERT_EQ(pkt->data[8], 0x07); /* Invalid Offset */
}

/* ---- Indications ---- */

static void test_gatt_indicate(void) {
    test_gatt_setup();
    gatt_mini_register_service(
        &(gatt_service_t){.service_handle = 0x0001, .num_attrs = 6, .attrs = test_attrs});
    /* CCCD gate (P1): gatt_mini_send_indicate() only fires when the client
     * has subscribed. Subscribe indicate (0x0002) on the CCCD at value
     * handle + 1 (0x0004) first so the gated send actually goes out. */
    uint8_t cccd[] = {0x12, 0x04, 0x00, 0x02, 0x00};
    gatt_mini_process_acl(0x0042, cccd, sizeof(cccd));
    uint8_t data[] = {0x11, 0x22, 0x33};
    int ret = gatt_mini_send_indicate(0x0042, 0x0003, data, 3);
    ASSERT_EQ(ret, 0);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[0], 0x06); /* L2CAP len: 3 ATT + 3 data */
    ASSERT_EQ(pkt->data[1], 0x00);
    ASSERT_EQ(pkt->data[2], 0x04); /* CID 0x0004 (ATT) */
    ASSERT_EQ(pkt->data[3], 0x00);
    ASSERT_EQ(pkt->data[4], 0x1D); /* ATT Handle Value Indication */
    ASSERT_EQ(pkt->data[5], 0x03); /* handle 0x0003 */
    ASSERT_EQ(pkt->data[6], 0x00);
    ASSERT_EQ(pkt->data[7], 0x11);
    ASSERT_EQ(pkt->data[8], 0x22);
    ASSERT_EQ(pkt->data[9], 0x33);
}

/* ---- LE Audio services (PACS + ASCS) ---- */

static void test_le_audio_services_discovery(void) {
    test_gatt_setup();
    le_audio_services_init();

    /* Discover all primary services: Read By Group Type (0x2800). */
    uint8_t req[] = {0x10, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x28};
    gatt_mini_process_acl(0x0042, req, 7);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    /* Response: 0x11, len, then pairs of {start, end, uuid16} */
    ASSERT_EQ(pkt->data[4], 0x11);

    /* The PACS service (base 0x0011) and ASCS service (base 0x0020)
     * should be found. data[0..1] = ATT payload length; data[5] = element
     * size; 16-bit entries of 6 bytes (2+2+2) start at data[6]. */
    int found_pacs = 0;
    int found_ascs = 0;
    uint16_t att_len = pkt->data[0] | (pkt->data[1] << 8);
    for (uint16_t i = 6; i + 6 <= 4 + att_len; i += 6) {
        uint16_t uuid = pkt->data[i + 4] | (pkt->data[i + 5] << 8);
        if (uuid == LE_AUDIO_SVC_PACS)
            found_pacs = 1;
        if (uuid == LE_AUDIO_SVC_ASCS)
            found_ascs = 1;
    }
    ASSERT_EQ(found_pacs, 1);
    ASSERT_EQ(found_ascs, 1);
}

static void test_le_audio_pacs_read_pac(void) {
    test_gatt_setup();
    le_audio_services_init();

    /* Read Sink PAC at PACS base 0x0011 + 2 = 0x0013. */
    uint8_t req[] = {0x0A, 0x13, 0x00};
    gatt_mini_process_acl(0x0042, req, 3);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x0B); /* Read Response */
    /* PAC record: 1 record, Audio_Channel_Allocation = 0 (mono) */
    ASSERT_EQ(pkt->data[5], 0x01);
    ASSERT_EQ(pkt->data[6], 0x00);
    /* Audio_Location: Front Left = 0x00000001 (LE) */
    ASSERT_EQ(pkt->data[10], 0x01);
    /* Supported_Sampling_Frequencies: 48 kHz = 0x0080 */
    ASSERT_EQ(pkt->data[14], 0x80);
    ASSERT_EQ(pkt->data[15], 0x00);
}

static void test_le_audio_ascs_ase_ctrl_pt(void) {
    test_gatt_setup();
    le_audio_services_init();

    /* Read Sink ASE at ASCS base 0x0020 + 2 = 0x0022 -> Idle (0x00). */
    uint8_t req[] = {0x0A, 0x22, 0x00};
    gatt_mini_process_acl(0x0042, req, 3);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x0B);
    ASSERT_EQ(pkt->data[5], 0x00); /* ASE_State = Idle */

    /* Write ASE Control Point at ASCS base 0x0020 + 8 = 0x0028: a minimal
     * Config ASE (0x01) for the sink ASE ID. The ATT write path dispatches it
     * to write_ase_ctrl_pt() → handle_ase_ctrl_pt() and the stack answers
     * with an ATT Write Response (0x13). */
    uint8_t wreq[] = {0x12, 0x28, 0x00, 0x01, 0x01, 0x01};
    gatt_mini_process_acl(0x0042, wreq, 6);
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x13); /* Write Response */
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
                                  .resp_key_dist = SMP_KEY_DIST_ENC_KEY});
    /* P2: capture the pairing-completion callback (status 0 = success). */
    s_pairing_cb_count = 0;
    s_pairing_cb_conn = 0;
    s_pairing_cb_status = 0xFF;
    smp_mini_set_pairing_cb(test_pairing_cb);

    uint8_t pair_req[] = {0x01, 0x03, 0x00, 0x01, 0x10, 0x00, SMP_KEY_DIST_ENC_KEY};
    smp_mini_process_pdu(0x0042, pair_req, 7);
    ASSERT_EQ(mock_radio_acl_send_count(), 1);

    uint8_t confirm_req[] = {0x03, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    smp_mini_process_pdu(0x0042, confirm_req, 17);
    ASSERT_EQ(mock_radio_acl_send_count(), 2);

    /* The RANDOM handler runs its AES confirm re-check + STK derivation +
     * key-distribution rand via sync HCI. The single-slot mock delivers only
     * the LAST injected event, which the confirm re-check consumes:
     * AES(0, mrand) = 0 matches the all-zero mconfirm from the CONFIRM PDU
     * above. */
    uint8_t aes_zero[16] = {0};
    inject_cmd_complete(0x2018, 0, aes_zero, 16);

    /* The RANDOM handler's three hci_le_rand() calls (fresh LTK halves +
     * EDIV/RAND) time out against the single-slot mock and leave s_ctx.ltk
     * untouched, so pre-seed the responder LTK through the public bond-
     * restore API: the distribution path must serialize this NON-zero key in
     * ENCRYPT_INFO, follow with MASTER_ID, and complete pairing with a
     * status-0 callback (the hci_le_rand freshness itself is asserted below
     * via the 0x2017 command count). */
    uint8_t seeded_ltk[16] = {0xDE, 0xAD, 0xBE, 0xEF, 0xC0, 0xDE, 0xBA, 0xBE,
                              0xFE, 0xED, 0xFA, 0xCE, 0x12, 0x34, 0x56, 0x78};
    smp_mini_set_ltk(0x0042, seeded_ltk);

    uint8_t rand_req[] = {0x04, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    smp_mini_process_pdu(0x0042, rand_req, 17);
    /* RANDOM rsp + ENCRYPT_INFO + MASTER_ID = 3 more ACL packets. */
    ASSERT_EQ(mock_radio_acl_send_count(), 5);

    /* ENCRYPT_INFO (SMP code 0x06) must carry the non-zero responder LTK. */
    const mock_pkt_t *ei = mock_radio_acl_at(3);
    ASSERT(ei != NULL);
    ASSERT_EQ(ei->data[4], 0x06);
    ASSERT_MEM(ei->data + 5, seeded_ltk, 16);

    /* MASTER_ID (SMP code 0x07) follows with EDIV(2) + RAND(8). */
    const mock_pkt_t *mid = mock_radio_acl_at(4);
    ASSERT(mid != NULL);
    ASSERT_EQ(mid->data[4], 0x07);
    ASSERT_EQ(mid->len, 4 + 11);

    /* Successful pairing: exactly one callback, status 0, right connection. */
    ASSERT_EQ(s_pairing_cb_count, 1);
    ASSERT_EQ(s_pairing_cb_conn, 0x0042);
    ASSERT_EQ(s_pairing_cb_status, 0);

    /* The P2 fresh-key fix drives three more hci_le_rand (0x2017) commands
     * for the LTK halves + EDIV/RAND — CONFIRM srand + 3 = 4 total. */
    int rand_cmds = 0;
    for (int i = 0; i < mock_radio_hci_send_count(); i++) {
        const mock_pkt_t *p = mock_radio_hci_at(i);
        if (p != NULL && p->len >= 2 && p->data[0] == 0x17 && p->data[1] == 0x20)
            rand_cmds++;
    }
    ASSERT_EQ(rand_cmds, 4);

    /* Bond-store parity: the distributed LTK is retrievable via the new
     * smp_mini_get_keys() API with the ENC-key mask bit set. */
    uint8_t got_ltk[16];
    uint8_t key_mask = 0;
    ASSERT(smp_mini_get_keys(0x0042, got_ltk, NULL, &key_mask));
    ASSERT(key_mask & SMP_KEY_DIST_ENC_KEY);
    ASSERT_MEM(got_ltk, seeded_ltk, 16);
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

/* ========== ASE STATE MACHINE TESTS ========== */

/* ASCS v1.0 Table 3.6 Control Point opcodes — must match
 * le_audio_services.c. */
#define ASCS_OP_CONFIG_ASE 0x01
#define ASCS_OP_CONFIG_ASE_AND_START 0x02
#define ASCS_OP_DISABLE_ASE 0x03
#define ASCS_OP_RELEASE_ASE 0x04
#define ASCS_OP_UPDATE_METADATA 0x05
#define ASCS_OP_START 0x06
#define ASCS_OP_RECEIVER_START_READY 0x07
#define ASCS_OP_STOP 0x08

/* ASCS v1.0 Table 3.7 response codes — must match le_audio_services.c. */
#define ASCS_RSP_SUCCESS 0x00
#define ASCS_RSP_OPCODE_NOT_SUPPORTED 0x01
#define ASCS_RSP_INVALID_ASE_ID 0x02
#define ASCS_RSP_ASE_DIR_NOT_SUPPORTED 0x04
#define ASCS_RSP_INVALID_ASE_STATE 0x06
#define ASCS_RSP_INVALID_ASE_STATE_CHG 0x07

/* ASCS v1.0 Table 3.5 ASE states (read back from the Sink ASE). The
 * seven-value macros ASCS_ASE_STATE_* are defined in le_audio_services.h
 * (shared with the ISO layer): Idle 0x00, Codec Configured 0x01,
 * QoS Configured 0x02, Enabling 0x03, Streaming 0x04, Disabling 0x05,
 * Releasing 0x06. There is no "Configuring" state and no 0x07. */
#define ASCS_CP_NUM_ASE_UNSUPP_OR_INVALID 0xFF /* §3.6.1.3: 0x01/0x02 → 0xFF */

/* Drive the ASE Control Point through the real GATT write path: an ATT Write
 * Request to the ASCS Control Point attribute (handle 0x0028) is dispatched by
 * gatt_mini_process_acl() to the registered write handler, write_ase_ctrl_pt(),
 * which buffers the value and runs handle_ase_ctrl_pt() (opcode dispatch →
 * ase_transition() → sink ASE state update + CP response indication + Sink
 * ASE notification). This exercises the actual write→dispatch→transition
 * path instead of calling le_audio_ase_set_state() directly. Returns the mock
 * ACL packet count before the write so callers can scan the packets this
 * write produced. */
static int ase_cp_write(const uint8_t *value, uint16_t len) {
    int before = mock_radio_acl_send_count();
    uint8_t req[3 + 64];
    req[0] = 0x12; /* ATT Write Request */
    req[1] = 0x28; /* ASE Control Point handle (ASCS base 0x0020 + 8) */
    req[2] = 0x00;
    memcpy(req + 3, value, len);
    gatt_mini_process_acl(0x0042, req, 3 + len);
    return before;
}

/* Read the Sink ASE characteristic (handle 0x0022) through GATT and return the
 * state octet — the same read a client would use to observe the ASE. */
static uint8_t ase_read_sink_state(void) {
    uint8_t req[] = {0x0A, 0x22, 0x00}; /* ATT Read Request, handle 0x0022 */
    gatt_mini_process_acl(0x0042, req, 3);
    const mock_pkt_t *pkt = mock_radio_last_acl();
    if (pkt == NULL || pkt->data[4] != 0x0B) /* Read Response */
        return 0xFF;
    return pkt->data[5];
}

/* gatt_mini's ACL sends are recorded by the mock as the single L2CAP frame
 * passed to radio_mini_acl_send: data[0..1] = L2CAP len, data[2..3] = CID,
 * data[4] = ATT opcode, data[5..6] = attribute handle (LE), data[7..] =
 * ATT value. Assert an ATT Handle-Value-Indication (0x1D) for the ASE Control
 * Point handle (0x0028) was transmitted at/after `start`, carrying the given
 * opcode + response count and per-ASE (ASE_ID, Response_Code) payload. */
static void assert_cp_rsp_ind(int start, uint8_t opcode, uint8_t num_ase, const uint8_t *per_ase,
                              uint16_t per_ase_len) {
    for (int i = start; i < mock_radio_acl_send_count(); i++) {
        const mock_pkt_t *p = mock_radio_acl_at(i);
        if (p == NULL || !p->is_acl)
            continue;
        if (p->data[4] != 0x1D)
            continue; /* Handle Value Indication */
        if (p->data[5] != 0x28 || p->data[6] != 0x00)
            continue; /* CP handle */
        ASSERT_EQ(p->data[7], opcode);
        ASSERT_EQ(p->data[8], num_ase);
        if (per_ase_len > 0)
            ASSERT_MEM(p->data + 9, per_ase, per_ase_len);
        return;
    }
    FAIL("CP response indication not transmitted");
}

/* Assert the Sink ASE characteristic (handle 0x0022) was notified with the
 * given state octet (ATT Handle-Value-Notification 0x1B) at/after `start`. */
static void assert_sink_ase_notify(int start, uint8_t state) {
    for (int i = start; i < mock_radio_acl_send_count(); i++) {
        const mock_pkt_t *p = mock_radio_acl_at(i);
        if (p == NULL || !p->is_acl)
            continue;
        if (p->data[4] != 0x1B)
            continue; /* Handle Value Notification */
        if (p->data[5] != 0x22 || p->data[6] != 0x00)
            continue; /* Sink ASE handle */
        ASSERT_EQ(p->data[7], state);
        return;
    }
    FAIL("Sink ASE notification not transmitted");
}

/* Assert NO Sink ASE notification was transmitted at/after `start` — used
 * for operations that must not change the ASE state. */
static void assert_no_sink_ase_notify(int start) {
    for (int i = start; i < mock_radio_acl_send_count(); i++) {
        const mock_pkt_t *p = mock_radio_acl_at(i);
        if (p == NULL || !p->is_acl)
            continue;
        if (p->data[8] == 0x1B && p->data[9] == 0x22 && p->data[10] == 0x00)
            FAIL("unexpected Sink ASE notification");
    }
}

/* Subscribe to Sink ASE notifications (P1 CCCD gate): write 0x0001 to the
 * Sink ASE CCCD at handle 0x0023 (Sink ASE value 0x0022 + 1) through the
 * real GATT write path, so the gated gatt_mini_send_notify() actually
 * transmits the state-change notifications the ASE tests assert. */
static void ase_subscribe_sink_notify(void) {
    uint8_t cccd[] = {0x12, 0x23, 0x00, 0x01, 0x00};
    gatt_mini_process_acl(0x0042, cccd, sizeof(cccd));
}

static void test_ase_transitions(void) {
    test_gatt_setup();
    le_audio_services_init();
    ase_subscribe_sink_notify();
    mini_cig_init();
    mini_iso_init();

    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_IDLE);
    ASSERT_EQ(ase_read_sink_state(), ASCS_ASE_STATE_IDLE);

    /* --- Config ASE (0x01) with codec config: Idle → Codec Configured (0x01) --- */
    const uint8_t cfg_codec[] = {ASCS_OP_CONFIG_ASE, 0x01, 0x01};
    int before = ase_cp_write(cfg_codec, sizeof(cfg_codec));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_CODEC_CONFIGURED);
    ASSERT_EQ(ase_read_sink_state(), ASCS_ASE_STATE_CODEC_CONFIGURED);
    const uint8_t rsp_ok[] = {0x01, ASCS_RSP_SUCCESS}; /* ase_id, code */
    assert_cp_rsp_ind(before, ASCS_OP_CONFIG_ASE, 1, rsp_ok, sizeof(rsp_ok));
    assert_sink_ase_notify(before, ASCS_ASE_STATE_CODEC_CONFIGURED);

    /* --- Config ASE (0x01) with QoS config: Codec Configured → QoS Configured --- */
    const uint8_t cfg_qos[] = {
        ASCS_OP_CONFIG_ASE,
        0x01,
        0x01, /* opcode, num_ase, sink ASE ID */
        0x10,
        0x27,
        0x00, /* SDU interval = 10000 us (24-bit LE) */
        0x28,
        0x00, /* max SDU = 40 */
        0x01, /* RTN */
        0x02, /* PHY = 2M */
        0x14,
        0x00, /* max transport latency = 20 ms */
        0x01,
        0x01, /* target CIG ID, target CIS ID */
        0x00,
        0x00, /* padding (QoS block is 11 bytes) */
    };
    before = ase_cp_write(cfg_qos, sizeof(cfg_qos));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_QOS_CONFIGURED);
    ASSERT_EQ(ase_read_sink_state(), ASCS_ASE_STATE_QOS_CONFIGURED);
    uint8_t cig_id, cis_id;
    le_audio_ase_get_cis_params(&cig_id, &cis_id);
    ASSERT_EQ(cig_id, 0x01);
    ASSERT_EQ(cis_id, 0x01);
    ASSERT_EQ(le_audio_ase_get_sdu_interval(), 10000);
    assert_cp_rsp_ind(before, ASCS_OP_CONFIG_ASE, 1, rsp_ok, sizeof(rsp_ok));
    assert_sink_ase_notify(before, ASCS_ASE_STATE_QOS_CONFIGURED);

    /* --- Start (0x06): QoS Configured → Enabling (0x03) --- */
    const uint8_t start[] = {ASCS_OP_START, 0x01, 0x01};
    before = ase_cp_write(start, sizeof(start));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_ENABLING);
    ASSERT_EQ(ase_read_sink_state(), ASCS_ASE_STATE_ENABLING);
    assert_cp_rsp_ind(before, ASCS_OP_START, 1, rsp_ok, sizeof(rsp_ok));
    assert_sink_ase_notify(before, ASCS_ASE_STATE_ENABLING);

    /* --- LE CIS Established (HCI LE Meta 0x1B): Enabling → Streaming (0x04) --- */
    const uint8_t cis_est[5] = {0x00, 0x41, 0x00, 0x00, 0x00}; /* status, CIS handle */
    mini_iso_handle_le_meta(0x1B, cis_est, sizeof(cis_est));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_STREAMING);
    ASSERT_EQ(ase_read_sink_state(), ASCS_ASE_STATE_STREAMING);

    /* --- Disable ASE (0x03): Streaming → Disabling (0x05) --- */
    const uint8_t disable[] = {ASCS_OP_DISABLE_ASE, 0x01, 0x01};
    before = ase_cp_write(disable, sizeof(disable));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_DISABLING);
    ASSERT_EQ(ase_read_sink_state(), ASCS_ASE_STATE_DISABLING);
    assert_cp_rsp_ind(before, ASCS_OP_DISABLE_ASE, 1, rsp_ok, sizeof(rsp_ok));
    assert_sink_ase_notify(before, ASCS_ASE_STATE_DISABLING);

    /* --- Stop (0x08): Disabling → Releasing (0x06) --- */
    const uint8_t stop[] = {ASCS_OP_STOP, 0x01, 0x01};
    before = ase_cp_write(stop, sizeof(stop));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_RELEASING);
    ASSERT_EQ(ase_read_sink_state(), ASCS_ASE_STATE_RELEASING);
    assert_cp_rsp_ind(before, ASCS_OP_STOP, 1, rsp_ok, sizeof(rsp_ok));
    assert_sink_ase_notify(before, ASCS_ASE_STATE_RELEASING);

    /* --- Release ASE (0x04): Releasing → Idle (0x00) --- */
    const uint8_t release[] = {ASCS_OP_RELEASE_ASE, 0x01, 0x01};
    before = ase_cp_write(release, sizeof(release));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_IDLE);
    ASSERT_EQ(ase_read_sink_state(), ASCS_ASE_STATE_IDLE);
    assert_cp_rsp_ind(before, ASCS_OP_RELEASE_ASE, 1, rsp_ok, sizeof(rsp_ok));
    assert_sink_ase_notify(before, ASCS_ASE_STATE_IDLE);
}

static void test_ase_invalid_transitions(void) {
    test_gatt_setup();
    le_audio_services_init();
    ase_subscribe_sink_notify();
    mini_cig_init();
    mini_iso_init();

    /* Start (0x06) from Idle → Invalid ASE State Change (0x07), no change */
    const uint8_t start[] = {ASCS_OP_START, 0x01, 0x01};
    int before = ase_cp_write(start, sizeof(start));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_IDLE);
    const uint8_t rsp_inv_chg[] = {0x01, ASCS_RSP_INVALID_ASE_STATE_CHG};
    assert_cp_rsp_ind(before, ASCS_OP_START, 1, rsp_inv_chg, sizeof(rsp_inv_chg));
    assert_no_sink_ase_notify(before);

    /* Config ASE on the Source ASE → ASE Direction Not Supported (0x04);
     * the Source ASE stays permanently Idle on a sink-only device. */
    const uint8_t cfg_src[] = {ASCS_OP_CONFIG_ASE, 0x01, 0x02};
    before = ase_cp_write(cfg_src, sizeof(cfg_src));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_IDLE); /* sink unchanged */
    const uint8_t rsp_dir[] = {0x02, ASCS_RSP_ASE_DIR_NOT_SUPPORTED};
    assert_cp_rsp_ind(before, ASCS_OP_CONFIG_ASE, 1, rsp_dir, sizeof(rsp_dir));
    assert_no_sink_ase_notify(before);

    /* Config ASE on an unknown ASE ID → Invalid ASE ID (0x02), and per ASCS
     * v1.0 §3.6.1.3 the response collapses to Number_of_ASEs = 0xFF with no
     * per-ASE list. */
    const uint8_t cfg_unk[] = {ASCS_OP_CONFIG_ASE, 0x01, 0x05};
    before = ase_cp_write(cfg_unk, sizeof(cfg_unk));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_IDLE);
    assert_cp_rsp_ind(before, ASCS_OP_CONFIG_ASE, ASCS_CP_NUM_ASE_UNSUPP_OR_INVALID, NULL, 0);
    assert_no_sink_ase_notify(before);

    /* Unknown opcode → Op Code Not Supported (0x01) → 0xFF Number_of_ASEs */
    const uint8_t bad_op[] = {0x0F, 0x01, 0x01};
    before = ase_cp_write(bad_op, sizeof(bad_op));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_IDLE);
    assert_cp_rsp_ind(before, 0x0F, ASCS_CP_NUM_ASE_UNSUPP_OR_INVALID, NULL, 0);
    assert_no_sink_ase_notify(before);

    /* Config ASE and Start (0x02) — recognized opcode, not implemented →
     * Op Code Not Supported (0x01) → 0xFF Number_of_ASEs, no state change. */
    const uint8_t cfg_start[] = {ASCS_OP_CONFIG_ASE_AND_START, 0x01, 0x01};
    before = ase_cp_write(cfg_start, sizeof(cfg_start));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_IDLE);
    assert_cp_rsp_ind(before, ASCS_OP_CONFIG_ASE_AND_START, ASCS_CP_NUM_ASE_UNSUPP_OR_INVALID, NULL,
                      0);
    assert_no_sink_ase_notify(before);

    /* Receiver Start Ready (0x07) — a server→client opcode; never valid from
     * the client → Op Code Not Supported (0x01) → 0xFF Number_of_ASEs, no
     * state change. */
    const uint8_t rx_start_ready[] = {ASCS_OP_RECEIVER_START_READY, 0x01, 0x01};
    before = ase_cp_write(rx_start_ready, sizeof(rx_start_ready));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_IDLE);
    assert_cp_rsp_ind(before, ASCS_OP_RECEIVER_START_READY, ASCS_CP_NUM_ASE_UNSUPP_OR_INVALID, NULL,
                      0);
    assert_no_sink_ase_notify(before);

    /* Update Metadata (0x05) from Idle → Invalid ASE State (0x06): metadata
     * is not valid in the Idle state (no state change is requested, so it is
     * the state that is invalid, not a state change). */
    const uint8_t meta_idle[] = {ASCS_OP_UPDATE_METADATA, 0x01, 0x01};
    before = ase_cp_write(meta_idle, sizeof(meta_idle));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_IDLE);
    const uint8_t rsp_inv_state[] = {0x01, ASCS_RSP_INVALID_ASE_STATE};
    assert_cp_rsp_ind(before, ASCS_OP_UPDATE_METADATA, 1, rsp_inv_state, sizeof(rsp_inv_state));
    assert_no_sink_ase_notify(before);

    /* Park the sink in QoS Configured, then verify Config ASE is rejected
     * from a later state with Invalid ASE State (0x06) — the simplified
     * machine only accepts configuration from Idle (codec) / Codec
     * Configured (QoS). */
    const uint8_t cfg_codec[] = {ASCS_OP_CONFIG_ASE, 0x01, 0x01};
    ase_cp_write(cfg_codec, sizeof(cfg_codec)); /* → Codec Configured */
    const uint8_t cfg_qos[] = {
        ASCS_OP_CONFIG_ASE,
        0x01,
        0x01,
        0x10,
        0x27,
        0x00,
        0x28,
        0x00,
        0x01,
        0x02,
        0x14,
        0x00,
        0x01,
        0x01,
        0x00,
        0x00,
    };
    ase_cp_write(cfg_qos, sizeof(cfg_qos)); /* → QoS Configured */
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_QOS_CONFIGURED);
    before = ase_cp_write(cfg_codec, sizeof(cfg_codec));                /* reconfig attempt */
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_QOS_CONFIGURED); /* unchanged */
    assert_cp_rsp_ind(before, ASCS_OP_CONFIG_ASE, 1, rsp_inv_state, sizeof(rsp_inv_state));
    assert_no_sink_ase_notify(before);

    /* Disable ASE (0x03) from QoS Configured → Invalid ASE State Change (0x07) */
    const uint8_t disable[] = {ASCS_OP_DISABLE_ASE, 0x01, 0x01};
    before = ase_cp_write(disable, sizeof(disable));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_QOS_CONFIGURED);
    assert_cp_rsp_ind(before, ASCS_OP_DISABLE_ASE, 1, rsp_inv_chg, sizeof(rsp_inv_chg));
    assert_no_sink_ase_notify(before);

    /* Release ASE (0x04) from QoS Configured → Invalid ASE State Change (0x07);
     * the simplified machine only accepts Release from Releasing. */
    const uint8_t release[] = {ASCS_OP_RELEASE_ASE, 0x01, 0x01};
    before = ase_cp_write(release, sizeof(release));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_QOS_CONFIGURED);
    assert_cp_rsp_ind(before, ASCS_OP_RELEASE_ASE, 1, rsp_inv_chg, sizeof(rsp_inv_chg));
    assert_no_sink_ase_notify(before);

    /* Stop (0x08) from QoS Configured → Invalid ASE State Change (0x07) */
    const uint8_t stop[] = {ASCS_OP_STOP, 0x01, 0x01};
    before = ase_cp_write(stop, sizeof(stop));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_QOS_CONFIGURED);
    assert_cp_rsp_ind(before, ASCS_OP_STOP, 1, rsp_inv_chg, sizeof(rsp_inv_chg));
    assert_no_sink_ase_notify(before);
}

static void test_ase_update_metadata(void) {
    test_gatt_setup();
    le_audio_services_init();
    ase_subscribe_sink_notify();
    mini_cig_init();
    mini_iso_init();

    /* Config ASE (codec) → Codec Configured; Update Metadata (0x05) is valid
     * from Codec Configured and must NOT change the ASE state. */
    const uint8_t cfg_codec[] = {ASCS_OP_CONFIG_ASE, 0x01, 0x01};
    ase_cp_write(cfg_codec, sizeof(cfg_codec));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_CODEC_CONFIGURED);

    const uint8_t meta[] = {ASCS_OP_UPDATE_METADATA, 0x01, 0x01, 0x02,
                            0x00}; /* Metadata_Length + metadata */
    int before = ase_cp_write(meta, sizeof(meta));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_CODEC_CONFIGURED); /* unchanged */
    ASSERT_EQ(ase_read_sink_state(), ASCS_ASE_STATE_CODEC_CONFIGURED);
    const uint8_t rsp_ok[] = {0x01, ASCS_RSP_SUCCESS};
    assert_cp_rsp_ind(before, ASCS_OP_UPDATE_METADATA, 1, rsp_ok, sizeof(rsp_ok));
    assert_no_sink_ase_notify(before); /* no state change → no notification */
}

static void test_ase_long_config_pdu(void) {
    test_gatt_setup();
    le_audio_services_init();
    ase_subscribe_sink_notify();
    mini_cig_init();
    mini_iso_init();

    /* A Config ASE PDU with codec + QoS + metadata fields can exceed the old
     * 20-octet Control Point value buffer. Build a 27-octet PDU (25 ASEs —
     * the tail ASE IDs live past octet 20). With the old 20-octet buffer the
     * write was silently truncated to 20 octets and the handler bailed out
     * (no response, no state change); with the 64-octet buffer the full PDU
     * is processed. The sink ASE ID 1 is configured (Idle → Codec
     * Configured); source ASE ID 2 is direction-not-supported; ASE IDs 3+
     * are invalid, and per ASCS v1.0 §3.6.1.3 any 0x02 response collapses
     * the whole CP response to Number_of_ASEs = 0xFF with no per-ASE list
     * (the valid sink config already applied is kept, matching the
     * reference implementations). */
    uint8_t pdu[27];
    pdu[0] = ASCS_OP_CONFIG_ASE;
    pdu[1] = 25; /* Number_of_ASEs */
    for (int i = 0; i < 25; i++)
        pdu[2 + i] = (uint8_t)(i + 1); /* ASE IDs 1..25 */
    int before = ase_cp_write(pdu, sizeof(pdu));
    ASSERT_EQ(le_audio_ase_get_state(), ASCS_ASE_STATE_CODEC_CONFIGURED);
    ASSERT_EQ(ase_read_sink_state(), ASCS_ASE_STATE_CODEC_CONFIGURED);
    /* Response: opcode + Number_of_ASEs = 0xFF (no per-ASE entries). */
    assert_cp_rsp_ind(before, ASCS_OP_CONFIG_ASE, ASCS_CP_NUM_ASE_UNSUPP_OR_INVALID, NULL, 0);
    assert_sink_ase_notify(before, ASCS_ASE_STATE_CODEC_CONFIGURED);
}

/* ========== CIG LIFECYCLE TESTS ========== */

static void test_cig_add_remove(void) {
    extern void mini_cig_init(void);
    mini_cig_init();

    extern mini_cis_t *mini_cig_add_cis(uint8_t, uint8_t, uint16_t);
    extern mini_cis_t *mini_cig_lookup_by_cis(uint16_t);
    extern mini_cis_t *mini_cig_lookup_by_ase(uint8_t);
    extern mini_cig_t *mini_cig_lookup_by_id(uint8_t);

    mini_cis_t *cis = mini_cig_add_cis(0x01, 0x01, 0x0040);
    ASSERT(cis != NULL);
    ASSERT_EQ(cis->cig_id, 0x01);
    ASSERT_EQ(cis->ase_id, 0x01);
    ASSERT_EQ(cis->acl_handle, 0x0040);

    /* Lookup by CIG ID */
    mini_cig_t *cig = mini_cig_lookup_by_id(0x01);
    ASSERT(cig != NULL);
    ASSERT_EQ(cig->num_cis, 1);

    /* Lookup by ASE ID */
    mini_cis_t *found = mini_cig_lookup_by_ase(0x01);
    ASSERT(found == cis);

    /* Lookup by CIS handle (not connected yet — handle is 0, so skip 0) */
    ASSERT(mini_cig_lookup_by_cis(0x0001) == NULL);

    /* Remove CIS — use a handle that doesn't match any existing CIS */
    extern void mini_cig_remove_cis(uint16_t);
    mini_cig_remove_cis(0x0099); /* no match */
    ASSERT_EQ(cig->num_cis, 1);  /* unchanged */

    /* Second CIS */
    mini_cis_t *cis2 = mini_cig_add_cis(0x01, 0x02, 0x0040);
    ASSERT(cis2 != NULL);
    ASSERT_EQ(cig->num_cis, 2);
}

/* ========== ISO HOOK TESTS ========== */

static void test_iso_init(void) {
    extern void mini_iso_init(void);
    mini_iso_init();

    extern const mini_iso_sdu_t *mini_iso_get_next_sdu(void);
    ASSERT(mini_iso_get_next_sdu() == NULL); /* empty ring */
}

static void test_iso_event_hook(void) {
    extern void mini_iso_handle_le_meta(uint8_t, const uint8_t *, uint16_t);
    mock_radio_reset();
    /* Inject CIS Request: acl_handle=0x0040, cis_handle=0x0041 */
    uint8_t cis_req[4] = {0x40, 0x00, 0x41, 0x00};
    mini_iso_handle_le_meta(0x1A, cis_req, 4);
    /* Should have called hci_le_accept_cis_request — check mock */
    const mock_pkt_t *last = mock_radio_last_hci();
    ASSERT(last != NULL);
    /* opcode for accept CIS is 0x204F → bytes [0]=0x4F, [1]=0x20 */
    ASSERT_EQ(last->data[0], 0x4F);
    ASSERT_EQ(last->data[1], 0x20);
}

static void test_iso_sdu_ring(void) {
    extern void mini_iso_init(void);
    extern void mini_iso_handle_acl_iso(uint16_t, const uint8_t *, uint16_t);
    extern const mini_iso_sdu_t *mini_iso_get_next_sdu(void);
    mini_iso_init();

    /* Inject a small ISO packet */
    uint8_t sdu_data[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07};
    mini_iso_handle_acl_iso(0x0041, sdu_data, sizeof(sdu_data));

    const mini_iso_sdu_t *sdu = mini_iso_get_next_sdu();
    ASSERT(sdu != NULL);
    ASSERT_EQ(sdu->conn_handle, 0x0041);
    ASSERT(sdu->len > 0);

    /* Ring should be empty now */
    ASSERT(mini_iso_get_next_sdu() == NULL);
}

/* HCI ISO (0x05) packets must be routed from the radio RX path into the ISO
 * SDU ring — the radio path used to drop them (only ACL 0x02 and EVT 0x04
 * were handled). Craft a raw 0x05 packet and feed hci_mini_radio_rx()
 * directly, exactly as the mock radio callback would. */
static void test_iso_radio_rx(void) {
    test_hci_setup(); /* wires hci_mini_radio_rx as the radio RX callback */
    mini_iso_init();

    /* HCI ISO data packet (BT Core Spec Vol 4 Part E §5.4.5):
     *   [0]  packet type 0x05
     *   [1..2] Connection_Handle (bits 12-13 = PB flag; masked by the RX path)
     *   [3..4] Data_Total_Length
     *   [5..]  ISO data load (mini_iso skips the 4-octet ISO header and
     *          stores the payload tail as the SDU) */
    uint8_t iso[5 + 8] = {
        0x05, 0x42, 0x30,       /* type, conn lo, conn hi | PB flag */
        0x08, 0x00,             /* Data_Total_Length = 8 */
        0xDE, 0xAD, 0xBE, 0xEF, /* ISO header (skipped) */
        'W',  'X',  'Y',  'Z',  /* ISO SDU payload */
    };
    hci_mini_radio_rx(iso, sizeof(iso));

    const mini_iso_sdu_t *sdu = mini_iso_get_next_sdu();
    ASSERT(sdu != NULL);
    ASSERT_EQ(sdu->conn_handle, 0x0042);
    ASSERT_EQ(sdu->len, 4);
    ASSERT_MEM(sdu->data, "WXYZ", 4);
    ASSERT(mini_iso_get_next_sdu() == NULL); /* ring drained */
}

static void test_codec_bind(void) {
    extern void iso_codec_bind(const iso_codec_ops_t *);
    extern const iso_codec_ops_t *g_iso_codec;
    /* LC3 auto-binds via constructor; verify the vtable is populated */
    ASSERT(g_iso_codec != NULL);
    ASSERT(g_iso_codec->init != NULL);
    ASSERT(g_iso_codec->feed_iso_frame != NULL);
    ASSERT(g_iso_codec->next_pcm_block != NULL);
    ASSERT(g_iso_codec->reset != NULL);
}

static void test_smp_lesc_hook(void) {
    extern void smp_mini_handle_le_meta(uint8_t, const uint8_t *, uint16_t);
    extern void smp_mini_init(const smp_config_t *);
    /* DHKey Complete with status=0 and 32-byte DHKey */
    uint8_t dhkey_params[33];
    dhkey_params[0] = 0x00; /* status = success */
    memset(dhkey_params + 1, 0xAA, 32);
    /* This should not crash even if lesc_active is false */
    smp_mini_handle_le_meta(0x0E, dhkey_params, 33);
}

/* ========== PAwR (BLE 5.4) TESTS ========== */

static const mock_pkt_t *pawr_find_cmd(uint16_t opcode) {
    for (int i = 0; i < mock_radio_hci_send_count(); i++) {
        const mock_pkt_t *p = mock_radio_hci_at(i);
        if (p != NULL && p->len >= 2 && (p->data[0] | (p->data[1] << 8)) == opcode)
            return p;
    }
    return NULL;
}

/* Inject the five PAwR LE Meta subevents and verify miniBLE decodes them
 * into the app event fields. Requires the first mini_ble_init() callback
 * (installed by test_encryption_state_events) to still be wired. */
static void test_pawr_events(void) {
    mock_radio_reset();
    s_app_evt_count = 0;
    memset(&s_app_evt, 0, sizeof(s_app_evt));

    /* Subevent Data Request: sub=0x27, adv_handle=1, start=2, count=3. */
    uint8_t req[] = {0x3E, 0x04, 0x27, 0x01, 0x02, 0x03};
    mock_radio_inject_evt(req, sizeof(req));
    mock_radio_poll();
    ASSERT_EQ(s_app_evt_count, 1);
    ASSERT_EQ(s_app_evt.type, MINI_BLE_EVT_PAWR_DATA_REQUEST);
    ASSERT_EQ(s_app_evt.pawr_adv_handle, 1);
    ASSERT_EQ(s_app_evt.pawr_subevent_start, 2);
    ASSERT_EQ(s_app_evt.pawr_subevent_count, 3);

    /* Subevent Response Report: one response with 3-byte payload "ABC". */
    uint8_t rsp[] = {0x3E, 0x0E, 0x28, 0x01, 0x02, 0x00, 0x01, 0xFC,
                     0xCE, 0x00, 0x05, 0x00, 0x03, 'A',  'B',  'C'};
    mock_radio_inject_evt(rsp, sizeof(rsp));
    mock_radio_poll();
    ASSERT_EQ(s_app_evt_count, 2);
    ASSERT_EQ(s_app_evt.type, MINI_BLE_EVT_PAWR_RESPONSE);
    ASSERT_EQ(s_app_evt.pawr_adv_handle, 1);
    ASSERT_EQ(s_app_evt.pawr_subevent, 2);
    ASSERT_EQ(s_app_evt.pawr_response_slot, 5);
    ASSERT_EQ(s_app_evt.pawr_tx_power, -4);
    ASSERT_EQ(s_app_evt.pawr_rssi, -50);
    ASSERT_EQ(s_app_evt.value_len, 3);
    ASSERT_MEM(s_app_evt.value, "ABC", 3);

    /* Periodic Sync Established v2, status=0, sync_handle=0x0234. */
    uint8_t sync[] = {0x3E, 0x14, 0x24, 0x00, 0x34, 0x02, 0x01, 0x00, 1,    2,    3,
                      4,    5,    6,    0x01, 0x50, 0x00, 0x00, 0x04, 0x0C, 0x01, 0x02};
    mock_radio_inject_evt(sync, sizeof(sync));
    mock_radio_poll();
    ASSERT_EQ(s_app_evt_count, 3);
    ASSERT_EQ(s_app_evt.type, MINI_BLE_EVT_PAWR_SYNC_ESTABLISHED);
    ASSERT_EQ(s_app_evt.status, 0);
    ASSERT_EQ(s_app_evt.pawr_sync_handle, 0x0234);
    ASSERT_EQ(s_app_evt.pawr_num_subevents, 4);
    ASSERT_EQ(s_app_evt.pawr_subevent_interval, 12);
    ASSERT_EQ(s_app_evt.pawr_response_slot_delay, 1);
    ASSERT_EQ(s_app_evt.pawr_response_slot_spacing, 2);

    /* Subevent Report v2: sync=0x0234, event_counter=7, subevent=3,
     * data_status=0, payload "DE". */
    uint8_t report[] = {0x3E, 0x0D, 0x25, 0x34, 0x02, 0x00, 0xD0, 0x00,
                        0x07, 0x00, 0x03, 0x00, 0x02, 'D',  'E'};
    mock_radio_inject_evt(report, sizeof(report));
    mock_radio_poll();
    ASSERT_EQ(s_app_evt_count, 4);
    ASSERT_EQ(s_app_evt.type, MINI_BLE_EVT_PAWR_REPORT);
    ASSERT_EQ(s_app_evt.pawr_sync_handle, 0x0234);
    ASSERT_EQ(s_app_evt.pawr_event_counter, 7);
    ASSERT_EQ(s_app_evt.pawr_subevent, 3);
    ASSERT_EQ(s_app_evt.value_len, 2);
    ASSERT_MEM(s_app_evt.value, "DE", 2);

    /* Periodic Sync Lost: sub=0x10, sync_handle=0x0234. */
    uint8_t lost[] = {0x3E, 0x03, 0x10, 0x34, 0x02};
    mock_radio_inject_evt(lost, sizeof(lost));
    mock_radio_poll();
    ASSERT_EQ(s_app_evt_count, 5);
    ASSERT_EQ(s_app_evt.type, MINI_BLE_EVT_PAWR_SYNC_LOST);
    ASSERT_EQ(s_app_evt.pawr_sync_handle, 0x0234);
}

/* Scanner sync_start remembers the subevent selection and sends HCI LE Set
 * Periodic Sync Subevent (0x2084) when the train sync completes. */
static void test_pawr_sync_subevents_auto(void) {
    mock_radio_reset();
    s_app_evt_count = 0;
    uint8_t addr[6] = {1, 2, 3, 4, 5, 6};
    uint8_t subs[2] = {1, 3};
    ASSERT_EQ(mini_ble_pawr_sync_start(0, 1, 0, addr, 0, 1000, 0, subs, 2), MINI_BLE_OK);
    ASSERT(pawr_find_cmd(0x2044) != NULL);
    ASSERT(pawr_find_cmd(0x2084) == NULL);

    uint8_t sync[] = {0x3E, 0x14, 0x24, 0x00, 0x34, 0x02, 0x01, 0x00, 1,    2,    3,
                      4,    5,    6,    0x01, 0x50, 0x00, 0x00, 0x04, 0x0C, 0x01, 0x02};
    mock_radio_inject_evt(sync, sizeof(sync));
    mock_radio_poll();
    const mock_pkt_t *cmd = pawr_find_cmd(0x2084);
    ASSERT(cmd != NULL);
    ASSERT(cmd->len >= 2 + 7);
    ASSERT_EQ(cmd->data[2] | (cmd->data[3] << 8), 0x0234);
    ASSERT_EQ(cmd->data[4] | (cmd->data[5] << 8), 0x0000);
    ASSERT_EQ(cmd->data[6], 2);
    ASSERT_EQ(cmd->data[7], 1);
    ASSERT_EQ(cmd->data[8], 3);
}

/* ========== P0 ADVERTISING + TRANSPORT GATE TESTS ========== */

/* Scan the mock-captured HCI TX for a command with the given opcode whose
 * payload (bytes after the 2-byte opcode) contains `needle`. */
static int hci_tx_payload_contains(uint16_t opcode, const uint8_t *needle, uint16_t needle_len) {
    for (int i = 0; i < mock_radio_hci_send_count(); i++) {
        const mock_pkt_t *p = mock_radio_hci_at(i);
        if (p == NULL || p->len < 2)
            continue;
        uint16_t got = p->data[0] | (p->data[1] << 8);
        if (got != opcode)
            continue;
        for (uint16_t j = 2; j + needle_len <= p->len; j++) {
            if (memcmp(p->data + j, needle, needle_len) == 0)
                return 1;
        }
    }
    return 0;
}

/* mini_ble_adv_start() must actually populate the advertisement: LE Set
 * Advertising Data (0x2008) carries the 128-bit KDP service UUID, LE Set
 * Scan Response Data (0x2009) carries the local name (gap 2.1 in
 * BLE_MIGRATION.md). */
static void test_adv_data_uuid_and_name(void) {
    mock_radio_reset();
    hci_mini_init(test_evt_cb);
    ASSERT_EQ(mini_ble_init("KIN Media", NULL), MINI_BLE_OK);
    ASSERT_EQ(mini_ble_adv_start(200), MINI_BLE_OK);

    ASSERT_EQ(hci_tx_payload_contains(0x2008, mini_ble_adv_uuid128, sizeof(mini_ble_adv_uuid128)),
              1);
    ASSERT_EQ(hci_tx_payload_contains(0x2009, (const uint8_t *)"KIN Media", 9), 1);
}

/* radio_mini_work_pending() is the idle/WFI gate: false when the rings are
 * empty, true when the radio has work, false again once polled. Driven
 * through the mock's injection state. */
static void test_radio_work_pending_gate(void) {
    mock_radio_reset();
    hci_mini_init(test_evt_cb);
    radio_mini_init(hci_mini_radio_rx, NULL);

    /* Empty rings: the gate reports no work. */
    ASSERT(!radio_mini_work_pending());

    /* An injected event makes the gate report work until it is polled. */
    uint8_t evt[] = {0x0E, 0x04, 0x01, 0x00, 0x00, 0x00};
    mock_radio_inject_evt(evt, sizeof(evt));
    ASSERT(radio_mini_work_pending());
    mock_radio_poll();
    ASSERT(!radio_mini_work_pending());
}

/* mini_ble_init() must store the device name it is given so the scan
 * response built by mini_ble_adv_start() advertises exactly that name. */
static void test_init_stores_adv_name(void) {
    mock_radio_reset();
    hci_mini_init(test_evt_cb);
    ASSERT_EQ(mini_ble_init("KIN Media", NULL), MINI_BLE_OK);
    ASSERT_EQ(mini_ble_adv_start(200), MINI_BLE_OK);

    const uint8_t name[] = "KIN Media";
    ASSERT_EQ(hci_tx_payload_contains(0x2009, name, sizeof(name) - 1), 1);
}

/* PAwR HCI command wire formats: standard Core 5.4 opcodes 0x2082-0x2086. */
static void test_hci_pawr_encoders(void) {
    test_hci_setup();

    hci_le_pawr_params_t p = {.adv_handle = 2,
                              .interval_min = 0x0050,
                              .interval_max = 0x0050,
                              .adv_properties = 0,
                              .num_subevents = 4,
                              .subevent_interval = 12,
                              .response_slot_delay = 1,
                              .response_slot_spacing = 2,
                              .num_response_slots = 4};
    ASSERT_EQ(hci_le_set_per_adv_params_v2(&p), 0);
    const mock_pkt_t *pkt = mock_radio_last_hci();
    ASSERT(pkt != NULL && pkt->len == 2 + 12);
    ASSERT_EQ(pkt->data[0] | (pkt->data[1] << 8), 0x2086);
    ASSERT_EQ(pkt->data[2], 2);
    ASSERT_EQ(pkt->data[3], 0x50);
    ASSERT_EQ(pkt->data[4], 0x00);
    ASSERT_EQ(pkt->data[5], 0x50);
    ASSERT_EQ(pkt->data[6], 0x00);
    ASSERT_EQ(pkt->data[7] | (pkt->data[8] << 8), 0);
    ASSERT_EQ(pkt->data[9], 4);
    ASSERT_EQ(pkt->data[10], 12);
    ASSERT_EQ(pkt->data[11], 1);
    ASSERT_EQ(pkt->data[12], 2);
    ASSERT_EQ(pkt->data[13], 4);

    const uint8_t payload[3] = {'X', 'Y', 'Z'};
    hci_le_pawr_subevent_data_t se = {.subevent = 1,
                                      .response_slot_start = 2,
                                      .response_slot_count = 3,
                                      .data_len = 3,
                                      .data = payload};
    ASSERT_EQ(hci_le_set_per_adv_subevent_data(2, 1, &se), 0);
    pkt = mock_radio_last_hci();
    ASSERT(pkt != NULL && pkt->len == 2 + 1 + 1 + 4 + 3);
    ASSERT_EQ(pkt->data[0] | (pkt->data[1] << 8), 0x2082);
    ASSERT_EQ(pkt->data[2], 2);
    ASSERT_EQ(pkt->data[3], 1);
    ASSERT_EQ(pkt->data[4], 1);
    ASSERT_EQ(pkt->data[5], 2);
    ASSERT_EQ(pkt->data[6], 3);
    ASSERT_EQ(pkt->data[7], 3);
    ASSERT_MEM(pkt->data + 8, "XYZ", 3);

    ASSERT_EQ(hci_le_set_per_adv_response_data(0x0234, 0x0102, 1, 2, 3, payload, 2), 0);
    pkt = mock_radio_last_hci();
    ASSERT(pkt != NULL && pkt->len == 2 + 8 + 2);
    ASSERT_EQ(pkt->data[0] | (pkt->data[1] << 8), 0x2083);
    ASSERT_EQ(pkt->data[2] | (pkt->data[3] << 8), 0x0234);
    ASSERT_EQ(pkt->data[4] | (pkt->data[5] << 8), 0x0102);
    ASSERT_EQ(pkt->data[6], 1);
    ASSERT_EQ(pkt->data[7], 2);
    ASSERT_EQ(pkt->data[8], 3);
    ASSERT_EQ(pkt->data[9], 2);
    ASSERT_MEM(pkt->data + 10, "XY", 2);

    const uint8_t subs[2] = {1, 3};
    ASSERT_EQ(hci_le_set_per_sync_subevent(0x0234, 0, 2, subs), 0);
    pkt = mock_radio_last_hci();
    ASSERT(pkt != NULL && pkt->len == 2 + 5 + 2);
    ASSERT_EQ(pkt->data[0] | (pkt->data[1] << 8), 0x2084);
    ASSERT_EQ(pkt->data[2] | (pkt->data[3] << 8), 0x0234);
    ASSERT_EQ(pkt->data[4] | (pkt->data[5] << 8), 0);
    ASSERT_EQ(pkt->data[6], 2);
    ASSERT_EQ(pkt->data[7], 1);
    ASSERT_EQ(pkt->data[8], 3);

    const hci_le_ext_conn_phy_t phy = {.scan_interval = 0x0010,
                                       .scan_window = 0x0010,
                                       .conn_interval_min = 0x0006,
                                       .conn_interval_max = 0x000A,
                                       .conn_latency = 0,
                                       .supervision_timeout = 0x0020,
                                       .min_ce_length = 0,
                                       .max_ce_length = 0};
    const uint8_t peer[6] = {9, 8, 7, 6, 5, 4};
    ASSERT_EQ(hci_le_ext_create_conn_v2(1, 2, 0, 0, 0, peer, 0x01, &phy), 0);
    pkt = mock_radio_last_hci();
    ASSERT(pkt != NULL && pkt->len == 2 + 12 + 16);
    ASSERT_EQ(pkt->data[0] | (pkt->data[1] << 8), 0x2085);
    ASSERT_EQ(pkt->data[2], 1);
    ASSERT_EQ(pkt->data[3], 2);
    ASSERT_MEM(pkt->data + 7, peer, 6);
    ASSERT_EQ(pkt->data[13], 0x01);
    ASSERT_EQ(pkt->data[14], 0x10);
}

static int hci_cmd_index(uint16_t opcode, int from) {
    for (int i = from; i < mock_radio_hci_send_count(); i++) {
        const mock_pkt_t *pkt = mock_radio_hci_at(i);
        if (pkt != NULL && pkt->len >= 2 && (pkt->data[0] | (pkt->data[1] << 8)) == opcode)
            return i;
    }
    return -1;
}

/* Advertiser sequence: ext adv params/data -> PAwR params v2 -> periodic
 * data -> ext adv enable -> periodic adv enable, then disable on stop. */
static void test_pawr_advertise_sequence(void) {
    mock_radio_reset();
    hci_mini_init(test_evt_cb);
    mini_ble_pawr_config_t cfg = {.adv_handle = 1,
                                  .adv_sid = 3,
                                  .ext_interval_min = 160,
                                  .ext_interval_max = 160,
                                  .periodic_interval_min = 80,
                                  .periodic_interval_max = 80,
                                  .periodic_properties = 0,
                                  .num_subevents = 4,
                                  .subevent_interval = 12,
                                  .response_slot_delay = 1,
                                  .response_slot_spacing = 2,
                                  .num_response_slots = 4,
                                  .own_address_type = 0,
                                  .secondary_phy = 2};
    const uint8_t adv[] = {0x02, 0x01, 0x04};
    ASSERT_EQ(mini_ble_pawr_advertise_start(&cfg, adv, sizeof(adv)), MINI_BLE_OK);

    int i_ext = hci_cmd_index(0x2036, 0);
    int i_data = hci_cmd_index(0x2037, i_ext + 1);
    int i_pawr = hci_cmd_index(0x2086, i_data + 1);
    int i_pdata = hci_cmd_index(0x203F, i_pawr + 1);
    int i_en = hci_cmd_index(0x2039, i_pdata + 1);
    int i_pen = hci_cmd_index(0x2040, i_en + 1);
    ASSERT(i_ext >= 0 && i_data > i_ext && i_pawr > i_data && i_pdata > i_pawr && i_en > i_pdata &&
           i_pen > i_en);

    const mock_pkt_t *pen = mock_radio_hci_at(i_pen);
    ASSERT(pen != NULL && pen->len == 2 + 2);
    ASSERT_EQ(pen->data[2], 1); /* enable */
    ASSERT_EQ(pen->data[3], 1); /* handle */

    ASSERT_EQ(mini_ble_pawr_advertise_stop(1), MINI_BLE_OK);
    int i_stop_pen = hci_cmd_index(0x2040, i_pen + 1);
    int i_stop_en = hci_cmd_index(0x2039, i_stop_pen + 1);
    ASSERT(i_stop_pen > i_pen && i_stop_en > i_stop_pen);
    const mock_pkt_t *stop_pen = mock_radio_hci_at(i_stop_pen);
    ASSERT(stop_pen != NULL && stop_pen->len == 2 + 2);
    ASSERT_EQ(stop_pen->data[2], 0);
    ASSERT_EQ(stop_pen->data[3], 1);
}

/* ========== P2 SECURITY + CONNECTION-PARITY TESTS ========== */

/* mini_ble_init() is one-shot: only its FIRST call installs hci_evt_handler,
 * registers the KDP/DIS services and stores the app event callback. The P2
 * section in main() therefore runs BEFORE the P1 KDP tests and makes that
 * first call with test_app_cb (the P1 tests' own mini_ble_init() calls then
 * no-op). */

/* First captured HCI command with the given opcode (LE at data[0..1]). */
#if !defined(MINI_BLE_SHIFT_WORKAROUND)
static const mock_pkt_t *find_hci_cmd(uint16_t opcode) {
    for (int i = 0; i < mock_radio_hci_send_count(); i++) {
        const mock_pkt_t *p = mock_radio_hci_at(i);
        if (p != NULL && p->len >= 2 && (p->data[0] | (p->data[1] << 8)) == opcode)
            return p;
    }
    return NULL;
}
#endif

/* HCI Encryption Change (0x08) must surface as
 * MINI_BLE_EVT_ENCRYPTION_CHANGED on the mini_ble_init() app callback, with
 * value_len = 1 while the link is encrypted (P2). */
static void test_encryption_state_events(void) {
    mock_radio_reset();
    s_app_evt_count = 0;
    memset(&s_app_evt, 0, sizeof(s_app_evt));

    /* First (and only) mini_ble_init: installs hci_evt_handler + services. */
    ASSERT_EQ(mini_ble_init("KIN Media", test_app_cb), MINI_BLE_OK);

    /* HCI Encryption Change is [code][plen][status][handle u16][enabled]. */
    uint8_t enc_on[] = {0x08, 0x04, 0x00, 0x42, 0x00, 0x01};
    mock_radio_inject_evt(enc_on, sizeof(enc_on));
    mock_radio_poll();

    ASSERT_EQ(s_app_evt_count, 1);
    ASSERT_EQ((int)s_app_evt.type, (int)MINI_BLE_EVT_ENCRYPTION_CHANGED);
    ASSERT_EQ(s_app_evt.conn_handle, 0x0042);
    ASSERT_EQ(s_app_evt.status, 0);
    ASSERT_EQ(s_app_evt.value_len, 1); /* link is now encrypted */
}

/* The [code][plen] normalization is shared by every event arm: a BR/EDR
 * Connection Request's peer address starts after the plen byte, and the
 * HCI status of Simple Pairing Complete is the first payload byte. */
static void test_hci_plen_payload_offsets(void) {
    mock_radio_reset();
    s_app_evt_count = 0;
    memset(&s_app_evt, 0, sizeof(s_app_evt));

    static const uint8_t peer[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    uint8_t conn_req[8] = {0x04, 0x06};
    memcpy(conn_req + 2, peer, sizeof(peer));
    mock_radio_inject_evt(conn_req, sizeof(conn_req));
    mock_radio_poll();
    ASSERT_EQ(s_app_evt_count, 1);
    ASSERT_EQ((int)s_app_evt.type, (int)MINI_BLE_EVT_BR_EDR_ACCEPT_REQ);
    ASSERT_MEM(s_app_evt.bd_addr, peer, 6);

    uint8_t pairing[] = {0x36, 0x07, 0x05, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    mock_radio_inject_evt(pairing, sizeof(pairing));
    mock_radio_poll();
    ASSERT_EQ(s_app_evt_count, 2);
    ASSERT_EQ((int)s_app_evt.type, (int)MINI_BLE_EVT_BR_EDR_PAIRING_COMPLETE);
    ASSERT_EQ(s_app_evt.status, 5);
    ASSERT_MEM(s_app_evt.bd_addr, pairing + 3, 6);
}

/* A freshly established link must trigger the connection-parameter parity
 * burst (P2): 0x2013 conn update (12/24 interval, latency 0, timeout 600),
 * 0x2032 set PHY (2M both directions) and 0x2022 set data length (251
 * octets / 2120 us), driven by conn_mini_on_connected() from the CONN
 * COMPLETE / ENHANCED CONN handler. */
static void test_conn_params_on_connect(void) {
    mock_radio_reset();
    s_app_evt_count = 0;
    memset(&s_app_evt, 0, sizeof(s_app_evt));

    /* HCI LE Meta / Enhanced Connection Complete in miniBLE's event
     * convention (LE_SUBEVT at evt[2], handle at evt[4..5]). */
    uint8_t conn_evt[24] = {0};
    conn_evt[0] = 0x3E; /* LE Meta event code */
    conn_evt[1] = 0x13; /* HCI plen */
    conn_evt[2] = 0x0A; /* Enhanced Connection Complete subevent */
    conn_evt[4] = 0x2A; /* connection handle 0x002A */
    conn_evt[6] = 0x01; /* peer addr type: random */
    static const uint8_t peer_addr[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    memcpy(conn_evt + 7, peer_addr, sizeof(peer_addr));
    mock_radio_inject_evt(conn_evt, sizeof(conn_evt));
    mock_radio_poll();

    ASSERT_EQ(s_app_evt_count, 1);
    ASSERT_EQ((int)s_app_evt.type, (int)MINI_BLE_EVT_CONNECTED);
    ASSERT_EQ(s_app_evt.conn_handle, 0x002A);
    ASSERT_EQ(s_app_evt.peer_addr_type, 0x01);
    ASSERT_MEM(s_app_evt.peer_addr, peer_addr, 6);

    /* Connection update 0x2013: interval 12..24 (15-30 ms), latency 0,
     * supervision timeout 600 (6 s), no CE length preference. Gated on
     * MINI_BLE_SHIFT_WORKAROUND: with the temp gate the peripheral does not
     * blast param changes at connect (Cordio-reference parity). */
#if !defined(MINI_BLE_SHIFT_WORKAROUND)
    const mock_pkt_t *p = find_hci_cmd(0x2013);
    ASSERT(p != NULL);
    ASSERT_EQ(p->len, 2 + 14);
    ASSERT_EQ(p->data[2], 0x2A); /* conn handle */
    ASSERT_EQ(p->data[3], 0x00);
    ASSERT_EQ(p->data[4], 12); /* min interval */
    ASSERT_EQ(p->data[5], 0x00);
    ASSERT_EQ(p->data[6], 24); /* max interval */
    ASSERT_EQ(p->data[7], 0x00);
    ASSERT_EQ(p->data[8], 0x00); /* slave latency */
    ASSERT_EQ(p->data[9], 0x00);
    ASSERT_EQ(p->data[10], 0x58); /* timeout 600 & 0xFF */
    ASSERT_EQ(p->data[11], 0x02); /* timeout 600 >> 8 */
    ASSERT_EQ(p->data[12], 0x00); /* min CE */
    ASSERT_EQ(p->data[14], 0x00); /* max CE */

    /* Set PHY 0x2032: 2M for both TX and RX, no options. */
    p = find_hci_cmd(0x2032);
    ASSERT(p != NULL);
    ASSERT_EQ(p->len, 2 + 6);
    ASSERT_EQ(p->data[2], 0x2A);
    ASSERT_EQ(p->data[3], 0x00);
    ASSERT_EQ(p->data[4], 0x02); /* tx_phys: 2M */
    ASSERT_EQ(p->data[5], 0x02); /* rx_phys: 2M */
    ASSERT_EQ(p->data[6], 0x00); /* phy_options */
    ASSERT_EQ(p->data[7], 0x00);

    /* Set Data Length 0x2022: 251 octets / 2120 us. */
    p = find_hci_cmd(0x2022);
    ASSERT(p != NULL);
    ASSERT_EQ(p->len, 2 + 6);
    ASSERT_EQ(p->data[2], 0x2A);
    ASSERT_EQ(p->data[3], 0x00);
    ASSERT_EQ(p->data[4], 251); /* tx_octets */
    ASSERT_EQ(p->data[5], 0x00);
    ASSERT_EQ(p->data[6], 0x48); /* tx_time 2120 & 0xFF */
    ASSERT_EQ(p->data[7], 0x08); /* tx_time 2120 >> 8 */

    /* Tear the link down (HCI Disconnect) so later tests start from a clean
     * connection table (mini_ble_connected() must be false again). Plen-
     * framed like every event on this controller: [code][plen][status]
     * [handle u16][reason] — handle 0x002A, (MINIBLE_CONNECT_AUDIT F2). */
#endif /* !MINI_BLE_SHIFT_WORKAROUND */
    uint8_t disc[] = {0x05, 0x04, 0x00, 0x2A, 0x00, 0x00};
    mock_radio_inject_evt(disc, sizeof(disc));
    mock_radio_poll();
    ASSERT(!mini_ble_connected());
}

/* Full Cordio parity for the KDP mirror service (P2): the Command …1002
 * characteristic (0x0006) is ENC-gated — read and write return ATT error
 * 0x06 (insufficient encryption) while the link is unencrypted, then the
 * 20-byte write is accepted and echoes back on read after
 * gatt_mini_set_link_encrypted(conn, true). The Status …1001 characteristic
 * (0x0003) reads as the 4-byte kin_input report without encryption. */
static void test_command_status_parity(void) {
    mock_radio_reset();
    /* mini_ble_init() already ran (one-shot) and registered the KDP mirror;
     * force the link unencrypted first so the ENC gate is observable. */
    gatt_mini_set_link_encrypted(0x0042, false);

    /* Command …1002 (0x0006): read while unencrypted -> ATT Error 0x06,
     * echoing the read opcode 0x0A and the attribute handle. */
    uint8_t rd_cmd[] = {0x0A, 0x06, 0x00};
    gatt_mini_process_acl(0x0042, rd_cmd, sizeof(rd_cmd));
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x01); /* ATT Error Response */
    ASSERT_EQ(pkt->data[5], 0x0A); /* request opcode */
    ASSERT_EQ(pkt->data[6], 0x06); /* attribute handle */
    ASSERT_EQ(pkt->data[7], 0x00);
    ASSERT_EQ(pkt->data[8], 0x06); /* ATT_ERR_INSUFFICIENT_ENC */

    /* Command write while unencrypted -> the same error (opcode 0x12). */
    uint8_t payload[20];
    for (int i = 0; i < 20; i++)
        payload[i] = (uint8_t)(0x50 + i);
    uint8_t wr_cmd[3 + 20];
    wr_cmd[0] = 0x12;
    wr_cmd[1] = 0x06;
    wr_cmd[2] = 0x00;
    memcpy(wr_cmd + 3, payload, sizeof(payload));
    gatt_mini_process_acl(0x0042, wr_cmd, sizeof(wr_cmd));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x01);
    ASSERT_EQ(pkt->data[5], 0x12);
    ASSERT_EQ(pkt->data[6], 0x06);
    ASSERT_EQ(pkt->data[8], 0x06);

    /* Encrypt the link: the write is accepted and the 20-byte payload
     * echoes back on read (readback == write echo contract). */
    gatt_mini_set_link_encrypted(0x0042, true);
    gatt_mini_process_acl(0x0042, wr_cmd, sizeof(wr_cmd));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x13); /* Write Response */
    gatt_mini_process_acl(0x0042, rd_cmd, sizeof(rd_cmd));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x0B); /* Read Response */
    ASSERT_MEM(pkt->data + 5, payload, sizeof(payload));

    /* Status …1001 (0x0003): read returns the 4-byte kin_input report. */
    uint8_t rd_status[] = {0x0A, 0x03, 0x00};
    gatt_mini_process_acl(0x0042, rd_status, sizeof(rd_status));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x0B);
    ASSERT_EQ(pkt->len, 4 + 5); /* L2CAP hdr + opcode + 4-byte report */
    const uint8_t zero_report[4] = {0};
    ASSERT_MEM(pkt->data + 5, zero_report, sizeof(zero_report));
}

/* GATT_PERM_READ_ENC / GATT_PERM_WRITE_ENC gate (P2): an ENC-permission
 * attribute returns ATT Error 0x06 (opcode 0x01) on read/write while the
 * link is unencrypted (fail-closed — untracked links count as unencrypted),
 * then succeeds after gatt_mini_set_link_encrypted(conn, true). */
static void test_gatt_enc_perm(void) {
    test_gatt_setup();
    static const gatt_attr_def_t enc_attrs[] = {
        {0x2800, NULL, 0x0001, 0, 0, NULL, NULL},
        {0x2803, NULL, 0x0002, 0, 0, NULL, NULL},
        {0x1001, NULL, 0x0003,
         GATT_PERM_READ | GATT_PERM_WRITE | GATT_PERM_READ_ENC | GATT_PERM_WRITE_ENC, 20,
         test_read_handler, test_write_handler},
    };
    gatt_mini_register_service(
        &(gatt_service_t){.service_handle = 0x0001, .num_attrs = 3, .attrs = enc_attrs});

    /* Unencrypted read -> ATT Error 0x06 (0x01 = Error Response, 0x0A =
     * Read Request, handle echoed). */
    uint8_t rd[] = {0x0A, 0x03, 0x00};
    gatt_mini_process_acl(0x0042, rd, sizeof(rd));
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x01);
    ASSERT_EQ(pkt->data[5], 0x0A);
    ASSERT_EQ(pkt->data[6], 0x03);
    ASSERT_EQ(pkt->data[7], 0x00);
    ASSERT_EQ(pkt->data[8], 0x06);

    /* Unencrypted write -> the same error (0x12 = Write Request). */
    uint8_t wr[] = {0x12, 0x03, 0x00, 'X'};
    gatt_mini_process_acl(0x0042, wr, sizeof(wr));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x01);
    ASSERT_EQ(pkt->data[5], 0x12);
    ASSERT_EQ(pkt->data[6], 0x03);
    ASSERT_EQ(pkt->data[7], 0x00);
    ASSERT_EQ(pkt->data[8], 0x06);
    ASSERT_EQ(s_write_count, 0); /* handler never reached */

    /* Encrypt the link: both operations succeed. */
    gatt_mini_set_link_encrypted(0x0042, true);
    gatt_mini_process_acl(0x0042, rd, sizeof(rd));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x0B); /* Read Response */
    ASSERT_EQ(pkt->data[5], 'h');  /* "hello" from test_read_handler */
    ASSERT_EQ(pkt->data[6], 'e');

    gatt_mini_process_acl(0x0042, wr, sizeof(wr));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x13); /* Write Response */
    ASSERT_EQ(s_write_count, 1);
    ASSERT_EQ(s_last_write_handle, 0x0003);
}

/* ========== P1 KDP SERVICE + DRAIN GATE TESTS ========== */

/* KDP service UUID 19b10000-0000-537e-4f6c-d104768a1214 in little-endian
 * wire order — the exact bytes ports/miniBLE/miniBLE.c advertises
 * (mini_ble_adv_uuid128) and serialises in Read By Group Type responses.
 * All three arrays are the generated src/ble_ids.h macros (tools/ble_ids.py
 * single source), so the client-simulator request bytes cannot drift from
 * what the firmware serves (audit F-07: they used to be hand-mirrored). */
static const uint8_t kdp_svc_uuid128[16] = AP510_BLE_UUID_BYTES_KDP_SERVICE;

/* KDP chunk characteristic UUID 19b10000-1003-537e-4f6c-d104768a1214 in the
 * same wire order (ports/miniBLE/miniBLE.c kdp_chunk_uuid128). */
static const uint8_t kdp_chunk_uuid128[16] = AP510_BLE_UUID_BYTES_KDP_CHUNK;

/* KDP uplink characteristic UUID 19b10000-1004-537e-4f6c-d104768a1214 in the
 * same wire order (ports/miniBLE/miniBLE.c uplink_uuid128). */
static const uint8_t uplink_uuid128[16] = AP510_BLE_UUID_BYTES_UPLINK;

/* P1 host-test gate case 1 (BLE_MIGRATION.md §3 P1 "Host-test gate"): the
 * KDP service registered by mini_ble_init() must be discoverable by its
 * 128-bit UUID with the deterministic handles a client caches — service
 * 0x0001..0x000B in the full P2 mirror layout (Status …1001 + Command …1002
 * + KDP chunk …1003 + Uplink …1004, per miniBLE.c §1.3 — audit F-03), chunk
 * value …1003 at 0x0008, chunk CCCD at 0x0009, uplink value …1004 at
 * 0x000B (mini_ble_uplink_handle()). */
static void test_kdp_service_128_discovery(void) {
    mock_radio_reset();
    ASSERT_EQ(mini_ble_init("KIN Media", NULL), MINI_BLE_OK);

    /* Read By Group Type (0x10, 0x2800) over the KDP service range: a
     * 20-byte element (2+2 handle pair + 16-byte UUID) spanning
     * 0x0001..0x000B (Status …1001 value + CCCD, Command …1002 value,
     * KDP chunk …1003 value + CCCD, Uplink …1004 decl + value). */
    uint8_t svc_req[] = {0x10, 0x01, 0x00, 0x0B, 0x00, 0x00, 0x28};
    gatt_mini_process_acl(0x0042, svc_req, sizeof(svc_req));
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x11); /* Read By Group Type Response */
    ASSERT_EQ(pkt->data[5], 20);   /* element size = 4 + 16 */
    ASSERT_EQ(pkt->data[6], 0x01); /* service start handle 0x0001 */
    ASSERT_EQ(pkt->data[7], 0x00);
    ASSERT_EQ(pkt->data[8], 0x0B); /* service end handle 0x000B */
    ASSERT_EQ(pkt->data[9], 0x00);
    ASSERT_MEM(pkt->data + 10, kdp_svc_uuid128, 16);

    /* Read By Type (0x08) for the 128-bit uplink characteristic …1004: the
     * value attribute must sit at handle 0x000B (mini_ble_uplink_handle()). */
    uint8_t uplink_req[21];
    uplink_req[0] = 0x08;
    uplink_req[1] = 0x01; /* start 0x0001 */
    uplink_req[2] = 0x00;
    uplink_req[3] = 0x0B; /* end 0x000B */
    uplink_req[4] = 0x00;
    memcpy(uplink_req + 5, uplink_uuid128, sizeof(uplink_uuid128));
    gatt_mini_process_acl(0x0042, uplink_req, sizeof(uplink_req));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x09); /* Read By Type Response */
    ASSERT_EQ(pkt->data[5], 2);    /* element: handle + empty stored value */
    ASSERT_EQ(pkt->data[6], 0x0B); /* uplink value handle */
    ASSERT_EQ(pkt->data[7], 0x00);
    ASSERT_EQ(mini_ble_uplink_handle(), 0x000B);

    /* Read By Type (0x08) for the 128-bit chunk characteristic …1003: the
     * value attribute must sit at handle 0x0008 (mini_ble_kdp_chunk_handle()). */
    uint8_t chunk_req[21];
    chunk_req[0] = 0x08;
    chunk_req[1] = 0x01; /* start 0x0001 */
    chunk_req[2] = 0x00;
    chunk_req[3] = 0x09; /* end 0x0009 */
    chunk_req[4] = 0x00;
    memcpy(chunk_req + 5, kdp_chunk_uuid128, sizeof(kdp_chunk_uuid128));
    gatt_mini_process_acl(0x0042, chunk_req, sizeof(chunk_req));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x09); /* Read By Type Response */
    ASSERT_EQ(pkt->data[5], 2);    /* element: handle + empty stored value */
    ASSERT_EQ(pkt->data[6], 0x08); /* chunk value handle */
    ASSERT_EQ(pkt->data[7], 0x00);

    /* Read By Type (0x08) for the Client Characteristic Configuration
     * Descriptor (0x2902) inside the chunk declaration range: the chunk CCCD
     * must sit at handle 0x0009 — value handle + 1 — so the client's
     * subscribe write lands where mini_ble_notify_enabled() looks. */
    uint8_t cccd_req[] = {0x08, 0x07, 0x00, 0x09, 0x00, 0x02, 0x29};
    gatt_mini_process_acl(0x0042, cccd_req, sizeof(cccd_req));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x09);
    ASSERT_EQ(pkt->data[5], 4);    /* element: handle + 16-bit declaration UUID */
    ASSERT_EQ(pkt->data[6], 0x09); /* chunk CCCD handle */
    ASSERT_EQ(pkt->data[7], 0x00);
}

/* Encode and submit a KDP frame that spans multiple chunks at the default
 * 23-byte ATT MTU: per-chunk KDP payload is 23 - 3 (ATT notify header) - 6
 * (chunk header) = 14 bytes. A clear + one v8 style/rect pair + END_FRAME is
 * 6 + 3 + (1 + KDP_OP_STYLE_PAYLOAD) + (1 + KDP_OP_RECT_PAYLOAD) + 1 + 2
 * = 41 bytes, i.e. 3 chunks — more than one and inside the 4-chunk cap. */
static void kdp_submit_multi_chunk_frame(int *out_chunks) {
    kdp_stream_init(23);
    ASSERT(kdp_stream_begin_frame(0x0000));
    kdp_encoder_t *enc = kdp_stream_encoder();
    ASSERT(enc != NULL);
    ASSERT(kdp_encode_clear(enc, 0x0000));
    ASSERT(kdp_encode_rect(enc, 10, 20, 30, 40, 0xF800));
    ASSERT(kdp_stream_end_frame());
    *out_chunks = (int)kdp_stream_transport()->chunk_count;
}

/* P1 host-test gate case 2 (BLE_MIGRATION.md §3 P1.5): a multi-chunk KDP
 * frame must drain in ONE ble_mini_kdp_drain() pass — no one-chunk-per-timer
 * serialisation. Phases:
 *   A) connected + subscribed: one pass emits every chunk as an ATT Handle
 *      Value Notification on …1003 and the stream is fully drained;
 *   B) never-drop gate: with the CCCD cleared there is no subscriber, so
 *      drain returns 0, emits nothing and leaves the frame intact;
 *   C) back-pressure: with the radio TX ring full, drain stops at the refused
 *      chunk, returns BLE_MINI_KDP_DRAIN_BACKPRESSURE, and the undelivered
 *      remainder stays in the stream for the next pass. */
static void test_kdp_batched_notify(void) {
    /* ---- Phase A: batched drain ---- */
    mock_radio_reset();
    ASSERT_EQ(mini_ble_init("KIN Media", NULL), MINI_BLE_OK);
    ASSERT(!mini_ble_connected());
    ASSERT_EQ(mini_ble_kdp_chunk_handle(), 0x0008);

    /* HCI LE Meta / Enhanced Connection Complete (0x3E/0x0A) in miniBLE's
     * event convention (LE_SUBEVT at evt[2], handle at evt[4..5]): the
     * one-shot mini_ble_init() installed hci_evt_handler, so this registers
     * connection 0x002A and mini_ble_connected() turns true. */
    uint8_t conn_evt[24] = {0};
    conn_evt[0] = 0x3E; /* LE Meta event code */
    conn_evt[1] = 0x13; /* HCI plen */
    conn_evt[2] = 0x0A; /* Enhanced Connection Complete subevent */
    conn_evt[4] = 0x2A; /* connection handle 0x002A */
    mock_radio_inject_evt(conn_evt, sizeof(conn_evt));
    mock_radio_poll();
    ASSERT(mini_ble_connected());

    /* Subscribe: write 0x0001 (notify) to the KDP chunk CCCD at 0x0009
     * (chunk value 0x0008 + 1 in the P2 mirror layout). */
    uint8_t cccd_on[] = {0x12, 0x09, 0x00, 0x01, 0x00};
    gatt_mini_process_acl(0x002A, cccd_on, sizeof(cccd_on));
    ASSERT(mini_ble_notify_enabled(mini_ble_kdp_chunk_handle()));

    int chunks = 0;
    kdp_submit_multi_chunk_frame(&chunks);
    ASSERT(chunks > 1);
    ASSERT((unsigned int)chunks <= BLE_MINI_KDP_MAX_CHUNKS_PER_PASS);

    int before = mock_radio_acl_send_count();
    int drained = ble_mini_kdp_drain(mini_ble_kdp_chunk_handle());
    ASSERT_EQ(drained, chunks); /* one pass — no per-timer serialisation */
    ASSERT_EQ(mock_radio_acl_send_count(), before + chunks);

    for (int i = 0; i < chunks; i++) {
        const mock_pkt_t *p = mock_radio_acl_at(before + i);
        ASSERT(p != NULL);
        ASSERT_EQ(p->conn_handle, 0x002A);
        ASSERT_EQ(p->data[4], 0x1B); /* ATT Handle Value Notification */
        ASSERT_EQ(p->data[5], 0x08); /* chunk value handle 0x0008 */
        ASSERT_EQ(p->data[6], 0x00);
        ASSERT_EQ((unsigned int)p->data[7], KDP_VERSION); /* chunk header: version */
        ASSERT_EQ(p->data[9], (uint8_t)i);                /* chunk_index */
        ASSERT_EQ(p->data[10], (uint8_t)chunks);          /* chunk_count */
        ASSERT_EQ((unsigned int)p->data[11], 0U);         /* flags: dialect clear, no FINAL bit */
        if (i == chunks - 1) {
            /* Completeness is transport state: chunk_index + 1 == chunk_count. */
            ASSERT_EQ((unsigned int)p->data[9] + 1U, (unsigned int)chunks);
        }
    }

    /* The frame is fully drained: no chunks remain in the stream. */
    uint8_t scratch[MINI_BLE_MTU_MAX];
    size_t n = 0;
    ASSERT(!kdp_stream_next_chunk(scratch, sizeof(scratch), &n));
    ASSERT(!kdp_stream_pending());

    /* ---- Phase B: no subscriber → drain must not touch the stream ---- */
    uint8_t cccd_off[] = {0x12, 0x09, 0x00, 0x00, 0x00};
    gatt_mini_process_acl(0x002A, cccd_off, sizeof(cccd_off));
    ASSERT(!mini_ble_notify_enabled(mini_ble_kdp_chunk_handle()));

    kdp_submit_multi_chunk_frame(&chunks);
    before = mock_radio_acl_send_count();
    ASSERT_EQ(ble_mini_kdp_drain(mini_ble_kdp_chunk_handle()), 0);
    ASSERT_EQ(mock_radio_acl_send_count(), before); /* nothing emitted */
    ASSERT(kdp_stream_pending());                   /* every chunk kept */
    ASSERT(kdp_stream_next_chunk(scratch, sizeof(scratch), &n));

    /* ---- Phase C: radio back-pressure ---- */
    uint8_t cccd_on2[] = {0x12, 0x09, 0x00, 0x01, 0x00};
    gatt_mini_process_acl(0x002A, cccd_on2, sizeof(cccd_on2));
    ASSERT(mini_ble_notify_enabled(mini_ble_kdp_chunk_handle()));

    /* Fill the mock's 256-slot ACL capture so the next radio_mini_acl_send()
     * fails — the same "TX ring full" back-pressure the register-level radio
     * reports when its vring cannot take a packet. Earlier phases already
     * used 6 slots (3 subscribe/write responses + 3 Phase-A notifications),
     * so only 256 - 6 = 250 more fit. */
    uint8_t dummy[2] = {0xEE, 0xFF};
    int fill_slots = 256 - mock_radio_acl_send_count();
    for (int i = 0; i < fill_slots; i++)
        ASSERT_EQ(gatt_mini_send_notify(0x002A, 0x0008, dummy, sizeof(dummy)), 0);

    kdp_submit_multi_chunk_frame(&chunks);
    ASSERT(chunks > 1);
    ASSERT((unsigned int)chunks <= BLE_MINI_KDP_MAX_CHUNKS_PER_PASS);
    before = mock_radio_acl_send_count();
    ASSERT_EQ(ble_mini_kdp_drain(mini_ble_kdp_chunk_handle()), BLE_MINI_KDP_DRAIN_BACKPRESSURE);
    ASSERT_EQ(mock_radio_acl_send_count(), before); /* refused chunk not emitted */
    ASSERT(kdp_stream_pending());                   /* remainder kept for next pass */
    ASSERT(kdp_stream_next_chunk(scratch, sizeof(scratch), &n));
}

/* ── Uplink …1004 dispatch (audit finding F-03) ─────────────────────────── */

/* Capture sink for kdp_uplink_decode: copies each event's payload values
 * synchronously (the header contract — payload is only valid for the call). */
typedef struct {
    kdp_uplink_event_t events[8];
    uint8_t enc[8];
    int16_t position[8];
    uint8_t btn[8];
    uint8_t btn_state[8];
    uint8_t btn_seq[8];
    int count;
} uplink_capture_t;

static void uplink_capture_cb(kdp_uplink_event_t event, const void *payload, void *context) {
    uplink_capture_t *cap = (uplink_capture_t *)context;
    if (cap == NULL || cap->count >= 8)
        return;
    cap->events[cap->count] = event;
    switch (event) {
    case KDP_UPLINK_EVENT_ENC_STATE: {
        const kdp_uplink_enc_state_t *enc = (const kdp_uplink_enc_state_t *)payload;
        cap->enc[cap->count] = enc->enc;
        cap->position[cap->count] = enc->position;
        break;
    }
    case KDP_UPLINK_EVENT_BTN_EVENT: {
        const kdp_uplink_btn_event_t *btn = (const kdp_uplink_btn_event_t *)payload;
        cap->btn[cap->count] = btn->btn;
        cap->btn_state[cap->count] = btn->state;
        cap->btn_seq[cap->count] = btn->seq;
        break;
    }
    case KDP_UPLINK_EVENT_RESYNC_REQUEST:
        /* No payload (NULL); nothing to copy. */
        break;
    }
    cap->count++;
}

/* Pins the uplink opcode/length table (src/kdp_uplink.h, frozen to match
 * desktop/kdp_decoder.h): RESYNC_REQUEST is a 1-byte control write,
 * ENC_STATE and BTN_EVENT are 4 bytes, and every other opcode is unknown
 * (length 0 — never guessed past). Also pins the decoder's
 * never-partially-apply rule and the apply-side semantics the bridge/desktop
 * tools rely on: ENC_STATE sets the absolute encoder position (the single
 * authority the INPUT_STATE echo reports), BTN_EVENT drives the press state
 * with a rising-edge latch, and RESYNC_REQUEST asks the stream for a
 * CHECKPOINT|RESYNC answer. */
static void test_uplink_opcode_length_table(void) {
    ASSERT_EQ((int)kdp_uplink_message_length((uint8_t)KDP_UPLINK_OP_RESYNC_REQUEST), 1);
    ASSERT_EQ((int)kdp_uplink_message_length((uint8_t)KDP_UPLINK_OP_ENC_STATE), 4);
    ASSERT_EQ((int)kdp_uplink_message_length((uint8_t)KDP_UPLINK_OP_BTN_EVENT), 4);
    ASSERT_EQ((int)kdp_uplink_message_length(0x03), 0); /* unknown opcodes */
    ASSERT_EQ((int)kdp_uplink_message_length(0xFF), 0);

    /* Batch decode: op by op, in order, payloads byte-exact. */
    uplink_capture_t cap;
    memset(&cap, 0, sizeof(cap));
    const uint8_t batch[] = {
        (uint8_t)KDP_UPLINK_OP_ENC_STATE,
        0x00,
        0x34,
        0x12, /* enc 0, position 0x1234 = 4660 */
        (uint8_t)KDP_UPLINK_OP_BTN_EVENT,
        0x00,
        (uint8_t)KDP_BTN_STATE_DOWN,
        0x2A,
        (uint8_t)KDP_UPLINK_OP_RESYNC_REQUEST,
    };
    unsigned int n = kdp_uplink_decode(batch, sizeof(batch), uplink_capture_cb, &cap);
    ASSERT_EQ((int)n, 3);
    ASSERT_EQ(cap.count, 3);
    ASSERT_EQ((int)cap.events[0], (int)KDP_UPLINK_EVENT_ENC_STATE);
    ASSERT_EQ((int)cap.enc[0], 0);
    ASSERT_EQ((int)cap.position[0], 0x1234);
    ASSERT_EQ((int)cap.events[1], (int)KDP_UPLINK_EVENT_BTN_EVENT);
    ASSERT_EQ((int)cap.btn[1], 0);
    ASSERT_EQ((int)cap.btn_state[1], (int)KDP_BTN_STATE_DOWN);
    ASSERT_EQ((int)cap.btn_seq[1], 0x2A);
    ASSERT_EQ((int)cap.events[2], (int)KDP_UPLINK_EVENT_RESYNC_REQUEST);

    /* Unknown opcode stops the walk: nothing after it is applied. */
    memset(&cap, 0, sizeof(cap));
    const uint8_t bad[] = {(uint8_t)KDP_UPLINK_OP_ENC_STATE, 0x00, 0x01, 0x00, 0x7F,
                           (uint8_t)KDP_UPLINK_OP_BTN_EVENT, 0x00, 0x01, 0x05};
    ASSERT_EQ((int)kdp_uplink_decode(bad, sizeof(bad), uplink_capture_cb, &cap), 1);
    ASSERT_EQ(cap.count, 1);

    /* Truncated messages are never partially applied. */
    memset(&cap, 0, sizeof(cap));
    const uint8_t short_enc[] = {(uint8_t)KDP_UPLINK_OP_ENC_STATE, 0x00};
    ASSERT_EQ((int)kdp_uplink_decode(short_enc, sizeof(short_enc), uplink_capture_cb, &cap), 0);
    ASSERT_EQ(cap.count, 0);
    memset(&cap, 0, sizeof(cap));
    const uint8_t short_btn[] = {(uint8_t)KDP_UPLINK_OP_BTN_EVENT, 0x00, 0x01};
    ASSERT_EQ((int)kdp_uplink_decode(short_btn, sizeof(short_btn), uplink_capture_cb, &cap), 0);
    ASSERT_EQ(cap.count, 0);

    /* NULL safety: no data or no callback decodes nothing. */
    ASSERT_EQ((int)kdp_uplink_decode(NULL, 4U, uplink_capture_cb, &cap), 0);
    ASSERT_EQ((int)kdp_uplink_decode(batch, sizeof(batch), NULL, NULL), 0);

    /* Apply side into the device's input pipeline (the same kin_input state
     * the physical thumb-ring drives, docs/KDP.md §3.5). */
    kin_input_init();
    ASSERT_EQ((int)kin_input_encoder_position(), 0);

    const uint8_t enc_state[] = {(uint8_t)KDP_UPLINK_OP_ENC_STATE, 0x00, 0xFB, 0xFF};
    ASSERT_EQ((int)kdp_uplink_apply(enc_state, sizeof(enc_state)), 1);
    ASSERT_EQ((int)kin_input_encoder_position(), -5);

    const uint8_t btn_down[] = {(uint8_t)KDP_UPLINK_OP_BTN_EVENT, 0x00, (uint8_t)KDP_BTN_STATE_DOWN,
                                0x07};
    const uint8_t btn_up[] = {(uint8_t)KDP_UPLINK_OP_BTN_EVENT, 0x00, (uint8_t)KDP_BTN_STATE_UP,
                              0x07};
    ASSERT_EQ((int)kdp_uplink_apply(btn_down, sizeof(btn_down)), 1);
    ASSERT(kin_input_pressed());
    ASSERT(kin_input_take_press_event()); /* rising edge latched */
    ASSERT_EQ((int)kdp_uplink_apply(btn_up, sizeof(btn_up)), 1);
    ASSERT(!kin_input_pressed());

    const uint8_t unknown[] = {0x7F, 0x00, 0x01, 0x02};
    ASSERT_EQ((int)kdp_uplink_apply(unknown, sizeof(unknown)), 0);
    ASSERT_EQ((int)kdp_uplink_apply(enc_state, 0U), 0);
    ASSERT_EQ((int)kdp_uplink_apply(enc_state, 5U), 0);
    ASSERT_EQ((int)kin_input_encoder_position(), -5); /* unknown/short writes changed nothing */
}

/* Audit F-03: the shipping miniBLE image must accept the uplink writes the
 * bridge/desktop tools actually send (tools/kdp_ble_bridge.py writes
 * ENC_STATE/BTN_EVENT/RESYNC_REQUEST to …1004; desktop kin_live encodes the
 * same bytes via kdp_client_encode_*). Drives the ATT Write Request
 * (0x12 — BTN_EVENT/RESYNC, the reliable ACKed path) and Write Command
 * (0x52 — ENC_STATE, the high-rate lossy-ok path) against
 * mini_ble_uplink_handle() and asserts the kdp_uplink apply path lands in
 * the device's input pipeline, plus the ENC gate parity (unencrypted Write
 * Request -> ATT error 0x06, like the Command …1002 row) and the
 * malformed-write rule (dropped at the decoder, still accepted at the ATT
 * layer — a newer client must not make writes start failing). */
static void test_uplink_char_write_dispatch(void) {
    mock_radio_reset();
    /* mini_ble_init() already ran (one-shot) and registered the KDP mirror;
     * force the link unencrypted first so the ENC gate is observable. */
    gatt_mini_set_link_encrypted(0x0042, false);
    kin_input_init();

    /* Unencrypted Write Request -> ATT Error 0x06 (insufficient encryption),
     * echoing the write opcode and the uplink value handle. */
    uint8_t resync_wr[] = {0x12, 0x0B, 0x00, (uint8_t)KDP_UPLINK_OP_RESYNC_REQUEST};
    gatt_mini_process_acl(0x0042, resync_wr, sizeof(resync_wr));
    const mock_pkt_t *pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x01); /* ATT Error Response */
    ASSERT_EQ(pkt->data[5], 0x12);
    ASSERT_EQ(pkt->data[6], 0x0B);
    ASSERT_EQ(pkt->data[7], 0x00);
    ASSERT_EQ(pkt->data[8], 0x06); /* ATT_ERR_INSUFFICIENT_ENC */

    gatt_mini_set_link_encrypted(0x0042, true);

    /* ENC_STATE via Write Command (0x52, no response): the high-rate state
     * sync the tools send with response=False. The derived message length is
     * 4 bytes even when a trailing byte rides along (padding is never
     * decoded as a second message). */
    uint8_t enc_cmd[] = {0x52, 0x0B, 0x00, (uint8_t)KDP_UPLINK_OP_ENC_STATE,
                         0x00, 0xFB, 0xFF, 0xAA};
    gatt_mini_process_acl(0x0042, enc_cmd, sizeof(enc_cmd));
    ASSERT_EQ((int)kin_input_encoder_position(), -5);

    /* BTN_EVENT DOWN via Write Command: press latched. */
    uint8_t btn_cmd[] = {
        0x52, 0x0B, 0x00, (uint8_t)KDP_UPLINK_OP_BTN_EVENT, 0x00, (uint8_t)KDP_BTN_STATE_DOWN,
        0x07};
    gatt_mini_process_acl(0x0042, btn_cmd, sizeof(btn_cmd));
    ASSERT(kin_input_pressed());
    ASSERT(kin_input_take_press_event()); /* rising edge latched */

    /* BTN_EVENT UP via Write Request (0x12, the ATT-ACKed reliable path). */
    uint8_t btn_wr[] = {
        0x12, 0x0B, 0x00, (uint8_t)KDP_UPLINK_OP_BTN_EVENT, 0x00, (uint8_t)KDP_BTN_STATE_UP, 0x07};
    gatt_mini_process_acl(0x0042, btn_wr, sizeof(btn_wr));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x13); /* Write Response */
    ASSERT(!kin_input_pressed());

    /* Unknown opcode: dropped by the decoder (no state change) but still
     * answered at the ATT layer — never reject (Cordio parity). */
    uint8_t unknown_wr[] = {0x12, 0x0B, 0x00, 0x7F, 0x00};
    gatt_mini_process_acl(0x0042, unknown_wr, sizeof(unknown_wr));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x13);
    ASSERT_EQ((int)kin_input_encoder_position(), -5); /* unchanged */

    /* RESYNC_REQUEST: the next completed frame answers with CHECKPOINT|RESYNC
     * (KDP.md §3.6). kdp_stream_init clears any stale resync, so it runs
     * before the control write. */
    kdp_stream_init(23);
    gatt_mini_process_acl(0x0042, resync_wr, sizeof(resync_wr));
    pkt = mock_radio_last_acl();
    ASSERT_EQ(pkt->data[4], 0x13); /* Write Response */
    ASSERT(kdp_stream_begin_frame(0x0000));
    kdp_encoder_t *enc = kdp_stream_encoder();
    ASSERT(enc != NULL);
    ASSERT(kdp_encode_rect(enc, 10, 20, 30, 40, 0xF800));
    ASSERT(kdp_stream_end_frame());
    uint8_t scratch[MINI_BLE_MTU_MAX];
    size_t n = 0;
    ASSERT(kdp_stream_next_chunk(scratch, sizeof(scratch), &n));
    /* The answer is a decoded op, not a header bit: the pin would refuse a
     * frame carrying CHECKPOINT/RESYNC in byte 4 before decoding any op. */
    ASSERT_EQ(scratch[4], 0U);
    ASSERT(n > (size_t)KDP_CHUNK_HEADER_SIZE);
    ASSERT_EQ(scratch[KDP_CHUNK_HEADER_SIZE], (uint8_t)KDP_OP_FONT_FACE);
    ASSERT_EQ(scratch[KDP_CHUNK_HEADER_SIZE + 1U + KDP_OP_FONT_FACE_FONT_OFF],
              (uint8_t)KDP_SYNC_FONT_ID);
    ASSERT_EQ(scratch[KDP_CHUNK_HEADER_SIZE + 1U + KDP_OP_FONT_FACE_FLAGS_OFF],
              (uint8_t)(KDP_FONT_FLAG_CHECKPOINT | KDP_FONT_FLAG_RESYNC));
    ASSERT((kdp_sync_flags_from_payload(scratch + KDP_CHUNK_HEADER_SIZE,
                                        n - (size_t)KDP_CHUNK_HEADER_SIZE) &
            (uint8_t)KDP_FONT_FLAG_RESYNC) != 0U);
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

    printf("\n--- ISO (LE Audio) HCI Layer ---\n");
    TEST("hci_le_set_cig_params", test_hci_le_set_cig_params);
    TEST("hci_le_create_cis", test_hci_le_create_cis);
    TEST("hci_le_remove_cig_accept_reject", test_hci_le_remove_cig_accept_reject);
    TEST("hci_le_create_bis", test_hci_le_create_bis);
    TEST("hci_le_big_create_sync", test_hci_le_big_create_sync);
    TEST("hci_le_setup_iso_data_path", test_hci_le_setup_iso_data_path);
    TEST("hci_le_remove_iso_data_path", test_hci_le_remove_iso_data_path);

    printf("\n--- ATT/GATT Layer ---\n");
    TEST("gatt_mtu", test_gatt_mtu);
    TEST("gatt_read_by_group", test_gatt_read_by_group);
    TEST("gatt_read_by_group_128", test_gatt_read_by_group_128);
    TEST("gatt_find_info_128", test_gatt_find_info_128);
    TEST("gatt_read_req", test_gatt_read_req);
    TEST("gatt_read_blob", test_gatt_read_blob);
    TEST("gatt_write_req", test_gatt_write_req);
    TEST("gatt_write_cccd", test_gatt_write_cccd);
    TEST("gatt_activity_events", test_gatt_activity_events);
    TEST("gatt_long_write", test_gatt_long_write);
    TEST("gatt_global_handle_indexing", test_gatt_global_handle_indexing);
    TEST("gatt_oversize_read_response", test_gatt_oversize_read_response);
    TEST("gatt_find_info_bounded", test_gatt_find_info_bounded);
    TEST("gatt_read_by_type_bounded", test_gatt_read_by_type_bounded);
    TEST("gatt_prep_write_bounded", test_gatt_prep_write_bounded);
    TEST("gatt_notify", test_gatt_notify);
    TEST("gatt_indicate", test_gatt_indicate);

    printf("\n--- LE Audio Services ---\n");
    TEST("le_audio_services_discovery", test_le_audio_services_discovery);
    TEST("le_audio_pacs_read_pac", test_le_audio_pacs_read_pac);
    TEST("le_audio_ascs_ase_ctrl_pt", test_le_audio_ascs_ase_ctrl_pt);

    printf("\n--- ASE State Machine ---\n");
    TEST("ase_transitions", test_ase_transitions);
    TEST("ase_invalid_transitions", test_ase_invalid_transitions);
    TEST("ase_update_metadata", test_ase_update_metadata);
    TEST("ase_long_config_pdu", test_ase_long_config_pdu);

    printf("\n--- CIG Lifecycle ---\n");
    TEST("cig_add_remove", test_cig_add_remove);

    printf("\n--- ISO Hooks ---\n");
    TEST("iso_init", test_iso_init);
    TEST("iso_event_hook", test_iso_event_hook);
    TEST("iso_sdu_ring", test_iso_sdu_ring);
    TEST("iso_radio_rx", test_iso_radio_rx);
    TEST("codec_bind", test_codec_bind);

    printf("\n--- SMP LESC ---\n");
    TEST("smp_lesc_hook", test_smp_lesc_hook);

    printf("\n--- SMP Layer ---\n");
    TEST("smp_pairing_req", test_smp_pairing_req);
    TEST("smp_pairing_flow", test_smp_pairing_flow);

    printf("\n--- End-to-End Scenarios ---\n");
    TEST("scenario_adv_connect", test_scenario_adv_connect_disconnect);
    TEST("scenario_conn_handle", test_scenario_connection_handle);

    /* P2 must run BEFORE P1: mini_ble_init() is one-shot, and only its
     * first call installs hci_evt_handler (the connection-registration and
     * event-delivery path the P2 and P1 tests drive), registers the KDP/DIS
     * services and stores the app event callback (test_app_cb). The P1 KDP
     * tests' own mini_ble_init() calls then no-op. P1 must run BEFORE P0:
     * the P0 tests replace the HCI event callback with test_evt_cb, which
     * would strand the P1 connection event before it reaches miniBLE. */
    printf("\n--- P2 Security + Connection Parity ---\n");
    TEST("encryption_state_events", test_encryption_state_events);
    TEST("hci_plen_payload_offsets", test_hci_plen_payload_offsets);
    TEST("conn_params_on_connect", test_conn_params_on_connect);
    TEST("command_status_parity", test_command_status_parity);
    TEST("pawr_events", test_pawr_events);
    TEST("pawr_sync_subevents_auto", test_pawr_sync_subevents_auto);

    printf("\n--- P1 KDP Service + Drain Gate ---\n");
    TEST("kdp_service_128_discovery", test_kdp_service_128_discovery);
    TEST("kdp_batched_notify", test_kdp_batched_notify);
    /* Uplink …1004 (audit F-03) runs inside the P1 section: the KDP service
     * table is registered by the first mini_ble_init() and the P2 GATT ENC
     * gate test (which clears it via test_gatt_setup) runs after. */
    TEST("uplink_opcode_length_table", test_uplink_opcode_length_table);
    TEST("uplink_char_write_dispatch", test_uplink_char_write_dispatch);

    /* The P2 GATT ENC gate must run AFTER the P1 KDP tests: test_gatt_setup()
     * calls gatt_mini_init(), which clears the service table the P1 tests
     * read. Nothing after it (P0) touches the GATT service table. */
    printf("\n--- P2 GATT ENC Permission Gate ---\n");
    TEST("gatt_enc_perm", test_gatt_enc_perm);

    printf("\n--- P0 Advertising + Transport Gate ---\n");
    TEST("adv_data_uuid_and_name", test_adv_data_uuid_and_name);
    TEST("radio_work_pending_gate", test_radio_work_pending_gate);
    TEST("init_stores_adv_name", test_init_stores_adv_name);
    TEST("hci_pawr_encoders", test_hci_pawr_encoders);
    TEST("pawr_advertise_sequence", test_pawr_advertise_sequence);

    printf("\n=== Results: %d passed, %d failed ===\n\n", s_passed, s_failed);
    return s_failed > 0 ? 1 : 0;
}
