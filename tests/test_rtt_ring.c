/* SPDX-License-Identifier: BSD-3-Clause */
/* Host tests for the minimal SEGGER RTT transport (src/segger_rtt.c):
 *   a) up-ring NO_BLOCK_SKIP drops the whole block when it does not fit
 *   b) wrap-around correctness for WrOff/RdOff across the buffer boundary
 *   c) SEGGER_RTT_Read consumes the down ring (NO_BLOCK semantics)
 *   d) rtt_console_poll line framing: echo / pk round-trip through a fake
 *      console (the host side is simulated by writing the down ring and
 *      draining the up ring exactly like the J-Link does)
 *
 * Deterministic and hardware-free: the control block is exposed by
 * segger_rtt.h so the test can arrange ring states directly. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "segger_rtt.h"

/* Strong override of the weak clock hook in segger_rtt.c: lets the test
 * exercise both the "uptime" and "no clock → stats" branches of `status`. */
static uint32_t g_fake_uptime_ms = UINT32_MAX;
uint32_t rtt_console_uptime_ms(void) {
    return g_fake_uptime_ms;
}

/* ── Host-side ring helpers (simulate what the J-Link does) ─────────────── */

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

/* Write into the down ring the way the J-Link host side does (same ring
 * discipline: never overwrite unread data, reserve one slot). Caller must
 * ensure the bytes fit — the console tests use a fresh 16 KB ring. */
static void host_write_down(const char *src, uint32_t len) {
    SEGGER_RTT_BUFFER_DOWN *down = &s_rtt_cb.aDown[0];
    const uint32_t size = down->SizeOfBuffer;
    const uint32_t wr = down->WrOff;
    uint32_t first = size - wr;
    if (first > len) {
        first = len;
    }
    memcpy(down->pBuffer + wr, src, first);
    uint32_t new_wr = wr + first;
    if (new_wr >= size) {
        new_wr = 0U;
    }
    const uint32_t rest = len - first;
    if (rest > 0U) {
        memcpy(down->pBuffer, src + first, rest);
        new_wr = rest;
    }
    down->WrOff = new_wr;
}

static void reset_rings(void) {
    SEGGER_RTT_Init();
    /* The shipping up-buffer mode is now NO_BLOCK_TRIM (overwrite-oldest);
     * these ring-discipline tests exercise the SKIP drop-whole-block path,
     * so pin SKIP explicitly (the TRIM semantics are covered by
     * tests/test_rtt_unblock.c). */
    s_rtt_cb.aUp[0].Flags = SEGGER_RTT_MODE_NO_BLOCK_SKIP;
    assert(up_used() == 0U);
}

/* ── a) NO_BLOCK_SKIP: drop whole block when it does not fit ────────────── */

static void test_up_drop_whole_block_when_full(void) {
    reset_rings();
    SEGGER_RTT_BUFFER_UP *up = &s_rtt_cb.aUp[0];
    const uint32_t size = up->SizeOfBuffer;

    /* Fill the ring to capacity (size-1 used, one slot reserved). */
    up->RdOff = 0U;
    up->WrOff = size - 1U;
    for (uint32_t i = 0; i < size; i++) {
        up->pBuffer[i] = (char)('a' + (int)(i % 26U));
    }

    /* Any write must be dropped whole: nothing may wrap mid-block or
     * overwrite the unread data, and the return value must be 0. */
    const char block[] = "XY";
    assert(SEGGER_RTT_Write(0, block, (uint32_t)sizeof(block) - 1U) == 0U);
    assert(up->WrOff == size - 1U);
    assert(up->RdOff == 0U);
    assert(up->pBuffer[0] == 'a');
    assert(up->pBuffer[size - 2U] == (char)('a' + (int)((size - 2U) % 26U)));

    /* Make one byte free: a 2-byte block still drops, a 1-byte write fits. */
    up->WrOff = size - 2U;
    assert(SEGGER_RTT_Write(0, block, 2U) == 0U);
    assert(SEGGER_RTT_Write(0, "Z", 1U) == 1U);
    assert(up->WrOff == size - 1U);
    assert(up->pBuffer[size - 2U] == 'Z');

    /* Data integrity after the successful write (unread region untouched). */
    assert(up->pBuffer[0] == 'a');
    assert(up->pBuffer[size - 3U] == (char)('a' + (int)((size - 3U) % 26U)));
}

/* ── b) Wrap-around correctness across the boundary ─────────────────────── */

static void test_up_write_wraps_across_boundary(void) {
    reset_rings();
    SEGGER_RTT_BUFFER_UP *up = &s_rtt_cb.aUp[0];
    const uint32_t size = up->SizeOfBuffer;

    /* Unread region [4, size-2): seed it; WrOff sits two bytes before the
     * end, so a 5-byte write must wrap: 2 bytes at the tail, 3 at the head. */
    up->RdOff = 4U;
    up->WrOff = size - 2U;
    for (uint32_t i = 0; i < size; i++) {
        up->pBuffer[i] = '.';
    }
    assert(SEGGER_RTT_Write(0, "ABCDE", 5U) == 5U);
    assert(up->pBuffer[size - 2U] == 'A');
    assert(up->pBuffer[size - 1U] == 'B');
    assert(up->pBuffer[0] == 'C');
    assert(up->pBuffer[1] == 'D');
    assert(up->pBuffer[2] == 'E');
    assert(up->WrOff == 3U);
    assert(up->RdOff == 4U);
    /* The unread region [4, size-2) was never overwritten. */
    for (uint32_t i = 4U; i < size - 2U; i++) {
        assert(up->pBuffer[i] == '.');
    }

    /* Drain (host read) across the boundary: the unread region runs from
     * RdOff=4 around to WrOff=3 — seeded '.' bytes, then 'AB' at the tail
     * and 'CDE' at the head, in ring order. */
    char out[SEGGER_RTT_BUFFER_SIZE];
    const uint32_t n = drain_up(out, sizeof(out));
    assert(n == size - 1U);
    for (uint32_t i = 0; i < size - 6U; i++) {
        assert(out[i] == '.');
    }
    assert(out[size - 6U] == 'A');
    assert(out[size - 5U] == 'B');
    assert(out[size - 4U] == 'C');
    assert(out[size - 3U] == 'D');
    assert(out[size - 2U] == 'E');
    assert(up->RdOff == 3U);
    assert(up_used() == 0U);
}

/* ── c) SEGGER_RTT_Read consumption on the down ring ────────────────────── */

static void test_read_consumes_down_ring(void) {
    reset_rings();

    /* Empty ring: NO_BLOCK read returns 0. */
    char out[16];
    assert(SEGGER_RTT_Read(0, out, sizeof(out)) == 0U);

    /* Partial consumption, then the rest, then empty again. */
    host_write_down("hello", 5U);
    assert(SEGGER_RTT_Read(0, out, 3U) == 3U);
    assert(memcmp(out, "hel", 3U) == 0);
    assert(SEGGER_RTT_Read(0, out, 3U) == 2U);
    assert(memcmp(out, "lo", 2U) == 0);
    assert(SEGGER_RTT_Read(0, out, 3U) == 0U);

    /* Wrap-around read: WrOff/RdOff straddle the boundary (5 bytes of data:
     * X,Y at the tail, then Z,1,2 at the head). */
    SEGGER_RTT_BUFFER_DOWN *down = &s_rtt_cb.aDown[0];
    const uint32_t size = down->SizeOfBuffer;
    down->RdOff = size - 2U;
    down->WrOff = 3U;
    down->pBuffer[size - 2U] = 'X';
    down->pBuffer[size - 1U] = 'Y';
    down->pBuffer[0] = 'Z';
    down->pBuffer[1] = '1';
    down->pBuffer[2] = '2';
    assert(SEGGER_RTT_Read(0, out, 3U) == 3U);
    assert(memcmp(out, "XYZ", 3U) == 0);
    assert(down->RdOff == 1U);
    /* Remaining tail [1, 3): read clamps to what is available. */
    assert(SEGGER_RTT_Read(0, out, 3U) == 2U);
    assert(memcmp(out, "12", 2U) == 0);
    assert(down->RdOff == 3U);
    assert(SEGGER_RTT_Read(0, out, 3U) == 0U);
}

/* ── d) rtt_console_poll line framing (echo / pk round-trip) ────────────── */

static void console_send(const char *line) {
    host_write_down(line, (uint32_t)strlen(line));
    rtt_console_poll();
}

static void test_console_commands(void) {
    reset_rings();

    char up[192];
    uint32_t n;

    /* pk → pong. */
    console_send("pk\n");
    n = drain_up(up, sizeof(up) - 1U);
    up[n] = '\0';
    assert(n == (uint32_t)strlen("[RTT-CONSOLE] pong\n"));
    assert(memcmp(up, "[RTT-CONSOLE] pong\n", n) == 0);

    /* echo <text> → repeats the text after the prefix. */
    console_send("echo hello world\n");
    n = drain_up(up, sizeof(up) - 1U);
    up[n] = '\0';
    assert(n == (uint32_t)strlen("[RTT-CONSOLE] hello world\n"));
    assert(memcmp(up, "[RTT-CONSOLE] hello world\n", n) == 0);

    /* Multiple commands in one poll, split across lines. */
    console_send("pk\necho multi\n");
    n = drain_up(up, sizeof(up) - 1U);
    up[n] = '\0';
    assert(memcmp(up, "[RTT-CONSOLE] pong\n[RTT-CONSOLE] multi\n", n) == 0);

    /* CRLF line ending is accepted (CR ignored). */
    console_send("pk\r\n");
    n = drain_up(up, sizeof(up) - 1U);
    up[n] = '\0';
    assert(memcmp(up, "[RTT-CONSOLE] pong\n", n) == 0);

    /* help lists the commands. */
    console_send("help\n");
    n = drain_up(up, sizeof(up) - 1U);
    up[n] = '\0';
    assert(memcmp(up,
                  "[RTT-CONSOLE] commands: help, status, echo <text>, pk, pawr "
                  "<adv|scan|off|status>, crash, softcrash\n",
                  n) == 0);

    /* status with no clock source prints RTT stats. */
    g_fake_uptime_ms = UINT32_MAX;
    console_send("status\n");
    n = drain_up(up, sizeof(up) - 1U);
    up[n] = '\0';
    assert(n > 0U);
    assert(memcmp(up, "[RTT-CONSOLE] RTT stats: up WrOff ",
                  strlen("[RTT-CONSOLE] RTT stats: up WrOff ")) == 0);
    assert(strstr(up, "down WrOff") != NULL);

    /* status with a clock prints uptime. */
    g_fake_uptime_ms = 12345U;
    console_send("status\n");
    n = drain_up(up, sizeof(up) - 1U);
    up[n] = '\0';
    assert(n == (uint32_t)strlen("[RTT-CONSOLE] uptime 12345 ms\n"));
    assert(memcmp(up, "[RTT-CONSOLE] uptime 12345 ms\n", n) == 0);

    /* Unknown command is reported, not silently dropped. */
    console_send("frobnicate\n");
    n = drain_up(up, sizeof(up) - 1U);
    up[n] = '\0';
    assert(n == (uint32_t)strlen("[RTT-CONSOLE] unknown command: frobnicate (try help)\n"));
    assert(memcmp(up, "[RTT-CONSOLE] unknown command: frobnicate (try help)\n", n) == 0);

    /* Backspace edits the line before the newline commits it. */
    console_send("pk\x7f\n"); /* pk + backspace + newline → "p" */
    n = drain_up(up, sizeof(up) - 1U);
    up[n] = '\0';
    assert(n == (uint32_t)strlen("[RTT-CONSOLE] unknown command: p (try help)\n"));
    assert(memcmp(up, "[RTT-CONSOLE] unknown command: p (try help)\n", n) == 0);
}

int main(void) {
    test_up_drop_whole_block_when_full();
    test_up_write_wraps_across_boundary();
    test_read_consumes_down_ring();
    test_console_commands();
    printf("test_rtt_ring: all RTT ring/console tests passed\n");
    return 0;
}
