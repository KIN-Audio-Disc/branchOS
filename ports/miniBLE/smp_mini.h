/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef SMP_MINI_H
#define SMP_MINI_H

#include <stdint.h>
#include <stdbool.h>

#define SMP_ERR_PASSKEY_ENTRY_FAILED  0x01
#define SMP_ERR_OOB_NOT_AVAIL         0x02
#define SMP_ERR_AUTH_REQ              0x03
#define SMP_ERR_CONFIRM_FAILED        0x04
#define SMP_ERR_PAIRING_NOT_SUPPORTED 0x05
#define SMP_ERR_ENC_KEY_SIZE          0x06
#define SMP_ERR_CMD_NOT_SUPPORTED     0x07
#define SMP_ERR_UNSPECIFIED           0x08
#define SMP_ERR_REPEATED_ATTEMPTS     0x09
#define SMP_ERR_INVALID_PARAM         0x0A
#define SMP_ERR_DHKEY_FAILED          0x0B
#define SMP_ERR_NUM_CMP_FAILED        0x0C
#define SMP_ERR_BR_EDR_PAIRING        0x0D
#define SMP_ERR_CROSS_TRANSPORT       0x0E

#define SMP_IO_CAP_DISPLAY_ONLY   0x00
#define SMP_IO_CAP_DISPLAY_YESNO  0x01
#define SMP_IO_CAP_KEYBOARD_ONLY  0x02
#define SMP_IO_CAP_NO_INPUT_NO_OUTPUT 0x03
#define SMP_IO_CAP_KEYBOARD_DISPLAY 0x04

#define SMP_AUTH_BOND    0x01
#define SMP_AUTH_MITM    0x04
#define SMP_AUTH_SC      0x08
#define SMP_AUTH_KEYPRESS 0x10

#define SMP_KEY_DIST_ENC_KEY  0x01
#define SMP_KEY_DIST_ID_KEY   0x02
#define SMP_KEY_DIST_SIGN     0x04
#define SMP_KEY_DIST_LINK     0x08

typedef struct {
    uint8_t  io_caps;
    uint8_t  oob_flag;
    uint8_t  auth_req;
    uint8_t  max_key_size;
    uint8_t  init_key_dist;
    uint8_t  resp_key_dist;
} smp_config_t;

void smp_mini_init(const smp_config_t *config);
void smp_mini_process_pdu(uint16_t conn_handle, const uint8_t *data, uint16_t len);
void smp_mini_set_ltk(uint16_t conn_handle, const uint8_t *ltk);
void smp_mini_set_irk(uint16_t conn_handle, const uint8_t *irk);

/* LE Secure Connections — hook for HCI LE Meta event demux.
 * Consumes subevent 0x0E (LE Generate DHKey Complete).
 * Wire into miniBLE.c hci_evt_handler's HCI_EVT_LE_META case. */
void smp_mini_handle_le_meta(uint8_t subevt, const uint8_t *data, uint16_t len);

/* Read current pairing LTK after LESC completes (for testing). */
void smp_mini_get_ltk(uint16_t conn_handle, uint8_t out_ltk[16]);

#endif
