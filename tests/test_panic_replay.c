/* SPDX-License-Identifier: BSD-3-Clause */
/* Host tests for the panic-dump boot-replay formatting
 * (docs/PANIC_DUMP_SPEC.md §4/§7): the [PANIC] banner is a single exact
 * line (CI gates assert exactly one per boot via tools/rtt_log.py
 * --fail-fast-pattern), every dump line starts "[PANIC]", a torn record is
 * skipped (parse fails, never fatal), and the formatter honours a small
 * destination buffer with snprintf semantics. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "panic_dump.h"

static void fill_record(panic_dump_record_t *rec) {
    memset(rec, 0, sizeof(*rec));
    rec->magic = PANIC_DUMP_MAGIC;
    rec->version = PANIC_DUMP_VERSION;
    rec->reason = PANIC_DUMP_REASON_HARDFAULT;
    rec->seq = 0U; /* stamped by set_seq below, mirroring the flush path */
    rec->pc = 0x0041a2f4U;
    rec->lr = 0x0041a2f5U;
    rec->xpsr = 0x01000000U;
    rec->cfsr = 0x00020000U;
    rec->hfsr = 0x40000000U;
    rec->r0_r3[0] = 1U;
    rec->r4_r11[0] = 0xDEADBEEFU;
    rec->rtt_rd_off = 0U;
    rec->rtt_wr_off = 4096U;
    rec->rtt_len = 4096U;
    rec->rtt_size = PANIC_DUMP_RING_MAX_BYTES;
    rec->uptime_ms = 123456U;
    rec->last_recovery_cause = PANIC_DUMP_REASON_RECOVERY_CONN_STALE;
    rec->health.conn_stale_resets = 3U;
}

/* Build a record on the wire exactly like the flush path does, tail
 * included, seq stamped last. */
static uint32_t build_wire(uint8_t *wire, uint32_t cap, uint8_t *tail, uint32_t tail_len) {
    panic_dump_record_t rec;
    fill_record(&rec);
    const uint32_t len = panic_dump_record_build(&rec, tail, tail_len, wire, cap);
    panic_dump_record_set_seq(wire, len, 7U);
    return len;
}

static void test_banner_exact_line(void) {
    uint8_t wire[512];
    uint8_t tail[16];
    for (uint32_t i = 0; i < sizeof(tail); ++i) {
        tail[i] = (uint8_t)(0xA0U + i);
    }
    const uint32_t len = build_wire(wire, sizeof(wire), tail, sizeof(tail));

    panic_dump_record_t rec;
    assert(panic_dump_record_parse(wire, len, &rec));

    char out[1024];
    const int n = panic_dump_format_replay(&rec, tail, sizeof(tail), out, sizeof(out));
    assert(n > 0 && (uint32_t)n < sizeof(out));

    /* The banner is the first line — byte-exact against spec §4's example.
     * "ble=CONN_STALE:3" = last cause CONN_STALE paired with the
     * conn_stale_resets counter (3). */
    const char *expect_banner =
        "[PANIC] seq=7 reason=HARDFAULT pc=0x0041a2f4 lr=0x0041a2f5 xpsr=0x01000000 "
        "cfsr=0x00020000 hfsr=0x40000000 rtt=4096/32768 uptime=123456ms ble=CONN_STALE:3";
    assert(strncmp(out, expect_banner, strlen(expect_banner)) == 0);
    assert(out[strlen(expect_banner)] == '\n');

    /* Every line starts "[PANIC]". */
    char *line = out;
    while (*line != '\0') {
        assert(strncmp(line, "[PANIC]", 7) == 0);
        char *nl = strchr(line, '\n');
        if (nl == NULL) {
            break;
        }
        line = nl + 1;
    }

    /* The dump lines include the registers + tail preview. */
    assert(strstr(out, "r0=0x00000001") != NULL);
    assert(strstr(out, "r4=0xdeadbeef") != NULL);
    assert(strstr(out, "tail[0..15]") != NULL);
    assert(strstr(out, "a0") != NULL); /* tail[0] = 0xA0 in hex */
    printf("  banner byte-exact + dump lines + [PANIC] prefix: OK\n");
}

static void test_banner_small_cap(void) {
    uint8_t wire[512];
    uint8_t tail[16];
    const uint32_t len = build_wire(wire, sizeof(wire), tail, sizeof(tail));
    panic_dump_record_t rec;
    assert(panic_dump_record_parse(wire, len, &rec));

    char small[64];
    const int n = panic_dump_format_replay(&rec, tail, sizeof(tail), small, sizeof(small));
    /* snprintf semantics: the would-be length is reported. */
    assert(n > (int)sizeof(small));
    /* What fits is still NUL-terminated and banner-prefixed. */
    assert(strncmp(small, "[PANIC]", 7) == 0);
    printf("  small-cap snprintf semantics: OK\n");
}

static void test_torn_record_skipped_not_fatal(void) {
    uint8_t wire[512];
    uint8_t tail[16];
    const uint32_t len = build_wire(wire, sizeof(wire), tail, sizeof(tail));
    /* Corrupt the tail -> CRC fails; the parser returns false with no
     * out-of-bounds state; replay simply skips (never wedges). */
    wire[PANIC_DUMP_HEADER_BYTES] ^= 0xFFU;
    panic_dump_record_t rec;
    assert(!panic_dump_record_parse(wire, len, &rec));
    printf("  torn record skipped, not fatal: OK\n");
}

static void test_reason_name_unknown_fallback(void) {
    /* A reason outside the enum still yields a printable name (no NULL
     * deref in the banner). */
    const char *n = panic_dump_reason_name(999U);
    assert(n != NULL && n[0] != '\0');
    printf("  unknown-reason fallback name: OK\n");
}

int main(void) {
    printf("\n=== Panic-dump Replay Test Suite ===\n\n");
    test_banner_exact_line();
    test_banner_small_cap();
    test_torn_record_skipped_not_fatal();
    test_reason_name_unknown_fallback();
    printf("\npanic_replay: all tests passed\n");
    return 0;
}
