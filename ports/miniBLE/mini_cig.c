/* SPDX-License-Identifier: BSD-3-Clause */
/* CIG lifecycle management for miniBLE LE Audio unicast. */
#include "mini_cig.h"
#include "hci_mini.h"

#include <string.h>

static mini_cig_t s_cigs[MINI_CIG_MAX];

void mini_cig_init(void) {
    memset(s_cigs, 0, sizeof(s_cigs));
}

mini_cis_t *mini_cig_add_cis(uint8_t cig_id, uint8_t ase_id, uint16_t acl_handle) {
    for (int c = 0; c < MINI_CIG_MAX; c++) {
        mini_cig_t *cig = &s_cigs[c];
        if (cig->cig_id == cig_id || cig->state == MINI_CIG_STATE_IDLE) {
            if (cig->state == MINI_CIG_STATE_IDLE) {
                cig->cig_id = cig_id;
                cig->state = MINI_CIG_STATE_CONFIGURING;
            }
            for (int i = 0; i < MINI_CIS_PER_CIG; i++) {
                if (cig->cis[i].state == MINI_CIS_STATE_IDLE) {
                    cig->cis[i].cig_id = cig_id;
                    cig->cis[i].ase_id = ase_id;
                    cig->cis[i].acl_handle = acl_handle;
                    cig->cis[i].cis_handle = 0;
                    cig->cis[i].state = MINI_CIS_STATE_CONFIGURING;
                    cig->num_cis++;
                    return &cig->cis[i];
                }
            }
        }
    }
    return NULL;
}

void mini_cig_remove_cis(uint16_t cis_handle) {
    for (int c = 0; c < MINI_CIG_MAX; c++) {
        mini_cig_t *cig = &s_cigs[c];
        for (int i = 0; i < MINI_CIS_PER_CIG; i++) {
            if (cig->cis[i].cis_handle == cis_handle && cig->cis[i].state != MINI_CIS_STATE_IDLE) {
                cig->cis[i].state = MINI_CIS_STATE_IDLE;
                cig->cis[i].cis_handle = 0;
                cig->num_cis--;
                /* If last CIS in this CIG, remove the CIG itself */
                if (cig->num_cis == 0) {
                    hci_le_remove_cig(cig->cig_id);
                    cig->state = MINI_CIG_STATE_IDLE;
                }
                return;
            }
        }
    }
}

mini_cis_t *mini_cig_lookup_by_cis(uint16_t cis_handle) {
    for (int c = 0; c < MINI_CIG_MAX; c++) {
        for (int i = 0; i < MINI_CIS_PER_CIG; i++) {
            if (s_cigs[c].cis[i].cis_handle == cis_handle &&
                s_cigs[c].cis[i].state != MINI_CIS_STATE_IDLE)
                return &s_cigs[c].cis[i];
        }
    }
    return NULL;
}

mini_cis_t *mini_cig_lookup_by_ase(uint8_t ase_id) {
    for (int c = 0; c < MINI_CIG_MAX; c++) {
        for (int i = 0; i < MINI_CIS_PER_CIG; i++) {
            if (s_cigs[c].cis[i].ase_id == ase_id && s_cigs[c].cis[i].state != MINI_CIS_STATE_IDLE)
                return &s_cigs[c].cis[i];
        }
    }
    return NULL;
}

mini_cig_t *mini_cig_lookup_by_id(uint8_t cig_id) {
    for (int c = 0; c < MINI_CIG_MAX; c++) {
        if (s_cigs[c].cig_id == cig_id && s_cigs[c].state != MINI_CIG_STATE_IDLE)
            return &s_cigs[c];
    }
    return NULL;
}

bool mini_cig_teardown_ordered(void) {
    for (int c = 0; c < MINI_CIG_MAX; c++) {
        mini_cig_t *cig = &s_cigs[c];
        if (cig->state == MINI_CIG_STATE_IDLE)
            continue;
        cig->state = MINI_CIG_STATE_TEARDOWN;
        for (int i = 0; i < MINI_CIS_PER_CIG; i++) {
            mini_cis_t *cis = &cig->cis[i];
            if (cis->state == MINI_CIS_STATE_IDLE)
                continue;
            /* Remove ISO data path (0x2053) if CIS was established */
            if (cis->state == MINI_CIS_STATE_ESTABLISHED && cis->cis_handle) {
                hci_le_remove_iso_data_path(cis->cis_handle, 0x00); /* input */
                hci_le_remove_iso_data_path(cis->cis_handle, 0x01); /* output */
                hci_disconnect(cis->cis_handle, 0x13);              /* remote user terminated */
            }
            cis->state = MINI_CIS_STATE_DISCONNECTING;
        }
        return true;
    }
    return false;
}
