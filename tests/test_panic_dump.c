/* SPDX-License-Identifier: BSD-3-Clause */
/* Host tests for the panic-dump pure logic (docs/PANIC_DUMP_SPEC.md §7):
 *   a) IEEE CRC-32 known vectors (the record commit checksum)
 *   b) RTT ring-tail extraction under the NO_BLOCK_TRIM discipline
 *   c) record build/parse round-trip: magic, version, field offsets, CRC
 *   d) torn/corrupt records are rejected, never fatal
 *   e) seq stamping (Q4: assigned at flush time)
 *   f) reason-code name mapping
 *
 * Compiles panic_dump.c with PANIC_DUMP_HOST_TEST (excludes the eMMC/RTT
 * target glue). Deterministic and hardware-free. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "panic_dump.h"

/* IEEE CRC-32 of "123456789" == 0xCBF43926 (the standard check value). */
static void test_crc32_known_vector(void) {
    const uint8_t data[] = "123456789";
    assert(panic_dump_crc32(data, 9) == 0xCBF43926U);
    /* Chunked update must agree with the one-shot. */
    uint32_t crc = panic_dump_crc32_update(0xFFFFFFFFU, data, 4);
    crc = panic_dump_crc32_update(crc, data + 4, 5);
    crc ^= 0xFFFFFFFFU;
    assert(crc == 0xCBF43926U);
    printf("  crc32 known vector + chained update: OK\n");
}

static void test_ring_tail_empty(void) {
    uint8_t ring[64];
    uint8_t dst[64];
    memset(ring, 0xAB, sizeof(ring));
    /* WrOff == RdOff is unambiguous under TRIM (one slot always free). */
    assert(panic_dump_extract_ring_tail(ring, sizeof(ring), 16U, 16U, dst, sizeof(dst)) == 0U);
    printf("  ring-walk empty (wr==rd): OK\n");
}

static void test_ring_tail_linear(void) {
    uint8_t ring[64];
    uint8_t dst[64];
    for (uint32_t i = 0; i < sizeof(ring); ++i) {
        ring[i] = (uint8_t)i;
    }
    const uint32_t n = panic_dump_extract_ring_tail(ring, sizeof(ring), 4U, 20U, dst, sizeof(dst));
    assert(n == 16U);
    for (uint32_t i = 0; i < n; ++i) {
        assert(dst[i] == ring[4U + i]);
    }
    printf("  ring-walk linear copy: OK\n");
}

static void test_ring_tail_wrap(void) {
    uint8_t ring[64];
    uint8_t dst[64];
    for (uint32_t i = 0; i < sizeof(ring); ++i) {
        ring[i] = (uint8_t)i;
    }
    /* Writer wrapped: unread data spans [40,64) then [0,12). */
    const uint32_t n = panic_dump_extract_ring_tail(ring, sizeof(ring), 40U, 12U, dst, sizeof(dst));
    assert(n == 36U); /* 24 + 12 */
    for (uint32_t i = 0; i < 24U; ++i) {
        assert(dst[i] == ring[40U + i]);
    }
    for (uint32_t i = 0; i < 12U; ++i) {
        assert(dst[24U + i] == ring[i]);
    }
    printf("  ring-walk wrap-around: OK\n");
}

static void test_ring_tail_cap_truncates(void) {
    uint8_t ring[64];
    uint8_t dst[16];
    memset(ring, 0x77, sizeof(ring));
    const uint32_t n = panic_dump_extract_ring_tail(ring, sizeof(ring), 0U, 40U, dst, sizeof(dst));
    assert(n == sizeof(dst));
    for (uint32_t i = 0; i < sizeof(dst); ++i) {
        assert(dst[i] == 0x77U);
    }
    printf("  ring-walk cap truncation: OK\n");
}

static void fill_record(panic_dump_record_t *rec) {
    memset(rec, 0, sizeof(*rec));
    rec->magic = PANIC_DUMP_MAGIC;
    rec->version = PANIC_DUMP_VERSION;
    rec->flags = 0U;
    rec->reason = PANIC_DUMP_REASON_HARDFAULT;
    rec->pc = 0x0041a2f4U;
    rec->lr = 0x0041a2f5U;
    rec->xpsr = 0x01000000U;
    rec->cfsr = 0x00020000U;
    rec->hfsr = 0x40000000U;
    rec->psp = 0x2000f000U;
    rec->msp = 0x20080000U;
    rec->r0_r3[0] = 1U;
    rec->r0_r3[1] = 2U;
    rec->r0_r3[2] = 3U;
    rec->r0_r3[3] = 4U;
    rec->r4_r11[0] = 0xDEADBEEFU;
    rec->rtt_rd_off = 0U;
    rec->rtt_wr_off = 16U;
    rec->rtt_len = 16U;
    rec->rtt_size = PANIC_DUMP_RING_MAX_BYTES;
    rec->uptime_ms = 123456U;
    rec->last_recovery_cause = PANIC_DUMP_REASON_RECOVERY_CONN_STALE;
    rec->health.conn_stale_resets = 3U;
    (void)snprintf(rec->assert_site, sizeof(rec->assert_site), "src/main.c:42");
}

static void test_record_build_parse_roundtrip(void) {
    uint8_t wire[512];
    uint8_t tail[16];
    for (uint32_t i = 0; i < sizeof(tail); ++i) {
        tail[i] = (uint8_t)(0xA0U + i);
    }
    panic_dump_record_t rec;
    fill_record(&rec);

    const uint32_t len = panic_dump_record_build(&rec, tail, sizeof(tail), wire, sizeof(wire));
    /* Header 0x100 + tail 16. */
    assert(len == PANIC_DUMP_HEADER_BYTES + sizeof(tail));
    assert(wire[0] == 'K' && wire[1] == 'P' && wire[2] == 'A' && wire[3] == 'N');
    assert(rec.version == (uint32_t)wire[4]); /* version at 0x004 */
    /* CRC is stored last (commit discipline) and is non-zero. */
    uint32_t crc;
    memcpy(&crc, wire + 0x014, 4);
    assert(crc != 0U);
    /* Tail lands at 0x100. */
    assert(wire[PANIC_DUMP_HEADER_BYTES] == 0xA0U);

    panic_dump_record_t out;
    memset(&out, 0, sizeof(out));
    assert(panic_dump_record_parse(wire, len, &out));
    assert(out.magic == PANIC_DUMP_MAGIC);
    assert(out.version == PANIC_DUMP_VERSION);
    assert(out.reason == PANIC_DUMP_REASON_HARDFAULT);
    assert(out.pc == 0x0041a2f4U);
    assert(out.cfsr == 0x00020000U);
    assert(out.rtt_len == 16U);
    assert(out.uptime_ms == 123456U);
    assert(out.last_recovery_cause == PANIC_DUMP_REASON_RECOVERY_CONN_STALE);
    assert(strcmp(out.assert_site, "src/main.c:42") == 0);
    printf("  record build/parse round-trip: OK\n");
}

static void test_record_torn_inputs_rejected(void) {
    uint8_t wire[512];
    uint8_t tail[8];
    panic_dump_record_t rec;
    fill_record(&rec);
    const uint32_t len = panic_dump_record_build(&rec, tail, sizeof(tail), wire, sizeof(wire));

    /* Flip one byte of the tail: CRC fails, parse rejects, never fatal. */
    wire[PANIC_DUMP_HEADER_BYTES] ^= 0xFFU;
    panic_dump_record_t out;
    assert(!panic_dump_record_parse(wire, len, &out));

    /* Flip a header byte (reason): CRC fails. */
    wire[PANIC_DUMP_HEADER_BYTES] ^= 0xFFU; /* restore */
    panic_dump_record_build(&rec, tail, sizeof(tail), wire, sizeof(wire));
    wire[0x00C] ^= 0x01U;
    assert(!panic_dump_record_parse(wire, len, &out));

    /* Bad magic: rejected before CRC. */
    panic_dump_record_build(&rec, tail, sizeof(tail), wire, sizeof(wire));
    wire[0] = 'X';
    assert(!panic_dump_record_parse(wire, len, &out));

    /* Truncated length (guaranteed under-read): rejected. */
    panic_dump_record_build(&rec, tail, sizeof(tail), wire, sizeof(wire));
    assert(!panic_dump_record_parse(wire, 8U, &out));
    printf("  torn/corrupt/trucated records rejected, not fatal: OK\n");
}

static void test_record_seq_stamp(void) {
    uint8_t wire[512];
    uint8_t tail[4];
    panic_dump_record_t rec;
    fill_record(&rec);
    const uint32_t len = panic_dump_record_build(&rec, tail, sizeof(tail), wire, sizeof(wire));

    /* Q4: the seq is stamped at flush time, after build. */
    const uint32_t len2 = panic_dump_record_set_seq(wire, len, 7U);
    assert(len2 == len);
    panic_dump_record_t out;
    assert(panic_dump_record_parse(wire, len, &out));
    assert(out.seq == 7U);
    assert(out.pc == 0x0041a2f4U); /* untouched by the stamp */
    /* A second stamp supersedes with a valid CRC each time. */
    panic_dump_record_set_seq(wire, len, 8U);
    assert(panic_dump_record_parse(wire, len, &out));
    assert(out.seq == 8U);
    printf("  seq stamping at flush time (Q4): OK\n");
}

static void test_reason_names(void) {
    assert(strcmp(panic_dump_reason_name(PANIC_DUMP_REASON_HARDFAULT), "HARDFAULT") == 0);
    assert(strcmp(panic_dump_reason_name(PANIC_DUMP_REASON_BUSFAULT), "BUSFAULT") == 0);
    assert(strcmp(panic_dump_reason_name(PANIC_DUMP_REASON_USAGEFAULT), "USAGEFAULT") == 0);
    assert(strcmp(panic_dump_reason_name(PANIC_DUMP_REASON_MEMMANAGE), "MEMMANAGE") == 0);
    assert(strcmp(panic_dump_reason_name(PANIC_DUMP_REASON_NMI), "NMI") == 0);
    assert(strcmp(panic_dump_reason_name(PANIC_DUMP_REASON_ASSERT), "ASSERT") == 0);
    /* Reason names are the FULL spec names (RECOVERY_*); the short names
     * ("CONN_STALE" etc.) appear only in the banner's ble= suffix. */
    assert(strcmp(panic_dump_reason_name(PANIC_DUMP_REASON_RECOVERY_CONN_STALE),
                  "RECOVERY_CONN_STALE") == 0);
    assert(strcmp(panic_dump_reason_name(PANIC_DUMP_REASON_RECOVERY_CONN_DROP),
                  "RECOVERY_CONN_DROP") == 0);
    assert(strcmp(panic_dump_reason_name(PANIC_DUMP_REASON_RECOVERY_ADV_VERIFY),
                  "RECOVERY_ADV_VERIFY") == 0);
    printf("  reason-code names: OK\n");
}

int main(void) {
    printf("\n=== Panic-dump (pure logic) Test Suite ===\n\n");
    test_crc32_known_vector();
    test_ring_tail_empty();
    test_ring_tail_linear();
    test_ring_tail_wrap();
    test_ring_tail_cap_truncates();
    test_record_build_parse_roundtrip();
    test_record_torn_inputs_rejected();
    test_record_seq_stamp();
    test_reason_names();
    printf("\npanic_dump: all tests passed\n");
    return 0;
}
