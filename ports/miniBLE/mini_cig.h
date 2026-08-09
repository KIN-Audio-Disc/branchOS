/* SPDX-License-Identifier: BSD-3-Clause */
/* CIG lifecycle management for miniBLE LE Audio unicast.
 * Static no-malloc table tracking CIGs, CIS handles, and teardown. */
#ifndef MINI_CIG_H
#define MINI_CIG_H

#include <stdint.h>
#include <stdbool.h>

#define MINI_CIG_MAX      1   /* one active CIG is enough for KIN sink */
#define MINI_CIS_PER_CIG  2   /* headroom; sink realistically needs 1 */

typedef enum {
    MINI_CIS_STATE_IDLE = 0,
    MINI_CIS_STATE_CONFIGURING,
    MINI_CIS_STATE_ESTABLISHED,
    MINI_CIS_STATE_DISCONNECTING,
} mini_cis_state_t;

typedef enum {
    MINI_CIG_STATE_IDLE = 0,
    MINI_CIG_STATE_CONFIGURING,
    MINI_CIG_STATE_ESTABLISHED,
    MINI_CIG_STATE_TEARDOWN,
} mini_cig_state_t;

typedef struct {
    uint8_t           cig_id;
    uint8_t           ase_id;
    uint16_t          acl_handle;
    uint16_t          cis_handle;  /* 0 = not connected */
    mini_cis_state_t  state;
} mini_cis_t;

typedef struct {
    uint8_t           cig_id;
    uint8_t           num_cis;
    mini_cis_t        cis[MINI_CIS_PER_CIG];
    mini_cig_state_t  state;
} mini_cig_t;

void mini_cig_init(void);

/* Add a CIS to the CIG. Returns pointer to the CIS slot, or NULL if full. */
mini_cis_t *mini_cig_add_cis(uint8_t cig_id, uint8_t ase_id, uint16_t acl_handle);

/* Remove a CIS by its handle. Calls hci_le_remove_cig if last CIS in CIG. */
void mini_cig_remove_cis(uint16_t cis_handle);

/* Look up a CIS slot by CIS handle. */
mini_cis_t *mini_cig_lookup_by_cis(uint16_t cis_handle);

/* Look up a CIS slot by ASE ID. */
mini_cis_t *mini_cig_lookup_by_ase(uint8_t ase_id);

/* Look up the CIG by CIG ID. */
mini_cig_t *mini_cig_lookup_by_id(uint8_t cig_id);

/* Ordered teardown: remove ISO paths, disconnect CIS, remove CIG.
 * Returns true if teardown was initiated. */
bool mini_cig_teardown_ordered(void);

#endif
