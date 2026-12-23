/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * psram_pasr.h — APS25616BA-style PSRAM partial-array self-refresh (PASR)
 * driver state machine, EDGES ONLY.
 *
 * Scope (KIN-AGENTS/docs/POWER_PIPELINE.md §2): AP510_PWR_PSRAM_PASR_ENTER
 * (6) and AP510_PWR_PSRAM_PASR_EXIT (7) are transition edges, NOT energy
 * states. This driver owns exactly the two-state ACTIVE <-> ENTERED machine
 * and emits one `POWER_PROBE_MARK` on each accepted edge. It never claims the
 * retention interval between an ENTER and an EXIT as MEASURED, never borrows
 * SLEEP_WFI / DECODE_BURST / a fixture for that interval, and never writes a
 * budget field.
 *
 * MR4 PASR encoding comes from the vendored Ambiq header
 * `am_devices_mspi_psram_aps25616ba_1p2v.h`: bits [0..2] select the refreshed
 * address space (0 = full array, 1..7 = partial arrays); bits [3..7] are
 * preserved from the caller's full-array MR4 value. No MSPI transaction is
 * issued here: the board owner binds `write_mr4` (the missing MSPI PASR
 * backend is a named gap), so an unbound image refuses ENTER/EXIT with a named
 * status rather than emitting a false edge.
 *
 * No printf, no floats, no allocation, no blocking work.
 */
#ifndef AP510_PSRAM_PASR_H
#define AP510_PSRAM_PASR_H

#include <stdbool.h>
#include <stdint.h>

#define PSRAM_PASR_MR4_MASK 0x07U /* MR4[0..2]: PASR address-space select */
#define PSRAM_PASR_MR4_KEEP 0xF8U /* MR4[3..7]: RFS, WLC, reserved */
#define PSRAM_PASR_VALUE_MIN 1U   /* 0 = full array, not a PASR setting */
#define PSRAM_PASR_VALUE_MAX 7U

typedef enum { AP510_PSRAM_PASR_ACTIVE = 0, AP510_PSRAM_PASR_ENTERED = 1 } ap510_psram_pasr_state_t;

typedef enum {
    PSRAM_PASR_OK = 0,
    PSRAM_PASR_ERR_UNBOUND,      /* no MSPI MR4 backend bound */
    PSRAM_PASR_ERR_UNCONFIGURED, /* no partial-array MR4 configured */
    PSRAM_PASR_ERR_STATE,        /* duplicate ENTER or EXIT: no second edge */
    PSRAM_PASR_ERR_BACKEND       /* backend refused MR4: state unchanged */
} psram_pasr_status_t;

/* One MSPI register write: called with full_array_mr4 on EXIT and pasr_mr4 on
 * ENTER. Returns false on a transport failure; the state machine then refuses
 * the edge and emits no marker. */
typedef bool (*psram_pasr_write_mr4_fn)(uint8_t mr4, void *ctx);

typedef struct {
    psram_pasr_write_mr4_fn write_mr4;
    void *ctx;
    uint8_t full_array_mr4;
    uint8_t pasr_mr4;
    uint8_t pasr_value;
    ap510_psram_pasr_state_t state;
    bool bound;
    bool configured;
    uint32_t enter_edges;
    uint32_t exit_edges;
    uint32_t refused;
} psram_pasr_t;

void psram_pasr_init(psram_pasr_t *drv);
void psram_pasr_bind(psram_pasr_t *drv, psram_pasr_write_mr4_fn write_mr4, void *ctx);

/* Configure the MR4 bytes for a partial-array value 1..7. Refused while
 * ENTERED, so a PASR window cannot be retargeted mid-retention. */
psram_pasr_status_t psram_pasr_configure(psram_pasr_t *drv, uint8_t full_array_mr4,
                                         uint8_t pasr_value);

/* The only two edges. Exactly one marker per accepted transition; duplicate
 * ENTER/EXIT calls return PSRAM_PASR_ERR_STATE with no second marker. */
psram_pasr_status_t psram_pasr_enter(psram_pasr_t *drv);
psram_pasr_status_t psram_pasr_exit(psram_pasr_t *drv);

ap510_psram_pasr_state_t psram_pasr_state(const psram_pasr_t *drv);
uint32_t psram_pasr_enter_edges(const psram_pasr_t *drv);
uint32_t psram_pasr_exit_edges(const psram_pasr_t *drv);
uint32_t psram_pasr_refusals(const psram_pasr_t *drv);
const char *psram_pasr_status_name(psram_pasr_status_t status);

/* The one global instance for image boot/hook call sites. No board binds its
 * MSPI backend in this tree, so its enter/exit calls stay refused and emit no
 * edge until the owner wires the APS25616BA MR4 write. */
void psram_pasr_global_init(void);
psram_pasr_t *psram_pasr_global(void);
psram_pasr_status_t psram_pasr_global_enter(void);
psram_pasr_status_t psram_pasr_global_exit(void);

#endif /* AP510_PSRAM_PASR_H */
