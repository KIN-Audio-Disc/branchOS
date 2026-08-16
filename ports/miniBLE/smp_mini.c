/* SPDX-License-Identifier: BSD-3-Clause */
#include "smp_mini.h"
#include "hci_mini.h"
#include "radio_mini.h"

#include <stdio.h>
#include <string.h>

#define SMP_CODE_PAIRING_REQ 0x01
#define SMP_CODE_PAIRING_RSP 0x02
#define SMP_CODE_CONFIRM 0x03
#define SMP_CODE_RANDOM 0x04
#define SMP_CODE_PAIRING_FAILED 0x05
#define SMP_CODE_ENCRYPT_INFO 0x06
#define SMP_CODE_MASTER_ID 0x07
#define SMP_CODE_IDENTITY_INFO 0x08
#define SMP_CODE_IDENTITY_ADDR 0x09
#define SMP_CODE_SIGN_INFO 0x0A
#define SMP_CODE_SECURITY_REQ 0x0B
#define SMP_CODE_PUBLIC_KEY 0x0C
#define SMP_CODE_DHKEY_CHECK 0x0D
#define SMP_CODE_KEYPRESS 0x0E

static smp_config_t s_config;
static smp_pairing_cb_t s_pairing_cb;
static struct {
    uint16_t conn;
    uint8_t role;
    uint8_t tk[16];
    uint8_t srand[16];
    uint8_t mrand[16];
    uint8_t sconfirm[16];
    uint8_t mconfirm[16];
    uint8_t stk[16];
    uint8_t ltk[16];
    uint8_t rand[8];
    uint16_t ediv;
    uint8_t state;
    uint8_t pair_req[7];
    /* Legacy key distribution state: the LTK/EDIV/RAND the responder
     * distributes (fresh random, P2 fix), the initiator's keys as received,
     * and the both-directions-complete flag that fires the pairing callback. */
    uint8_t peer_ltk[16];
    uint8_t peer_rand[8];
    uint16_t peer_ediv;
    uint8_t peer_enc_info_received;
    uint8_t peer_master_id_received;
    uint8_t resp_enc_keys_sent;
    uint8_t pairing_done;
    uint8_t irk[16];      /* our IRK (bond restore via smp_mini_set_irk) */
    uint8_t peer_irk[16]; /* initiator's IRK (IDENTITY_INFO, received) */
    /* LE Secure Connections state */
    bool lesc_active;
    bool lesc_pub_key_sent;
    bool lesc_dhkey_pending;
    uint8_t local_pub_key[64]; /* P-256 public key X||Y */
    uint8_t peer_pub_key[64];  /* peer P-256 public key X||Y */
    uint8_t dhkey[32];         /* derived DHKey from controller */
    uint8_t mac_key[16];       /* from f5 */
    uint8_t ltk_lesc[16];      /* from f5 */
    uint8_t n_local[16];       /* local nonce for SC confirm */
    uint8_t n_peer[16];        /* peer nonce */
    uint8_t confirm_local[16];
    uint8_t confirm_peer[16];
} s_ctx;

void smp_mini_init(const smp_config_t *config) {
    memset(&s_config, 0, sizeof(s_config));
    if (config)
        memcpy(&s_config, config, sizeof(s_config));
    memset(&s_ctx, 0, sizeof(s_ctx));
    s_pairing_cb = NULL;
}

void smp_mini_set_pairing_cb(smp_pairing_cb_t cb) {
    s_pairing_cb = cb;
}

void smp_mini_set_ltk(uint16_t conn, const uint8_t *ltk) {
    if (s_ctx.conn == conn)
        memcpy(s_ctx.ltk, ltk, 16);
}

void smp_mini_set_irk(uint16_t conn, const uint8_t *irk) {
    (void)conn;
    (void)irk;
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
static int compute_stk(const uint8_t *tk, const uint8_t *srand, const uint8_t *mrand,
                       uint8_t *stk) {
    uint8_t input[16];
    for (int i = 0; i < 8; i++) {
        input[i] = srand[i];
        input[8 + i] = mrand[i];
    }
    return hci_le_encrypt(tk, input, stk);
}

/* =====================================================================
 * AES-CMAC (RFC 4493) for LE Secure Connections
 * Uses hci_le_encrypt (AES-128 ECB) as the block primitive.
 * ===================================================================== */

static void xor_blocks(uint8_t *dst, const uint8_t *a, const uint8_t *b, int n) {
    for (int i = 0; i < n; i++)
        dst[i] = a[i] ^ b[i];
}

static void left_shift_one(uint8_t *out, const uint8_t *in, int n) {
    uint8_t carry = 0;
    for (int i = n - 1; i >= 0; i--) {
        out[i] = (in[i] << 1) | carry;
        carry = (in[i] & 0x80) ? 1 : 0;
    }
}

/* AES-128 ECB via controller — encrypt in[16] → out[16] with key[16] */
static int aes_ecb(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
    return hci_le_encrypt(key, in, out);
}

/* Generate K1/K2 subkeys per RFC 4493 §2.3 */
static void cmac_generate_subkey(const uint8_t key[16], uint8_t k1[16], uint8_t k2[16]) {
    uint8_t L[16], tmp[16];
    aes_ecb(key, (const uint8_t[16]){0}, L);
    left_shift_one(tmp, L, 16);
    memcpy(k1, tmp, 16);
    if (L[0] & 0x80)
        k1[15] ^= 0x87;
    left_shift_one(tmp, k1, 16);
    memcpy(k2, tmp, 16);
    if (k1[0] & 0x80)
        k2[15] ^= 0x87;
}

/* AES-CMAC-128 (RFC 4493) */
static int aes_cmac_128(const uint8_t key[16], const uint8_t *msg, uint16_t msg_len,
                        uint8_t out[16]) {
    uint8_t k1[16], k2[16], iv[16] = {0};
    int n_blocks = (msg_len + 15) / 16;
    int last_block_complete = (msg_len > 0) && (msg_len % 16 == 0);
    cmac_generate_subkey(key, k1, k2);

    for (int i = 0; i < n_blocks - 1; i++) {
        uint8_t block[16];
        memcpy(block, msg + i * 16, 16);
        xor_blocks(block, block, iv, 16);
        aes_ecb(key, block, iv);
    }
    /* Last block */
    uint8_t last[16];
    if (last_block_complete) {
        for (int i = 0; i < 16; i++)
            last[i] = msg[(n_blocks - 1) * 16 + i];
        xor_blocks(last, last, k1, 16);
    } else {
        int remaining = msg_len - (n_blocks - 1) * 16;
        memset(last, 0, 16);
        memcpy(last, msg + (n_blocks - 1) * 16, remaining);
        last[remaining] = 0x80;
        xor_blocks(last, last, k2, 16);
    }
    xor_blocks(last, last, iv, 16);
    return aes_ecb(key, last, out);
}

/* =====================================================================
 * LESC crypto functions per BT Core Spec Vol 3 Part H §2.2
 * ===================================================================== */

/* f4: Confirm generation — CMAC(PKx || PKy || nonce || io_cap, 0) */
static int __attribute__((unused)) smp_f4(const uint8_t pkx[32], const uint8_t pky[32],
                                          const uint8_t nonce[16], const uint8_t io_cap[7],
                                          uint8_t out[16]) {
    uint8_t msg[87]; /* pkx(32) || pky(32) || nonce(16) || io_cap(7) = 87 bytes total */
    memcpy(msg, pkx, 32);
    memcpy(msg + 32, pky, 32);
    memcpy(msg + 64, nonce, 16);
    memcpy(msg + 80, io_cap, 7);
    uint8_t zero_key[16] = {0};
    return aes_cmac_128(zero_key, msg, 72, out);
}

/* f5: Key derivation — DHKey + nonces + addresses → MacKey + LTK */
static int smp_f5(const uint8_t dhkey[32], const uint8_t n1[16], const uint8_t n2[16],
                  const uint8_t a1[6], const uint8_t a2[6], uint8_t mac_key[16], uint8_t ltk[16]) {
    /* M = salt || len(H) || H || len(CMAC) || P1 || P2
     * salt = 0x6C88869760F49430D2777CE2B2E3ED2B */
    static const uint8_t salt[16] = {0x6C, 0x88, 0x86, 0x97, 0x60, 0xF4, 0x94, 0x30,
                                     0xD2, 0x77, 0x7C, 0xE2, 0xB2, 0xE3, 0xED, 0x2B};
    /* PRK = CMAC_salt(dhkey) */
    uint8_t prk[16];
    aes_cmac_128(salt, dhkey, 32, prk);

    /* T = T(1) || T(2), T(i) = PRK || i || CMAC */
    uint8_t msg[55];
    uint8_t t1[16], t2[16];

    /* T1 */
    memcpy(msg, "\x38\x10", 2);
    msg[2] = 0x00;
    msg[3] = 0x00; /* type=0x38, len=0x0000 */
    msg[4] = 32;
    memcpy(msg + 5, n1, 16);
    memcpy(msg + 21, n2, 16);
    memcpy(msg + 37, a1, 6);
    msg[43] = 0x01;
    memcpy(msg + 44, a2, 6);
    msg[50] = 0x00;
    msg[51] = 0x01;
    aes_cmac_128(prk, msg, 52, t1);

    /* T2 */
    memcpy(msg, "\x38\x10", 2);
    msg[2] = 0x00;
    msg[3] = 0x00;
    msg[4] = 32;
    memcpy(msg + 5, n1, 16);
    memcpy(msg + 21, n2, 16);
    memcpy(msg + 37, a2, 6);
    msg[43] = 0x02;
    memcpy(msg + 44, a1, 6);
    msg[50] = 0x00;
    msg[51] = 0x01;
    aes_cmac_128(prk, msg, 52, t2);

    memcpy(mac_key, t1, 16);
    memcpy(ltk, t2, 16);
    return 0;
}

/* f6: DHKey check — CMAC(MacKey, nonces + addresses + io_cap) */
static int smp_f6(const uint8_t mac_key[16], const uint8_t n1[16], const uint8_t n2[16],
                  const uint8_t r1[6], const uint8_t r2[6], const uint8_t i1[7],
                  const uint8_t i2[7], uint8_t out[16]) {
    /* msg = r1||r2||i1||i2||n1||n2 */
    uint8_t msg[16 + 16 + 6 + 6 + 7 + 7];
    memcpy(msg, r1, 6);
    memcpy(msg + 6, r2, 6);
    memcpy(msg + 12, i1, 7);
    memcpy(msg + 19, i2, 7);
    memcpy(msg + 26, n1, 16);
    memcpy(msg + 42, n2, 16);
    return aes_cmac_128(mac_key, msg, 58, out);
}

/* g2: Numeric comparison — T = CMAC(PKax||PKay||Nb||Gb, 0), return 6 digits */
static int __attribute__((unused)) smp_g2(const uint8_t pkax[32], const uint8_t pkay[32],
                                          const uint8_t nb[16], const uint8_t gb[16],
                                          uint32_t *val) {
    uint8_t msg[96];
    memcpy(msg, pkax, 32);
    memcpy(msg + 32, pkay, 32);
    memcpy(msg + 64, nb, 16);
    memcpy(msg + 80, gb, 16);
    uint8_t result[16], zero_key[16] = {0};
    aes_cmac_128(zero_key, msg, 96, result);
    *val = ((uint32_t)result[0] << 24) | ((uint32_t)result[1] << 16) | ((uint32_t)result[2] << 8) |
           (uint32_t)result[3];
    *val %= 1000000;
    return 0;
}

/* Fire the pairing callback once both directions of the legacy key
 * distribution are complete: the responder sent its ENCRYPT_INFO + MASTER_ID
 * (when the config asks for ENC keys) and the initiator's ENCRYPT_INFO +
 * MASTER_ID were received (when init_key_dist asks for them). A direction
 * that does not distribute ENC keys is trivially complete. */
static void smp_check_pairing_done(uint16_t conn) {
    if (s_ctx.pairing_done)
        return;
    bool init_enc_done = !(s_config.init_key_dist & SMP_KEY_DIST_ENC_KEY) ||
                         (s_ctx.peer_enc_info_received && s_ctx.peer_master_id_received);
    bool resp_enc_done =
        !(s_config.resp_key_dist & SMP_KEY_DIST_ENC_KEY) || s_ctx.resp_enc_keys_sent;
    if (init_enc_done && resp_enc_done) {
        s_ctx.pairing_done = 1;
        if (s_pairing_cb)
            s_pairing_cb(conn, 0);
    }
}

void smp_mini_process_pdu(uint16_t conn_handle, const uint8_t *data, uint16_t len) {
    if (len < 1)
        return;
    uint8_t code = data[0];
    s_ctx.conn = conn_handle;

    switch (code) {
    case SMP_CODE_PAIRING_REQ: {
        memset(&s_ctx, 0, sizeof(s_ctx));
        s_ctx.conn = conn_handle;
        memcpy(s_ctx.pair_req, data, len < 7 ? len : 7);
        /* Detect LE Secure Connections: peer requests SC (bit 3 of auth_req) and we support it */
        uint8_t peer_auth = (len >= 4) ? data[3] : 0;
        s_ctx.lesc_active = (peer_auth & 0x08) && (s_config.auth_req & SMP_AUTH_SC);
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
        if (len < 17) {
            smp_send(conn_handle, (uint8_t[]){SMP_CODE_PAIRING_FAILED, SMP_ERR_INVALID_PARAM}, 2);
            break;
        }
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
        if (len < 17) {
            smp_send(conn_handle, (uint8_t[]){SMP_CODE_PAIRING_FAILED, SMP_ERR_INVALID_PARAM}, 2);
            if (s_pairing_cb)
                s_pairing_cb(conn_handle, SMP_ERR_INVALID_PARAM);
            break;
        }
        memcpy(s_ctx.mrand, data + 1, 16);
        uint8_t expected_confirm[16];
        compute_confirm(s_ctx.tk, s_ctx.mrand, expected_confirm);
        if (memcmp(expected_confirm, s_ctx.mconfirm, 16) != 0) {
            smp_send(conn_handle, (uint8_t[]){SMP_CODE_PAIRING_FAILED, SMP_ERR_CONFIRM_FAILED}, 2);
            if (s_pairing_cb)
                s_pairing_cb(conn_handle, SMP_ERR_CONFIRM_FAILED);
            break;
        }
        uint8_t rsp[17];
        rsp[0] = SMP_CODE_RANDOM;
        memcpy(rsp + 1, s_ctx.srand, 16);
        smp_send(conn_handle, rsp, 17);
        compute_stk(s_ctx.tk, s_ctx.srand, s_ctx.mrand, s_ctx.stk);

        /* Legacy bonding key distribution (responder side): after the STK is
         * derived, distribute a fresh random LTK + EDIV/RAND pair so the
         * initiator can re-encrypt on future connections. (P2 fix: the
         * previous code sent the zeroed s_ctx.ltk in ENCRYPT_INFO.) */
        if (s_config.resp_key_dist & SMP_KEY_DIST_ENC_KEY) {
            hci_le_rand(s_ctx.ltk);
            hci_le_rand(s_ctx.ltk + 8);
            hci_le_rand(s_ctx.rand);
            s_ctx.ediv = (uint16_t)(s_ctx.rand[0] | (s_ctx.rand[1] << 8));
            s_ctx.resp_enc_keys_sent = 1;

            uint8_t ei[17];
            ei[0] = SMP_CODE_ENCRYPT_INFO;
            memcpy(ei + 1, s_ctx.ltk, 16);
            smp_send(conn_handle, ei, 17);

            uint8_t mid[11];
            mid[0] = SMP_CODE_MASTER_ID;
            mid[1] = s_ctx.ediv & 0xFF;
            mid[2] = (s_ctx.ediv >> 8) & 0xFF;
            memcpy(mid + 3, s_ctx.rand, 8);
            smp_send(conn_handle, mid, 11);
        }
        smp_check_pairing_done(conn_handle);
        break;
    }
    case SMP_CODE_ENCRYPT_INFO: {
        if (len >= 17) {
            memcpy(s_ctx.peer_ltk, data + 1, 16);
            s_ctx.peer_enc_info_received = 1;
        }
        break;
    }
    case SMP_CODE_MASTER_ID: {
        if (len >= 11) {
            s_ctx.peer_ediv = data[1] | (data[2] << 8);
            memcpy(s_ctx.peer_rand, data + 3, 8);
            s_ctx.peer_master_id_received = 1;
        }
        smp_check_pairing_done(conn_handle);
        break;
    }
    case SMP_CODE_IDENTITY_INFO: {
        if (len >= 17)
            memcpy(s_ctx.peer_irk, data + 1, 16);
        break;
    }
    case SMP_CODE_IDENTITY_ADDR:
    case SMP_CODE_SIGN_INFO:
        break;
    case SMP_CODE_PUBLIC_KEY: {
        if (len < 65) {
            smp_send(conn_handle, (uint8_t[]){SMP_CODE_PAIRING_FAILED, SMP_ERR_INVALID_PARAM}, 2);
            break;
        }
        memcpy(s_ctx.peer_pub_key, data + 1, 64);
        if (s_ctx.lesc_active && !s_ctx.lesc_pub_key_sent) {
            /* Read local P-256 public key from controller (0x2025, sync) */
            hci_cmd_complete_t rsp;
            int r = hci_send_cmd_sync(0x2025, NULL, 0, &rsp, 5000);
            if (r == 0 && rsp.param_len >= 65 && rsp.status == 0) {
                memcpy(s_ctx.local_pub_key, rsp.params + 1, 64);
                s_ctx.lesc_pub_key_sent = true;
                /* Send our public key to peer */
                uint8_t pk_pdu[65];
                pk_pdu[0] = SMP_CODE_PUBLIC_KEY;
                memcpy(pk_pdu + 1, s_ctx.local_pub_key, 64);
                smp_send(conn_handle, pk_pdu, 65);
                /* Generate DHKey asynchronously (0x2026, non-blocking) */
                s_ctx.lesc_dhkey_pending = true;
                hci_send_cmd(0x2026, s_ctx.peer_pub_key, 32);
            } else {
                smp_send(conn_handle, (uint8_t[]){SMP_CODE_PAIRING_FAILED, SMP_ERR_DHKEY_FAILED},
                         2);
            }
        } else {
            smp_send(conn_handle,
                     (uint8_t[]){SMP_CODE_PAIRING_FAILED, SMP_ERR_PAIRING_NOT_SUPPORTED}, 2);
        }
        break;
    }
    case SMP_CODE_DHKEY_CHECK: {
        if (!s_ctx.lesc_active || len < 17) {
            smp_send(conn_handle, (uint8_t[]){SMP_CODE_PAIRING_FAILED, SMP_ERR_INVALID_PARAM}, 2);
            break;
        }
        memcpy(s_ctx.confirm_peer, data + 1, 16);
        /* Verify peer DHKey check using f6 */
        uint8_t i1[7], i2[7];
        i1[0] = s_config.io_caps;
        i1[1] = 0;
        i1[2] = 0;
        i1[3] = 0;
        i1[4] = 0;
        i1[5] = 0;
        i1[6] = 0;
        i2[0] = s_config.io_caps;
        i2[1] = 0;
        i2[2] = 0;
        i2[3] = 0;
        i2[4] = 0;
        i2[5] = 0;
        i2[6] = 0;
        uint8_t a1[6] = {0}, a2[6] = {0};
        uint8_t expected_dhkey_check[16];
        smp_f6(s_ctx.mac_key, s_ctx.n_local, s_ctx.n_peer, a1, a2, i1, i2, expected_dhkey_check);
        if (memcmp(expected_dhkey_check, s_ctx.confirm_peer, 16) != 0) {
            smp_send(conn_handle, (uint8_t[]){SMP_CODE_PAIRING_FAILED, SMP_ERR_DHKEY_FAILED}, 2);
            break;
        }
        /* Peer's DHKey check matches — deliver LTK, send our DHKey check */
        memcpy(s_ctx.ltk, s_ctx.ltk_lesc, 16);
        uint8_t rsp_dh[17];
        rsp_dh[0] = SMP_CODE_DHKEY_CHECK;
        /* Our DHKey check (for responder, use reversed nonces) */
        smp_f6(s_ctx.mac_key, s_ctx.n_peer, s_ctx.n_local, a2, a1, i2, i1, rsp_dh + 1);
        smp_send(conn_handle, rsp_dh, 17);
        break;
    }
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
        /* Report the failure to the app; status = the peer's failure reason. */
        if (s_pairing_cb)
            s_pairing_cb(conn_handle, len >= 2 ? data[1] : SMP_ERR_UNSPECIFIED);
        break;
    default:
        break;
    }
}

/* =====================================================================
 * LE Secure Connections event hook — called from miniBLE.c HCI_EVT_LE_META
 * Consumes subevent 0x0E (LE Generate DHKey Complete).
 * ===================================================================== */
void smp_mini_handle_le_meta(uint8_t subevt, const uint8_t *data, uint16_t len) {
    /* LE Generate DHKey Complete: subevent 0x0E, params: status(1) + DHKey(32) */
    if (subevt == 0x0E && s_ctx.lesc_active && s_ctx.lesc_dhkey_pending) {
        s_ctx.lesc_dhkey_pending = false;
        if (len >= 33 && data[0] == 0) {
            memcpy(s_ctx.dhkey, data + 1, 32);
            /* Derive keys from DHKey using f5 */
            smp_f5(s_ctx.dhkey, s_ctx.n_local, s_ctx.n_peer, (uint8_t[6]){0}, (uint8_t[6]){0},
                   s_ctx.mac_key, s_ctx.ltk_lesc);
        }
    }
}

void smp_mini_get_ltk(uint16_t conn_handle, uint8_t out_ltk[16]) {
    if (s_ctx.conn == conn_handle)
        memcpy(out_ltk, s_ctx.ltk, 16);
}

bool smp_mini_get_keys(uint16_t conn_handle, uint8_t ltk[16], uint8_t irk[16],
                       uint8_t key_mask[1]) {
    if (s_ctx.conn != conn_handle)
        return false;
    static const uint8_t zero[16] = {0};
    uint8_t mask = 0;
    if (memcmp(s_ctx.ltk, zero, 16) != 0) {
        if (ltk)
            memcpy(ltk, s_ctx.ltk, 16);
        mask |= SMP_KEY_DIST_ENC_KEY;
    }
    if (memcmp(s_ctx.irk, zero, 16) != 0) {
        if (irk)
            memcpy(irk, s_ctx.irk, 16);
        mask |= SMP_KEY_DIST_ID_KEY;
    }
    if (key_mask)
        key_mask[0] = mask;
    return mask != 0;
}
