/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * psram_pasr.c — two-state PSRAM PASR edge machine (ENTER/EXIT only).
 *
 * Every accepted ENTER emits AP510_PWR_PSRAM_PASR_ENTER (6) and every accepted
 * EXIT emits AP510_PWR_PSRAM_PASR_EXIT (7), each with the DWT-cycle cost of the
 * edge and the PASR value as the count. Those are bracket edges, not an energy
 * state: the interval between them remains UNKNOWN until a real linked image
 * + PPK2 capture proves it (docs/POWER_PIPELINE.md §2, §3).
 */
#include "psram_pasr.h"

#include <stddef.h>
#include <stdint.h>

#include "power_probe.h"

static psram_pasr_t s_global_pasr;

void psram_pasr_init(psram_pasr_t *drv) {
    if (drv == NULL) {
        return;
    }
    drv->write_mr4 = NULL;
    drv->ctx = NULL;
    drv->full_array_mr4 = 0U;
    drv->pasr_mr4 = 0U;
    drv->pasr_value = 0U;
    drv->state = AP510_PSRAM_PASR_ACTIVE;
    drv->bound = false;
    drv->configured = false;
    drv->enter_edges = 0U;
    drv->exit_edges = 0U;
    drv->refused = 0U;
}

void psram_pasr_bind(psram_pasr_t *drv, psram_pasr_write_mr4_fn write_mr4, void *ctx) {
    if (drv == NULL) {
        return;
    }
    /* Rebinding while PASR is entered would orphan the device in low-refresh
     * mode: refuse the bind by leaving the old one in place. */
    if (drv->state != AP510_PSRAM_PASR_ACTIVE) {
        drv->refused++;
        return;
    }
    drv->write_mr4 = write_mr4;
    drv->ctx = ctx;
    drv->bound = (write_mr4 != NULL);
    if (!drv->bound) {
        drv->configured = false;
    }
}

psram_pasr_status_t psram_pasr_configure(psram_pasr_t *drv, uint8_t full_array_mr4,
                                         uint8_t pasr_value) {
    if (drv == NULL) {
        return PSRAM_PASR_ERR_UNBOUND;
    }
    if (!drv->bound) {
        drv->refused++;
        return PSRAM_PASR_ERR_UNBOUND;
    }
    if (drv->state != AP510_PSRAM_PASR_ACTIVE || pasr_value < PSRAM_PASR_VALUE_MIN ||
        pasr_value > PSRAM_PASR_VALUE_MAX) {
        drv->refused++;
        return PSRAM_PASR_ERR_STATE;
    }
    drv->full_array_mr4 = (uint8_t)(full_array_mr4 & PSRAM_PASR_MR4_KEEP);
    drv->pasr_value = pasr_value;
    drv->pasr_mr4 = (uint8_t)(drv->full_array_mr4 | (pasr_value & PSRAM_PASR_MR4_MASK));
    drv->configured = true;
    return PSRAM_PASR_OK;
}

psram_pasr_status_t psram_pasr_enter(psram_pasr_t *drv) {
    uint32_t start;

    if (drv == NULL || !drv->bound) {
        if (drv != NULL) {
            drv->refused++;
        }
        return PSRAM_PASR_ERR_UNBOUND;
    }
    if (!drv->configured) {
        drv->refused++;
        return PSRAM_PASR_ERR_UNCONFIGURED;
    }
    if (drv->state != AP510_PSRAM_PASR_ACTIVE) {
        drv->refused++;
        return PSRAM_PASR_ERR_STATE;
    }
    start = POWER_PROBE_NOW();
    if (!drv->write_mr4(drv->pasr_mr4, drv->ctx)) {
        drv->refused++;
        return PSRAM_PASR_ERR_BACKEND;
    }
    drv->state = AP510_PSRAM_PASR_ENTERED;
    drv->enter_edges++;
    POWER_PROBE_MARK(AP510_PWR_PSRAM_PASR_ENTER, POWER_PROBE_DELTA(start), drv->pasr_value,
                     AP510_POWER_UNIT_NONE);
    return PSRAM_PASR_OK;
}

psram_pasr_status_t psram_pasr_exit(psram_pasr_t *drv) {
    uint32_t start;

    if (drv == NULL || !drv->bound) {
        if (drv != NULL) {
            drv->refused++;
        }
        return PSRAM_PASR_ERR_UNBOUND;
    }
    if (!drv->configured) {
        drv->refused++;
        return PSRAM_PASR_ERR_UNCONFIGURED;
    }
    if (drv->state != AP510_PSRAM_PASR_ENTERED) {
        drv->refused++;
        return PSRAM_PASR_ERR_STATE;
    }
    start = POWER_PROBE_NOW();
    if (!drv->write_mr4(drv->full_array_mr4, drv->ctx)) {
        drv->refused++;
        return PSRAM_PASR_ERR_BACKEND;
    }
    drv->state = AP510_PSRAM_PASR_ACTIVE;
    drv->exit_edges++;
    POWER_PROBE_MARK(AP510_PWR_PSRAM_PASR_EXIT, POWER_PROBE_DELTA(start), drv->pasr_value,
                     AP510_POWER_UNIT_NONE);
    return PSRAM_PASR_OK;
}

ap510_psram_pasr_state_t psram_pasr_state(const psram_pasr_t *drv) {
    return (drv == NULL) ? AP510_PSRAM_PASR_ACTIVE : drv->state;
}

uint32_t psram_pasr_enter_edges(const psram_pasr_t *drv) {
    return (drv == NULL) ? 0U : drv->enter_edges;
}

uint32_t psram_pasr_exit_edges(const psram_pasr_t *drv) {
    return (drv == NULL) ? 0U : drv->exit_edges;
}

uint32_t psram_pasr_refusals(const psram_pasr_t *drv) {
    return (drv == NULL) ? 0U : drv->refused;
}

const char *psram_pasr_status_name(psram_pasr_status_t status) {
    switch (status) {
    case PSRAM_PASR_OK:
        return "OK";
    case PSRAM_PASR_ERR_UNBOUND:
        return "UNBOUND";
    case PSRAM_PASR_ERR_UNCONFIGURED:
        return "UNCONFIGURED";
    case PSRAM_PASR_ERR_STATE:
        return "STATE";
    case PSRAM_PASR_ERR_BACKEND:
        return "BACKEND";
    default:
        return "UNKNOWN";
    }
}

void psram_pasr_global_init(void) {
    psram_pasr_init(&s_global_pasr);
}

psram_pasr_t *psram_pasr_global(void) {
    return &s_global_pasr;
}

psram_pasr_status_t psram_pasr_global_enter(void) {
    return psram_pasr_enter(&s_global_pasr);
}

psram_pasr_status_t psram_pasr_global_exit(void) {
    return psram_pasr_exit(&s_global_pasr);
}
