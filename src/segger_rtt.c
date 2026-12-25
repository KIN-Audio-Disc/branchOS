/* SPDX-License-Identifier: BSD-3-Clause */
/* Minimal SEGGER RTT implementation for HIL test output and the debug
 * console. The control block is placed in a dedicated SRAM section so the
 * J-Link finds it by scanning for the "SEGGER RTT" signature. */
#include "segger_rtt.h"

#include <stdio.h>
#include <string.h>

/* Up buffer (target → host): terminal output. Down buffer (host → target):
 * console input. Both use the SEGGER ring discipline: one slot is reserved
 * so WrOff == RdOff unambiguously means "empty" (the host can never mistake
 * a full buffer for an empty one). */
static char s_up_buffer[SEGGER_RTT_BUFFER_SIZE];
static char s_down_buffer[SEGGER_RTT_BUFFER_SIZE];

/* Control block — placed in a dedicated section so the linker puts it
 * at a known SRAM address. The J-Link scans all of SRAM for "SEGGER RTT".
 * On the host (Mach-O test build) ELF-style section names are invalid, so
 * use a segment-qualified name there; the firmware build is ELF and keeps
 * the canonical ".rtt_cb" that the linker script places in SRAM. */
#if defined(__ELF__)
#define RTT_CB_SECTION ".rtt_cb"
#else
#define RTT_CB_SECTION "__DATA,.rtt_cb"
#endif
SEGGER_RTT_CB s_rtt_cb __attribute__((section(RTT_CB_SECTION)));

void SEGGER_RTT_Init(void) {
    memcpy(s_rtt_cb.acID, "SEGGER RTT\0\0\0\0\0\0", 16);
    s_rtt_cb.MaxNumUpBuffers = 1;
    s_rtt_cb.MaxNumDownBuffers = 1;
    s_rtt_cb.aUp[0].sName = "Terminal";
    s_rtt_cb.aUp[0].pBuffer = s_up_buffer;
    s_rtt_cb.aUp[0].SizeOfBuffer = sizeof(s_up_buffer);
    s_rtt_cb.aUp[0].WrOff = 0;
    s_rtt_cb.aUp[0].RdOff = 0;
    /* NO_BLOCK_TRIM for the up buffer: when the ring is full a write
     * overwrites the OLDEST unread data instead of being dropped, so WrOff
     * always advances and fresh logs always win (the full-ring silent-drop
     * failure and the tool-side RdOff sync are documented in segger_rtt.h).
     * The down buffer keeps NO_BLOCK_SKIP: console input that does not fit
     * is dropped whole, never overwriting unread input. */
    s_rtt_cb.aUp[0].Flags = SEGGER_RTT_MODE_NO_BLOCK_TRIM;
    s_rtt_cb.aDown[0].sName = "Terminal";
    s_rtt_cb.aDown[0].pBuffer = s_down_buffer;
    s_rtt_cb.aDown[0].SizeOfBuffer = sizeof(s_down_buffer);
    s_rtt_cb.aDown[0].WrOff = 0;
    s_rtt_cb.aDown[0].RdOff = 0;
    s_rtt_cb.aDown[0].Flags = SEGGER_RTT_MODE_NO_BLOCK_SKIP;
}

uint32_t SEGGER_RTT_Write(uint32_t channel, const void *pData, uint32_t len) {
    if (channel >= SEGGER_RTT_MAX_NUM_UP_BUFFERS) {
        return 0U;
    }

    SEGGER_RTT_BUFFER_UP *pBuf = &s_rtt_cb.aUp[channel];
    const char *pSrc = (const char *)pData;
    const uint32_t size = pBuf->SizeOfBuffer;
    /* WrOff/RdOff are uint32_t and 32-bit aligned; the J-Link polls them
     * non-atomically over SWD, so read them volatile (never cached). */
    const uint32_t wrOff = *(volatile uint32_t *)&pBuf->WrOff;
    const uint32_t rdOff = *(volatile uint32_t *)&pBuf->RdOff;
    const uint32_t used = (wrOff >= rdOff) ? (wrOff - rdOff) : (size - rdOff + wrOff);
    const uint32_t free = size - 1U - used;

    if (len <= free) {
        /* Fast path: the whole block fits — write it, wrapping at the end. */
        uint32_t first = size - wrOff;
        if (first > len) {
            first = len;
        }
        memcpy(pBuf->pBuffer + wrOff, pSrc, first);
        uint32_t new_wr = wrOff + first;
        if (new_wr >= size) {
            new_wr = 0U;
        }
        const uint32_t rest = len - first;
        if (rest > 0U) {
            memcpy(pBuf->pBuffer, pSrc + first, rest);
            new_wr = rest;
        }
        /* Ordering constraint: WrOff is published only AFTER the payload bytes
         * are in the buffer. The host reads WrOff (non-atomically over SWD) and
         * then reads the buffer, so advancing WrOff first could expose stale
         * bytes. The volatile store is a compiler barrier that keeps the memcpy
         * above from being sunk below it. */
        *(volatile uint32_t *)&pBuf->WrOff = new_wr;
        return len;
    }

    if ((*(volatile uint32_t *)&pBuf->Flags) != SEGGER_RTT_MODE_NO_BLOCK_TRIM) {
        /* SEGGER_RTT_MODE_NO_BLOCK_SKIP (and anything else): the whole block
         * is dropped — never wrap mid-block, never overwrite unread data. */
        return 0U;
    }

    /* SEGGER_RTT_MODE_NO_BLOCK_TRIM: overwrite the oldest unread data so
     * fresh logs always win — WrOff keeps advancing even when the ring is
     * full and no host is draining it. A block as large as (or larger than)
     * the ring keeps only its newest (size-1) bytes. */
    if (len >= size) {
        pSrc += len - (size - 1U);
        len = size - 1U;
    }
    uint32_t first = size - wrOff;
    if (first > len) {
        first = len;
    }
    memcpy(pBuf->pBuffer + wrOff, pSrc, first);
    uint32_t new_wr = wrOff + first;
    if (new_wr >= size) {
        new_wr = 0U;
    }
    const uint32_t rest = len - first;
    if (rest > 0U) {
        memcpy(pBuf->pBuffer, pSrc + first, rest);
        new_wr = rest;
    }
    /* The write covered the free slots plus the oldest (len - free) unread
     * bytes. Advance RdOff by (len - free) so the ring keeps its one-slot
     * discipline (WrOff == RdOff still unambiguously means "empty") and
     * holds the newest size-1 bytes — without this, WrOff would chase RdOff
     * into the ambiguous full==empty state. Payload, then WrOff, then RdOff
     * (the host reads WrOff, then the buffer, then RdOff). */
    uint32_t new_rd = rdOff + (len - free);
    if (new_rd >= size) {
        new_rd -= size;
    }
    *(volatile uint32_t *)&pBuf->WrOff = new_wr;
    *(volatile uint32_t *)&pBuf->RdOff = new_rd;
    return len;
}

/* Panic-dump capture hook (docs/PANIC_DUMP_SPEC.md §2.2): the fault handler
 * and the BLE task snapshot the up ring through this so the volatile
 * WrOff/RdOff are each read exactly once; the ring buffer pointer is stable
 * after SEGGER_RTT_Init. */
const char *SEGGER_RTT_GetUpBuffer(uint32_t channel, uint32_t *rd_off, uint32_t *wr_off,
                                   uint32_t *size) {
    if (channel >= SEGGER_RTT_MAX_NUM_UP_BUFFERS) {
        return NULL;
    }
    const SEGGER_RTT_BUFFER_UP *pBuf = &s_rtt_cb.aUp[channel];
    if (rd_off != NULL) {
        *rd_off = *(volatile uint32_t *)&pBuf->RdOff;
    }
    if (wr_off != NULL) {
        *wr_off = *(volatile uint32_t *)&pBuf->WrOff;
    }
    if (size != NULL) {
        *size = pBuf->SizeOfBuffer;
    }
    return pBuf->pBuffer;
}

uint32_t SEGGER_RTT_Read(uint32_t channel, void *pData, uint32_t len) {
    if (channel >= SEGGER_RTT_MAX_NUM_DOWN_BUFFERS) {
        return 0U;
    }

    SEGGER_RTT_BUFFER_DOWN *pBuf = &s_rtt_cb.aDown[channel];
    char *pDst = (char *)pData;
    const uint32_t size = pBuf->SizeOfBuffer;
    /* The host (J-Link) is the down-buffer writer; its WrOff moves
     * asynchronously, so always read it volatile. */
    const uint32_t wrOff = *(volatile uint32_t *)&pBuf->WrOff;
    const uint32_t rdOff = *(volatile uint32_t *)&pBuf->RdOff;
    uint32_t avail = (wrOff >= rdOff) ? (wrOff - rdOff) : (size - rdOff + wrOff);
    if (len > avail) {
        len = avail;
    }
    if (len == 0U) {
        return 0U;
    }

    uint32_t first = size - rdOff;
    if (first > len) {
        first = len;
    }
    memcpy(pDst, pBuf->pBuffer + rdOff, first);
    uint32_t new_rd = rdOff + first;
    if (new_rd >= size) {
        new_rd = 0U;
    }
    const uint32_t rest = len - first;
    if (rest > 0U) {
        memcpy(pDst + first, pBuf->pBuffer, rest);
        new_rd = rest;
    }
    /* Publish RdOff only after the bytes are consumed so the host can
     * recycle the space (same ordering rule as the up buffer). */
    *(volatile uint32_t *)&pBuf->RdOff = new_rd;
    return len;
}

/* ── RTT console (down channel) ───────────────────────────────────────── */

#define RTT_CONSOLE_LINE_MAX 128U
#define RTT_CONSOLE_NO_CLOCK UINT32_MAX
static const char RTT_CONSOLE_PREFIX[] = "[RTT-CONSOLE] ";

/* Weak clock hook: override to return a monotonic millisecond uptime.
 * UINT32_MAX (the default) means "no clock source" and makes `status` print
 * RTT buffer statistics instead of an uptime. */
__attribute__((weak)) uint32_t rtt_console_uptime_ms(void) {
    return RTT_CONSOLE_NO_CLOCK;
}

static void rtt_console_print(const char *line) {
    SEGGER_RTT_Write(0, RTT_CONSOLE_PREFIX, (uint32_t)(sizeof(RTT_CONSOLE_PREFIX) - 1U));
    SEGGER_RTT_Write(0, line, (uint32_t)strlen(line));
    SEGGER_RTT_Write(0, "\n", 1);
}

static void rtt_console_cmd_status(void) {
    const uint32_t uptime = rtt_console_uptime_ms();
    if (uptime != RTT_CONSOLE_NO_CLOCK) {
        char line[32];
        const int n = snprintf(line, sizeof(line), "uptime %u ms", (unsigned)uptime);
        if (n > 0) {
            rtt_console_print(line);
        }
        return;
    }
    char line[96];
    const int n =
        snprintf(line, sizeof(line),
                 "RTT stats: up WrOff %u RdOff %u / %u bytes, down WrOff %u RdOff %u / %u bytes",
                 (unsigned)s_rtt_cb.aUp[0].WrOff, (unsigned)s_rtt_cb.aUp[0].RdOff,
                 (unsigned)s_rtt_cb.aUp[0].SizeOfBuffer, (unsigned)s_rtt_cb.aDown[0].WrOff,
                 (unsigned)s_rtt_cb.aDown[0].RdOff, (unsigned)s_rtt_cb.aDown[0].SizeOfBuffer);
    if (n > 0) {
        rtt_console_print(line);
    }
}

/* HIL force-fault hook (docs/PANIC_DUMP_SPEC.md §7): weak default replies
 * "not enabled" — src/panic_dump.c overrides it with an AP510_ASSERT in
 * AP510_ENABLE_PANIC_DUMP builds, which is the reachable crash trigger the
 * HIL plan uses (rtt_log console input "crash"). */
__attribute__((weak)) void rtt_console_cmd_crash(void) {
    rtt_console_print("crash: not enabled (built without AP510_ENABLE_PANIC_DUMP)");
}

/* HIL soft-panic hook (docs/PANIC_DUMP_SPEC.md §7): weak default prints
 * "not enabled" — src/panic_dump.c overrides it to capture a soft record
 * (capture_soft -> library_task flushes on its next loop, no reset), the
 * reachable trigger for the HIL soft-panic test. A Mac central cannot
 * produce the natural half-open link (CoreBluetooth auto-exchanges MTU at
 * connect, which disarms the stale killer), so the console is the honest
 * way to exercise the same capture_soft -> flush -> banner path. */
__attribute__((weak)) void rtt_console_cmd_softcrash(void) {
    rtt_console_print("softcrash: not enabled (built without AP510_ENABLE_PANIC_DUMP)");
}

/* Weak hook for Arachnid Speak queries; src/arachnid_speak.c provides the
 * strong definition in the image. Host RTT tests link neither, so a '?' line
 * stays an unknown console command there instead of failing to link. */
__attribute__((weak)) int arachnid_speak_console_line(const char *line) {
    (void)line;
    return 0;
}

/* Weak hook for StreetPass PAwR control; src/streetpass_pawr_console.c
 * provides the strong definition in the image. Host RTT tests keep the
 * unknown-command fallback when it is not linked. */
__attribute__((weak)) int rtt_console_cmd_pawr(const char *args) {
    (void)args;
    return 0;
}

static void rtt_console_dispatch(const char *line) {
    const char *cmd = line;
    while (*cmd == ' ' || *cmd == '\t') {
        ++cmd;
    }
    if (cmd[0] == '?' && arachnid_speak_console_line(cmd) != 0) {
        return;
    }
    if (strncmp(cmd, "pawr", 4) == 0 && (cmd[4] == ' ' || cmd[4] == '\t' || cmd[4] == '\0') &&
        rtt_console_cmd_pawr(cmd + 4) != 0) {
        return;
    }
    if (strcmp(cmd, "help") == 0) {
        rtt_console_print("commands: help, status, echo <text>, pk, pawr <adv|scan|off|status>, "
                          "crash, softcrash");
        return;
    }
    if (strcmp(cmd, "crash") == 0) {
        rtt_console_cmd_crash();
        return;
    }
    if (strcmp(cmd, "softcrash") == 0) {
        rtt_console_cmd_softcrash();
        return;
    }
    if (strcmp(cmd, "status") == 0) {
        rtt_console_cmd_status();
        return;
    }
    if (strcmp(cmd, "pk") == 0) {
        rtt_console_print("pong");
        return;
    }
    if (strncmp(cmd, "echo", 4) == 0 && (cmd[4] == ' ' || cmd[4] == '\0')) {
        const char *text = cmd + 4;
        while (*text == ' ' || *text == '\t') {
            ++text;
        }
        if (*text == '\0') {
            rtt_console_print("echo <text>");
            return;
        }
        rtt_console_print(text);
        return;
    }
    char reply[RTT_CONSOLE_LINE_MAX + 32];
    const int n = snprintf(reply, sizeof(reply), "unknown command: %s (try help)", cmd);
    if (n > 0) {
        rtt_console_print(reply);
    }
}

/* Drain the down channel, frame lines (\\n terminated, CR ignored, backspace
 * supported), and dispatch complete commands. Call periodically from a task
 * context; never blocks. */
void rtt_console_poll(void) {
    static char s_line[RTT_CONSOLE_LINE_MAX];
    static uint32_t s_len;
    uint8_t byte;

    while (SEGGER_RTT_Read(0, &byte, 1U) == 1U) {
        if (byte == '\n') {
            s_line[s_len] = '\0';
            rtt_console_dispatch(s_line);
            s_len = 0U;
        } else if (byte == '\r') {
            /* CR is ignored (accepts CRLF and lone-CR line endings). */
        } else if (byte == '\b' || byte == 0x7FU) {
            if (s_len > 0U) {
                --s_len;
            }
        } else if (s_len < RTT_CONSOLE_LINE_MAX - 1U) {
            s_line[s_len] = (char)byte;
            ++s_len;
        }
        /* Else: line is full — bytes are dropped until the newline. */
    }
}
