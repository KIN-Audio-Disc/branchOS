/* SPDX-License-Identifier: BSD-3-Clause */
#include "smp_mini.h"
#include "radio_mini.h"
#include "hci_mini.h"

#include <string.h>
#include <stdio.h>

#define SMP_CODE_PAIRING_REQ       0x01
#define SMP_CODE_PAIRING_RSP       0x02
#define SMP_CODE_CONFIRM           0x03
#define SMP_CODE_RANDOM            0x04
#define SMP_CODE_PAIRING_FAILED    0x05
#define SMP_CODE_ENCRYPT_INFO      0x06
#define SMP_CODE_MASTER_ID         0x07
#define SMP_CODE_IDENTITY_INFO     0x08
#define SMP_CODE_IDENTITY_ADDR     0x09
#define SMP_CODE_SIGN_INFO         0x0A
#define SMP_CODE_SECURITY_REQ      0x0B
#define SMP_CODE_PUBLIC_KEY        0x0C
#define SMP_CODE_DHKEY_CHECK       0x0D
#define SMP_CODE_KEYPRESS          0x0E

static smp_config_t s_config;
static struct {
    uint16_t conn;
    uint8_t  role;
    uint8_t  tk[16];
    uint8_t  srand[16];
    uint8_t  mrand[16];
    uint8_t  sconfirm[16];
    uint8_t  mconfirm[16];
    uint8_t  stk[16];
    uint8_t  ltk[16];
    uint8_t  rand[8];
    uint16_t ediv;
    uint8_t  state;
    uint8_t  pair_req[7];
} s_ctx;

void smp_mini_init(const smp_config_t *config) {
    memset(&s_config, 0, sizeof(s_config));
    if (config) memcpy(&s_config, config, sizeof(s_config));
    memset(&s_ctx, 0, sizeof(s_ctx));
}

void smp_mini_set_ltk(uint16_t conn, const uint8_t *ltk) {
    if (s_ctx.conn == conn) memcpy(s_ctx.ltk, ltk, 16);
}

void smp_mini_set_irk(uint16_t conn, const uint8_t *irk) {
    (void)conn; (void)irk;
}

static void smp_send(uint16_t conn, const uint8_t *data, uint16_t len) {
    uint8_t buf[4 + len];
    buf[0] = len & 0xFF;
    buf[1] = (len >> 8) & 0xFF;
    buf[2] = 0x06;
    buf[3] = 0x00;
    memcpy(buf + 4, data, len);
    radio_mini_acl_send(conn, buf, 4 + len);
}

/* c1 function: confirm = AES(TK, XOR(random, 0x80...)) for Legacy Just Works */
static int compute_confirm(const uint8_t *tk, const uint8_t *rand, uint8_t *confirm) {
    uint8_t input[16];
    memcpy(input, rand, 16);
    input[0] ^= 0x80;
    return hci_le_encrypt(tk, input, confirm);
}

/* s1 function: STK generation for Legacy Just Works */
static int compute_stk(const uint8_t *tk, const uint8_t *srand, const uint8_t *mrand, uint8_t *stk) {
    uint8_t input[16];
    for (int i = 0; i < 8; i++) {
        input[i] = srand[i];
        input[8 + i] = mrand[i];
    }
    return hci_le_encrypt(tk, input, stk);
}

void smp_mini_process_pdu(uint16_t conn_handle, const uint8_t *data, uint16_t len) {
    if (len < 1) return;
    uint8_t code = data[0];
    s_ctx.conn = conn_handle;

    switch (code) {
    case SMP_CODE_PAIRING_REQ: {
        memset(&s_ctx, 0, sizeof(s_ctx));
        s_ctx.conn = conn_handle;
        memcpy(s_ctx.pair_req, data, len < 7 ? len : 7);
        uint8_t rsp[7];
        rsp[0] = SMP_CODE_PAIRING_RSP;
        rsp[1] = s_config.io_caps;
        rsp[2] = s_config.oob_flag;
        rsp[3] = s_config.auth_req;
        rsp[4] = s_config.max_key_size;
        rsp[5] = s_config.init_key_dist;
        rsp[6] = s_config.resp_key_dist;
        smp_send(conn_handle, rsp, 7);
        break;
    }
    case SMP_CODE_CONFIRM: {
        if (len < 17) { smp_send(conn_handle, (uint8_t[]){SMP_CODE_PAIRING_FAILED, SMP_ERR_INVALID_PARAM}, 2); break; }
        memcpy(s_ctx.mconfirm, data + 1, 16);
        memset(s_ctx.tk, 0, 16);
        hci_le_rand(s_ctx.srand);
        compute_confirm(s_ctx.tk, s_ctx.srand, s_ctx.sconfirm);
        uint8_t rsp[17];
        rsp[0] = SMP_CODE_CONFIRM;
        memcpy(rsp + 1, s_ctx.sconfirm, 16);
        smp_send(conn_handle, rsp, 17);
        break;
    }
    case SMP_CODE_RANDOM: {
        if (len < 17) { smp_send(conn_handle, (uint8_t[]){SMP_CODE_PAIRING_FAILED, SMP_ERR_INVALID_PARAM}, 2); break; }
        memcpy(s_ctx.mrand, data + 1, 16);
        uint8_t expected_confirm[16];
        compute_confirm(s_ctx.tk, s_ctx.mrand, expected_confirm);
        if (memcmp(expected_confirm, s_ctx.mconfirm, 16) != 0) {
            smp_send(conn_handle, (uint8_t[]){SMP_CODE_PAIRING_FAILED, SMP_ERR_CONFIRM_FAILED}, 2);
            break;
        }
        uint8_t rsp[17];
        rsp[0] = SMP_CODE_RANDOM;
        memcpy(rsp + 1, s_ctx.srand, 16);
        smp_send(conn_handle, rsp, 17);
        compute_stk(s_ctx.tk, s_ctx.srand, s_ctx.mrand, s_ctx.stk);
        hci_le_rand(s_ctx.rand);
        s_ctx.ediv = 0;
        uint8_t ei[16];
        memcpy(ei, s_ctx.stk, 16);
        uint8_t rsp2[17];
        rsp2[0] = SMP_CODE_ENCRYPT_INFO;
        memcpy(rsp2 + 1, s_ctx.ltk, 16);
        smp_send(conn_handle, rsp2, 17);
        break;
    }
    case SMP_CODE_ENCRYPT_INFO: {
        if (len >= 17) memcpy(s_ctx.ltk, data + 1, 16);
        break;
    }
    case SMP_CODE_MASTER_ID: {
        break;
    }
    case SMP_CODE_IDENTITY_INFO:
    case SMP_CODE_IDENTITY_ADDR:
    case SMP_CODE_SIGN_INFO:
        break;
    case SMP_CODE_PUBLIC_KEY:
        smp_send(conn_handle, (uint8_t[]){SMP_CODE_PAIRING_FAILED, SMP_ERR_PAIRING_NOT_SUPPORTED}, 2);
        break;
    case SMP_CODE_SECURITY_REQ: {
        uint8_t req[7];
        req[0] = SMP_CODE_PAIRING_REQ;
        req[1] = s_config.io_caps;
        req[2] = s_config.oob_flag;
        req[3] = s_config.auth_req;
        req[4] = s_config.max_key_size;
        req[5] = s_config.init_key_dist;
        req[6] = s_config.resp_key_dist;
        smp_send(conn_handle, req, 7);
        break;
    }
    case SMP_CODE_PAIRING_FAILED:
        break;
    default:
        break;
    }
}
