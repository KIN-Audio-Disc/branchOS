/* SPDX-License-Identifier: BSD-3-Clause */
/* Host tests for the RTT up-ring unblock fix (src/segger_rtt.c):
 *   a) NO_BLOCK_TRIM overwrite-oldest semantics: a write that does not fit
 *      overwrites the OLDEST unread data, WrOff ALWAYS advances (fresh logs
 *      win), and RdOff is advanced to keep the one-slot ring discipline.
 *   b) wrap-around correctness of the trim path across the buffer boundary
 *   c) a block as large as (or larger than) the ring keeps only its newest
 *      SizeOfBuffer-1 bytes
 *   d) the tool-side unblock mechanism: after draining the ring the way
 *      rtt_log does (rtt_read + aUp[0].RdOff = WrOff sync), a previously
 *      wedged SKIP-mode ring resumes writing — the exact live-failure
 *      sequence that lost every [ATT]/[BLE-HEALTH]/RECOVERY log.
 *   e) the control-block layout the J-Link and tools/devtools.py read:
 *      field order, u32 WrOff/RdOff/Flags, 4-byte spacing, and the
 *      documented absolute firmware (AAPCS32) offsets.
 *
 * Deterministic and hardware-free: the control block is exposed by
 * segger_rtt.h so the test can arrange ring states directly. The probe-facing
 * Python sync (devtools.rtt_unblock_up0) is covered by tests/test_dev_tools.py
 * with a fake J-Link; here we pin the ring-level consequence it relies on. */
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "segger_rtt.h"

/* ── Host-side ring helpers (same as test_rtt_ring.c) ───────────────────── */

static uint32_t up_used(void) {
    const SEGGER_RTT_BUFFER_UP *up = &s_rtt_cb.aUp[0];
    const uint32_t size = up->SizeOfBuffer;
    return (up->WrOff >= up->RdOff) ? (up->WrOff - up->RdOff) : (size - up->RdOff + up->WrOff);
}

/* Drain the up ring the way the J-Link RTT client does: copy from RdOff to
 * WrOff (wrapping) and advance RdOff. Returns bytes copied. */
static uint32_t drain_up(char *out, uint32_t capacity) {
    SEGGER_RTT_BUFFER_UP *up = &s_rtt_cb.aUp[0];
    const uint32_t size = up->SizeOfBuffer;
    const uint32_t rd = up->RdOff;
    const uint32_t wr = up->WrOff;
    uint32_t avail = (wr >= rd) ? (wr - rd) : (size - rd + wr);
    if (avail > capacity) {
        avail = capacity;
    }
    if (avail == 0U) {
        return 0U;
    }
    uint32_t first = size - rd;
    if (first > avail) {
        first = avail;
    }
    memcpy(out, up->pBuffer + rd, first);
    uint32_t rest = avail - first;
    if (rest > 0U) {
        memcpy(out + first, up->pBuffer, rest);
    }
    up->RdOff = rd + avail;
    if (up->RdOff >= size) {
        up->RdOff -= size;
    }
    return avail;
}

static void seed_ring(char fill) {
    SEGGER_RTT_BUFFER_UP *up = &s_rtt_cb.aUp[0];
    for (uint32_t i = 0; i < up->SizeOfBuffer; i++) {
        up->pBuffer[i] = fill;
    }
}

/* ── e) Control-block layout: the wire contract the tool and J-Link read ── */

/* Firmware (arm-none-eabi, AAPCS32, 4-byte pointers) offsets, verified with
 * arm-none-eabi-gcc _Static_asserts and used by tools/devtools.py:
 *   aUp[0] @ CB+0x18, sName @ +0x18, pBuffer @ +0x1C, SizeOfBuffer @ +0x20,
 *   WrOff @ +0x24 (u32), RdOff @ +0x28 (u32), Flags @ +0x2C (u32). */
#define RTT_FW_UP0_SIZE_OFFSET 0x20
#define RTT_FW_UP0_WROFF_OFFSET 0x24
#define RTT_FW_UP0_RDOFF_OFFSET 0x28
#define RTT_FW_UP0_FLAGS_OFFSET 0x2C

/* The host build has 8-byte pointers, so the absolute offsets differ by
 * (sizeof(void*) - 4) per pointer field before the offset (sName, pBuffer).
 * The relative field order/spacing is shared and pinned directly; the
 * absolute firmware offsets are recovered by substituting the 4-byte pointer
 * size, so any field reorder/padding change fails the build here. */
#define RTT_PTR_DELTA ((sizeof(void *) - 4U) * 2U)

_Static_assert(offsetof(SEGGER_RTT_CB, acID) == 0x00, "acID at CB+0x00");
_Static_assert(offsetof(SEGGER_RTT_CB, MaxNumUpBuffers) == 0x10, "MaxNumUpBuffers at CB+0x10");
_Static_assert(offsetof(SEGGER_RTT_CB, MaxNumDownBuffers) == 0x14, "MaxNumDownBuffers at CB+0x14");
_Static_assert(offsetof(SEGGER_RTT_CB, aUp[0]) == 0x18, "aUp[0] at CB+0x18");
_Static_assert(offsetof(SEGGER_RTT_CB, aUp[0].SizeOfBuffer) - RTT_PTR_DELTA ==
                   RTT_FW_UP0_SIZE_OFFSET,
               "SizeOfBuffer firmware offset");
_Static_assert(offsetof(SEGGER_RTT_CB, aUp[0].WrOff) - RTT_PTR_DELTA == RTT_FW_UP0_WROFF_OFFSET,
               "WrOff firmware offset");
_Static_assert(offsetof(SEGGER_RTT_CB, aUp[0].RdOff) - RTT_PTR_DELTA == RTT_FW_UP0_RDOFF_OFFSET,
               "RdOff firmware offset");
_Static_assert(offsetof(SEGGER_RTT_CB, aUp[0].Flags) - RTT_PTR_DELTA == RTT_FW_UP0_FLAGS_OFFSET,
               "Flags firmware offset");
/* WrOff/RdOff/Flags are u32 and contiguous (4-byte spacing, no padding). */
_Static_assert(sizeof(((SEGGER_RTT_CB *)0)->aUp[0].SizeOfBuffer) == 4U, "SizeOfBuffer is u32");
_Static_assert(sizeof(((SEGGER_RTT_CB *)0)->aUp[0].WrOff) == 4U, "WrOff is u32");
_Static_assert(sizeof(((SEGGER_RTT_CB *)0)->aUp[0].RdOff) == 4U, "RdOff is u32");
_Static_assert(sizeof(((SEGGER_RTT_CB *)0)->aUp[0].Flags) == 4U, "Flags is u32");
_Static_assert(offsetof(SEGGER_RTT_CB, aUp[0].WrOff) -
                       offsetof(SEGGER_RTT_CB, aUp[0].SizeOfBuffer) ==
                   4U,
               "WrOff follows SizeOfBuffer");
_Static_assert(offsetof(SEGGER_RTT_CB, aUp[0].RdOff) - offsetof(SEGGER_RTT_CB, aUp[0].WrOff) == 4U,
               "RdOff follows WrOff");
_Static_assert(offsetof(SEGGER_RTT_CB, aUp[0].Flags) - offsetof(SEGGER_RTT_CB, aUp[0].RdOff) == 4U,
               "Flags follows RdOff");
_Static_assert(offsetof(SEGGER_RTT_CB, aDown[0]) ==
                   offsetof(SEGGER_RTT_CB, aUp[0]) + sizeof(SEGGER_RTT_BUFFER_UP),
               "aDown[0] immediately follows aUp[0]");

/* ── a) NO_BLOCK_TRIM: overwrite oldest when the block does not fit ─────── */

static void test_trim_overwrites_oldest_when_full(void) {
    SEGGER_RTT_Init();
    SEGGER_RTT_BUFFER_UP *up = &s_rtt_cb.aUp[0];
    const uint32_t size = up->SizeOfBuffer;
    /* The shipping default for the up buffer is NO_BLOCK_TRIM. */
    assert(up->Flags == SEGGER_RTT_MODE_NO_BLOCK_TRIM);

    /* Full ring: size-1 bytes used, one slot reserved. */
    up->RdOff = 0U;
    up->WrOff = size - 1U;
    seed_ring('a');

    /* A 2-byte write into a full ring must overwrite the oldest data, not
     * drop: it lands on the tail slot and wraps to position 0. */
    const char block[] = "XY";
    assert(SEGGER_RTT_Write(0, block, 2U) == 2U);
    assert(up->WrOff == 1U); /* advanced: 1 byte at size-1, 1 at 0 */
    assert(up->RdOff == 2U); /* oldest 2 bytes overwritten → read starts at 2 */
    assert(up->pBuffer[size - 1U] == 'X');
    assert(up->pBuffer[0] == 'Y');
    assert(up->pBuffer[1] == 'a'); /* unoverwritten old data intact */
    /* One-slot discipline preserved: full ring, WrOff == RdOff - 1. */
    assert(up_used() == size - 1U);
    assert((up->WrOff + 1U) % size == up->RdOff);

    /* Keep writing: WrOff must keep advancing (fresh logs always win). */
    assert(SEGGER_RTT_Write(0, "Z", 1U) == 1U);
    assert(up->WrOff == 2U);
    assert(up->RdOff == 3U);
    assert(up->pBuffer[1] == 'Z');
    assert(up_used() == size - 1U);
}

/* ── b) TRIM wrap-around across the buffer boundary ─────────────────────── */

static void test_trim_wraps_across_boundary(void) {
    SEGGER_RTT_Init();
    SEGGER_RTT_BUFFER_UP *up = &s_rtt_cb.aUp[0];
    const uint32_t size = up->SizeOfBuffer;

    /* Unread region [4, size-2): seed it. WrOff sits two bytes before the
     * end, so used = size-6, free = 5. A 9-byte write does not fit: it must
     * wrap (2 bytes at the tail, 7 at the head) and advance RdOff. */
    up->RdOff = 4U;
    up->WrOff = size - 2U;
    seed_ring('.');

    assert(SEGGER_RTT_Write(0, "ABCDEFGHI", 9U) == 9U);
    /* new_wr = (size-2 + 9) % size = 7; new_rd = 4 + (9 - 5) = 8. */
    assert(up->WrOff == 7U);
    assert(up->RdOff == 8U);
    assert(up->pBuffer[size - 2U] == 'A');
    assert(up->pBuffer[size - 1U] == 'B');
    assert(up->pBuffer[0] == 'C');
    assert(up->pBuffer[6] == 'I');
    assert(up->pBuffer[7] == '.'); /* unoverwritten old data intact */
    assert(up_used() == size - 1U);

    /* Drain across the boundary: read region [8, 7) = 8..size-1, 0..6. */
    char out[SEGGER_RTT_BUFFER_SIZE];
    const uint32_t n = drain_up(out, sizeof(out));
    assert(n == size - 1U);
    assert(out[0] == '.');          /* old byte at position 8 */
    assert(out[size - 10U] == 'A'); /* position size-2 */
    assert(out[size - 9U] == 'B');  /* position size-1 */
    assert(out[size - 8U] == 'C');  /* position 0 */
    assert(out[size - 2U] == 'I');  /* position 6 (last wrapped-chunk byte) */
    assert(up_used() == 0U);
}

/* ── c) TRIM of a block as large as (or larger than) the ring ───────────── */

static void test_trim_oversized_block_keeps_newest(void) {
    SEGGER_RTT_Init();
    SEGGER_RTT_BUFFER_UP *up = &s_rtt_cb.aUp[0];
    const uint32_t size = up->SizeOfBuffer;

    /* Empty ring, block bigger than the ring: only the newest size-1 bytes
     * are stored. */
    up->RdOff = 0U;
    up->WrOff = 0U;
    const uint32_t big_len = size + 100U;
    static char big[32768U + 100U];
    for (uint32_t i = 0; i < big_len; i++) {
        big[i] = (char)(i & 0xFF);
    }
    assert(SEGGER_RTT_Write(0, big, big_len) == size - 1U);
    assert(up->WrOff == size - 1U); /* written from 0, no wrap */
    assert(up->RdOff == 0U);        /* empty ring: nothing older to sacrifice */
    assert(up_used() == size - 1U);
    /* The stored bytes are the newest size-1 bytes of the block. */
    for (uint32_t j = 0; j < size - 1U; j++) {
        assert((uint8_t)up->pBuffer[j] == (uint8_t)((big_len - (size - 1U) + j) & 0xFF));
    }

    /* Same oversized block into a FULL ring: wraps and keeps the newest.
     * Read region [size-1, size-2): oldest kept byte at size-1, newest at
     * size-3; position size-2 is the reserved (unread) slot. */
    up->RdOff = 0U;
    up->WrOff = size - 1U;
    seed_ring('q');
    assert(SEGGER_RTT_Write(0, big, big_len) == size - 1U);
    assert(up->WrOff == size - 2U); /* (size-1 + size-1) % size */
    assert(up->RdOff == size - 1U); /* rd + (len - free) = 0 + size-1 */
    assert(up_used() == size - 1U);
    assert((uint8_t)up->pBuffer[size - 3U] == (uint8_t)((big_len - 1U) & 0xFF)); /* newest */
    assert((uint8_t)up->pBuffer[size - 1U] ==
           (uint8_t)((big_len - (size - 1U)) & 0xFF)); /* oldest kept */
    assert(up->pBuffer[size - 2U] == 'q');             /* reserved slot never written */
}

/* ── d) Tool-side unblock: drain + RdOff=WrOff sync revives a wedged ring ─ */

static void test_tool_sync_unblocks_wedged_skip_ring(void) {
    /* Reproduce the live failure: a SKIP-mode up ring fills, nothing ever
     * advances the device's RdOff (pylink rtt_read drains the J-Link's own
     * copy only), and the write path wedges — WrOff frozen, every write
     * silently dropped. */
    SEGGER_RTT_Init();
    SEGGER_RTT_BUFFER_UP *up = &s_rtt_cb.aUp[0];
    up->Flags = SEGGER_RTT_MODE_NO_BLOCK_SKIP;
    const uint32_t size = up->SizeOfBuffer;
    up->RdOff = 0U;
    up->WrOff = size - 1U;
    seed_ring('s');

    /* Wedged: the block does not fit, so it is dropped whole and WrOff does
     * not move — this is the observed "WrOff frozen at 16312" state. */
    const char frame[] = "frame 123: tick 456 ms, kdp drop 0 / complete 5\n";
    assert(SEGGER_RTT_Write(0, frame, (uint32_t)sizeof(frame) - 1U) == 0U);
    assert(up->WrOff == size - 1U);
    assert(up->RdOff == 0U);

    /* Tool attaches: rtt_read drains the J-Link's copy (simulated by the
     * drain helper), then devtools.rtt_sync_rd_off() returns WrOff and the
     * tool writes it into aUp[0].RdOff. The device must see an empty ring
     * and resume writing — WrOff advances again. */
    char out[SEGGER_RTT_BUFFER_SIZE];
    assert(drain_up(out, sizeof(out)) == size - 1U);
    up->RdOff = up->WrOff; /* exactly what rtt_unblock_up0 writes */
    assert(up_used() == 0U);
    /* The write resumes: 17 bytes starting at wr=size-1 wrap — 1 byte at
     * size-1, 16 at 0..15, so WrOff = 16. */
    assert(SEGGER_RTT_Write(0, "fresh frame line\n", 17U) == 17U);
    assert(up->WrOff == 16U);
    assert(up->RdOff == size - 1U); /* SKIP path never moves RdOff */
    assert(up->pBuffer[size - 1U] == 'f');
    assert(memcmp(up->pBuffer, "resh frame line\n", 16U) == 0);
}

int main(void) {
    test_trim_overwrites_oldest_when_full();
    test_trim_wraps_across_boundary();
    test_trim_oversized_block_keeps_newest();
    test_tool_sync_unblocks_wedged_skip_ring();
    printf("test_rtt_unblock: TRIM overwrite-oldest + RdOff-sync unblock tests passed\n");
    return 0;
}
