/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * test_psram_pasr.c — the two-state PSRAM PASR edge machine in isolation.
 *
 * Compiles src/psram_pasr.c with src/power_probe.h's FIRMWARE implementation
 * against host shims for as_timing.h and segger_rtt.h (put FIRST on the
 * include path). The shims capture the exact PWRM lines that a real image
 * would write to RTT channel 0. This proves the edge machine and marker wire
 * format only: NO MSPI MR4 transaction is bound on a board, NO PASR retention
 * window is measured, and NO hardware claim is made.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "as_timing.h"
#include "power_probe.h"
#include "psram_pasr.h"
#include "segger_rtt.h"

uint32_t g_power_probe_fake_cycles;
uint32_t g_power_probe_fake_wfi;
SEGGER_RTT_CB s_rtt_cb;

#define CAPTURE_BYTES 2048U
static char s_capture[CAPTURE_BYTES];
static uint32_t s_capture_len;

static void capture_reset(void) {
    memset(s_capture, 0, sizeof(s_capture));
    s_capture_len = 0U;
    s_rtt_cb.aUp[0].WrOff = 0U;
    g_power_probe_fake_cycles = 0U;
    g_power_probe_fake_wfi = 0U;
}

uint32_t SEGGER_RTT_Write(uint32_t channel, const void *pData, uint32_t len) {
    const uint8_t *bytes = pData;
    uint32_t i;

    if (channel != 0U || pData == NULL) {
        return 0U;
    }
    for (i = 0U; i < len && s_capture_len + 1U < CAPTURE_BYTES; ++i) {
        s_capture[s_capture_len++] = (char)bytes[i];
    }
    s_capture[s_capture_len] = '\0';
    s_rtt_cb.aUp[0].WrOff = s_capture_len;
    return s_capture_len;
}

/* Parse the Nth PWRM line from the captured RTT bytes. Returns false when
 * fewer than `index + 1` complete lines exist. */
static bool capture_line(size_t index, uint32_t *seq, uint32_t *us, uint32_t *state,
                         uint32_t *dwt_delta, uint32_t *count, char *unit, size_t unit_cap) {
    char *cursor = s_capture;
    size_t line = 0U;
    unsigned parsed = 0U;

    while (line < index) {
        char *eol = strstr(cursor, "\r\n");

        if (eol == NULL) {
            return false;
        }
        cursor = eol + 2U;
        ++line;
    }
    if (strncmp(cursor, "PWRM ", 5U) != 0) {
        return false;
    }
    parsed =
        (unsigned)sscanf(cursor + 5U, "%u %u %u %u %u %7s", seq, us, state, dwt_delta, count, unit);
    return parsed == 6U && unit_cap >= 8U;
}

static size_t capture_marker_count(void) {
    const char *cursor = s_capture;
    size_t count = 0U;

    while ((cursor = strstr(cursor, "PWRM ")) != NULL) {
        ++count;
        cursor += 5U;
    }
    return count;
}

/* The fake MR4 backend records every write and can be told to refuse. */
typedef struct {
    uint8_t writes[8];
    size_t count;
    bool refuse;
} fake_mspi_t;

static bool fake_write_mr4(uint8_t mr4, void *ctx) {
    fake_mspi_t *mspi = ctx;

    if (mspi->refuse) {
        return false;
    }
    if (mspi->count < sizeof(mspi->writes)) {
        mspi->writes[mspi->count] = mr4;
    }
    mspi->count++;
    return true;
}

int main(void) {
    psram_pasr_t drv;
    fake_mspi_t mspi;
    uint32_t seq = 0U;
    uint32_t us = 0U;
    uint32_t state = 0U;
    uint32_t delta = 0U;
    uint32_t count = 0U;
    char unit[8];

    capture_reset();
    memset(&mspi, 0, sizeof(mspi));
    psram_pasr_init(&drv);

    /* No MSPI backend bound: ENTER and EXIT both refuse by name, no marker. */
    assert(psram_pasr_state(&drv) == AP510_PSRAM_PASR_ACTIVE);
    assert(psram_pasr_enter(&drv) == PSRAM_PASR_ERR_UNBOUND);
    assert(psram_pasr_exit(&drv) == PSRAM_PASR_ERR_UNBOUND);
    assert(psram_pasr_enter_edges(&drv) == 0U && psram_pasr_exit_edges(&drv) == 0U);
    assert(psram_pasr_refusals(&drv) == 2U);
    assert(strcmp(psram_pasr_status_name(PSRAM_PASR_ERR_UNBOUND), "UNBOUND") == 0);
    assert(strcmp(psram_pasr_status_name(PSRAM_PASR_ERR_UNCONFIGURED), "UNCONFIGURED") == 0);
    assert(strcmp(psram_pasr_status_name(PSRAM_PASR_ERR_STATE), "STATE") == 0);
    assert(strcmp(psram_pasr_status_name(PSRAM_PASR_ERR_BACKEND), "BACKEND") == 0);
    assert(capture_marker_count() == 0U);

    psram_pasr_bind(&drv, fake_write_mr4, &mspi);
    /* Bound but not configured: still refuses without a marker. */
    assert(psram_pasr_enter(&drv) == PSRAM_PASR_ERR_UNCONFIGURED);
    assert(psram_pasr_exit(&drv) == PSRAM_PASR_ERR_UNCONFIGURED);
    assert(capture_marker_count() == 0U);
    assert(mspi.count == 0U);

    /* PASR value 0 (full array) and 8 (out of MR4[0..2]) are refused. */
    assert(psram_pasr_configure(&drv, 0xA8U, 0U) == PSRAM_PASR_ERR_STATE);
    assert(psram_pasr_configure(&drv, 0xA8U, 8U) == PSRAM_PASR_ERR_STATE);
    assert(!drv.configured);
    assert(psram_pasr_configure(&drv, 0xA8U, 3U) == PSRAM_PASR_OK);
    assert(drv.pasr_mr4 == 0xABU && drv.full_array_mr4 == 0xA8U);

    /* ENTER edge: one MR4 write (0xAB) and one PWRM state-6 marker.
     * power_probe_sequence() is the RTT byte offset (WrOff) BEFORE the marker,
     * not a marker ordinal (src/power_probe.c:94-96). */
    g_power_probe_fake_cycles = 1000U;
    const uint32_t seq0 = (uint32_t)s_capture_len;
    assert(psram_pasr_enter(&drv) == PSRAM_PASR_OK);
    assert(psram_pasr_state(&drv) == AP510_PSRAM_PASR_ENTERED);
    assert(psram_pasr_enter_edges(&drv) == 1U && psram_pasr_exit_edges(&drv) == 0U);
    assert(mspi.count == 1U && mspi.writes[0] == 0xABU);
    assert(capture_marker_count() == 1U);
    assert(capture_line(0U, &seq, &us, &state, &delta, &count, unit, sizeof(unit)));
    assert(seq == seq0 && us == 1000U && state == AP510_PWR_PSRAM_PASR_ENTER);
    assert(delta == 0U && count == 3U && strcmp(unit, AP510_POWER_UNIT_NONE) == 0);

    /* While ENTERED: duplicate ENTER, retarget configure and rebind all
     * refuse without another MR4 write or marker. */
    assert(psram_pasr_enter(&drv) == PSRAM_PASR_ERR_STATE);
    assert(psram_pasr_configure(&drv, 0xA8U, 5U) == PSRAM_PASR_ERR_STATE);
    psram_pasr_bind(&drv, NULL, NULL);
    assert(drv.bound && drv.write_mr4 == fake_write_mr4);
    assert(mspi.count == 1U && capture_marker_count() == 1U);

    /* Backend refusal on EXIT leaves state unchanged and emits no marker. */
    mspi.refuse = true;
    assert(psram_pasr_exit(&drv) == PSRAM_PASR_ERR_BACKEND);
    assert(psram_pasr_state(&drv) == AP510_PSRAM_PASR_ENTERED);
    assert(psram_pasr_exit_edges(&drv) == 0U && capture_marker_count() == 1U);
    mspi.refuse = false;

    /* EXIT edge: full-array MR4 (0xA8) and one PWRM state-7 marker. */
    g_power_probe_fake_cycles = 2500U;
    const uint32_t seq1 = (uint32_t)s_capture_len;
    assert(psram_pasr_exit(&drv) == PSRAM_PASR_OK);
    assert(psram_pasr_state(&drv) == AP510_PSRAM_PASR_ACTIVE);
    assert(psram_pasr_enter_edges(&drv) == 1U && psram_pasr_exit_edges(&drv) == 1U);
    assert(mspi.count == 2U && mspi.writes[1] == 0xA8U);
    assert(capture_marker_count() == 2U);
    assert(capture_line(1U, &seq, &us, &state, &delta, &count, unit, sizeof(unit)));
    assert(seq == seq1 && us == 2500U && state == AP510_PWR_PSRAM_PASR_EXIT);
    assert(delta == 0U && count == 3U && strcmp(unit, AP510_POWER_UNIT_NONE) == 0);
    assert(psram_pasr_exit(&drv) == PSRAM_PASR_ERR_STATE);
    assert(capture_marker_count() == 2U);

    /* One more wrapped cycle proves the sequence and edge counters advance. */
    assert(psram_pasr_configure(&drv, 0xB0U, 7U) == PSRAM_PASR_OK);
    g_power_probe_fake_cycles = 3000U;
    const uint32_t seq2 = (uint32_t)s_capture_len;
    assert(psram_pasr_enter(&drv) == PSRAM_PASR_OK);
    g_power_probe_fake_cycles = 4000U;
    const uint32_t seq3 = (uint32_t)s_capture_len;
    assert(psram_pasr_exit(&drv) == PSRAM_PASR_OK);
    assert(mspi.writes[2] == 0xB7U && mspi.writes[3] == 0xB0U);
    assert(psram_pasr_enter_edges(&drv) == 2U && psram_pasr_exit_edges(&drv) == 2U);
    assert(capture_marker_count() == 4U);
    assert(capture_line(2U, &seq, &us, &state, &delta, &count, unit, sizeof(unit)));
    assert(seq == seq2 && us == 3000U && state == AP510_PWR_PSRAM_PASR_ENTER && count == 7U);
    assert(capture_line(3U, &seq, &us, &state, &delta, &count, unit, sizeof(unit)));
    assert(seq == seq3 && us == 4000U && state == AP510_PWR_PSRAM_PASR_EXIT && count == 7U);

    /* The guarded SLEEP_WFI hook (compiled with AP510_POWER_PROBE_WFI_SITE)
     * emits its marker AFTER the simulated wake, with the WFI dwell delta. */
    g_power_probe_fake_cycles = 5000U;
    const uint32_t seq4 = (uint32_t)s_capture_len;
    POWER_PROBE_WFI();
    assert(g_power_probe_fake_wfi == 1U);
    assert(capture_marker_count() == 5U);
    assert(capture_line(4U, &seq, &us, &state, &delta, &count, unit, sizeof(unit)));
    assert(seq == seq4 && us == 5012U && state == AP510_PWR_SLEEP_WFI);
    assert(delta == 12U && count == 1U && strcmp(unit, AP510_POWER_UNIT_EVENTS) == 0);

    /* The global instance used by system_tasks.c starts unbound: no marker. */
    capture_reset();
    psram_pasr_global_init();
    assert(psram_pasr_global() != NULL);
    assert(psram_pasr_global_enter() == PSRAM_PASR_ERR_UNBOUND);
    assert(psram_pasr_global_exit() == PSRAM_PASR_ERR_UNBOUND);
    assert(capture_marker_count() == 0U);

    printf("psram_pasr: %u enter + %u exit edges, %u refusals, "
           "WFI hook guarded, MSPI MR4 backend unbound on hardware\n",
           (unsigned)psram_pasr_enter_edges(&drv), (unsigned)psram_pasr_exit_edges(&drv),
           (unsigned)psram_pasr_refusals(&drv));
    return 0;
}
