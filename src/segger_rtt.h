/* SPDX-License-Identifier: BSD-3-Clause */
/* Minimal SEGGER RTT implementation for HIL test output.
 * Replaces SWO/ITM — the J-Link reads RTT directly from SRAM
 * without needing ITM, TPIU, or any power-domain configuration. */
#ifndef SEGGER_RTT_H
#define SEGGER_RTT_H

#include <stdint.h>

#define SEGGER_RTT_MAX_NUM_UP_BUFFERS 1
#define SEGGER_RTT_MAX_NUM_DOWN_BUFFERS 1
/* 32 KiB per ring (up + down = 64 KiB of TCM .bss). The up buffer was
 * 16 KiB; it grew because a 16 KiB ring fills in ~53 s at the 30 Hz
 * frame-line rate and — without the tool's RdOff sync — wedged the
 * device's write path forever (see the TRIM rationale below).
 * Memory budget (check_memory.py on the BLE image): DTCM static
 * 231284 / 245760 bytes (94.1%) with 32 KiB rings, within budget. */
#define SEGGER_RTT_BUFFER_SIZE 32768

/* SEGGER's RTT mode flags. The up buffer runs NO_BLOCK_TRIM (1): a write
 * that does not fit in the free space overwrites the OLDEST unread data —
 * fresh logs always win and WrOff keeps advancing even when the ring is
 * full and no host is draining it. NO_BLOCK_SKIP (0) is still implemented
 * and used for the down buffer (console input): a write that does not fit
 * drops the entire block, never overwriting unread input. */
#define SEGGER_RTT_MODE_NO_BLOCK_SKIP (0)
#define SEGGER_RTT_MODE_NO_BLOCK_TRIM (1)
#define SEGGER_RTT_MODE_BLOCK_IF_FIFO_FULL (2)

/* ── Why the up buffer is NO_BLOCK_TRIM, not NO_BLOCK_SKIP ───────────────
 *
 * Live failure (verified on the probe): with Flags = NO_BLOCK_SKIP the up
 * ring fills (~53 s after boot at the 30 Hz frame-line rate) and every
 * subsequent SEGGER_RTT_Write is dropped whole — WrOff froze at 16312 with
 * RdOff = 0 for 8+ s while the device was still running and answering BLE
 * connects. The J-Link RTT client (pylink rtt_read) drains its OWN copy of
 * the ring and never writes the device's aUp[0].RdOff back, so the device
 * keeps believing the ring is full and drops ALL console output silently
 * ([ATT]/[BLE-HEALTH]/RECOVERY logs were lost in P2 HIL experiments this
 * way).
 *
 * Two fixes, both in place:
 *  1. tools/rtt_log.py mirrors aUp[0].RdOff = aUp[0].WrOff on attach and
 *     after every read batch (tools/devtools.py rtt_unblock_up0), so the
 *     device always sees free ring space — this alone fixes the shipped
 *     SKIP-mode image.
 *  2. The up buffer is NO_BLOCK_TRIM: even with NO host attached, a full
 *     ring is overwritten oldest-first, so fresh logs keep flowing and a
 *     late-attaching tool finds recent data instead of a wedged WrOff.
 */

/* Control block — J-Link scans SRAM for the "SEGGER RTT" signature.
 *
 * WrOff/RdOff are uint32_t and stay 32-bit aligned in this struct so the
 * J-Link can read them reliably (it polls them non-atomically over SWD).
 * Ordering constraint: WrOff must be published ONLY AFTER the payload bytes
 * are written to pBuffer — the host reads WrOff, then reads the buffer, so
 * advancing WrOff first would expose stale bytes. The implementation makes
 * the WrOff/RdOff stores volatile (compiler barrier) to keep that order. */
typedef struct {
    const char *sName;
    char *pBuffer;
    uint32_t SizeOfBuffer;
    uint32_t WrOff;
    uint32_t RdOff;
    uint32_t Flags;
} SEGGER_RTT_BUFFER_UP;

typedef struct {
    const char *sName;
    char *pBuffer;
    uint32_t SizeOfBuffer;
    uint32_t WrOff;
    uint32_t RdOff;
    uint32_t Flags;
} SEGGER_RTT_BUFFER_DOWN;

typedef struct {
    char acID[16];
    int MaxNumUpBuffers;
    int MaxNumDownBuffers;
    SEGGER_RTT_BUFFER_UP aUp[SEGGER_RTT_MAX_NUM_UP_BUFFERS];
    SEGGER_RTT_BUFFER_DOWN aDown[SEGGER_RTT_MAX_NUM_DOWN_BUFFERS];
} SEGGER_RTT_CB;

/* The control block lives in the dedicated .rtt_cb SRAM section (declared in
 * segger_rtt.c). Exposed for the host test suite; the J-Link finds it by the
 * "SEGGER RTT" signature, not by this symbol. */
extern SEGGER_RTT_CB s_rtt_cb;

/* Write data to RTT channel 0 (target → host). The up buffer runs
 * NO_BLOCK_TRIM: when the whole block does not fit in the free space the
 * OLDEST unread data is overwritten (a block as large as the ring keeps
 * only its newest SizeOfBuffer-1 bytes), so WrOff always advances and
 * fresh logs always win. Returns the number of bytes actually stored. */
uint32_t SEGGER_RTT_Write(uint32_t channel, const void *pData, uint32_t len);

/* Read data from RTT down channel (host → target, console input). NO_BLOCK
 * semantics: returns what is currently available (never blocks), 0 when the
 * channel is empty. */
uint32_t SEGGER_RTT_Read(uint32_t channel, void *pData, uint32_t len);

/* Initialize RTT (called once at boot). */
void SEGGER_RTT_Init(void);

/* Poll the RTT down channel for console input and handle commands
 * (help / status / echo <text> / pk). Responses go to RTT channel 0 prefixed
 * with "[RTT-CONSOLE]". Call periodically from a task context. */
void rtt_console_poll(void);

/* Clock hook for the `status` command. Weak: override it to return a
 * monotonic millisecond uptime; the default (UINT32_MAX) means "no clock
 * source" and `status` prints RTT buffer statistics instead. */
uint32_t rtt_console_uptime_ms(void);

/* Snapshot the up-ring geometry for `channel` (panic-dump capture,
 * docs/PANIC_DUMP_SPEC.md §2.2): returns the ring buffer pointer and fills
 * the caller's rd/wr/size from the volatile control block, each offset read
 * exactly once (a capture may race a concurrent writer; the TRIM one-slot
 * discipline bounds the damage to a truncated tail). Returns NULL for an
 * invalid channel. */
const char *SEGGER_RTT_GetUpBuffer(uint32_t channel, uint32_t *rd_off, uint32_t *wr_off,
                                   uint32_t *size);

/* Console command hook (HIL force-fault test hook, docs/PANIC_DUMP_SPEC.md
 * §7): weak so builds without AP510_ENABLE_PANIC_DUMP get a benign
 * "not enabled" reply; src/panic_dump.c overrides it to AP510_ASSERT. */
void rtt_console_cmd_crash(void);

#endif
