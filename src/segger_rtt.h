/* SPDX-License-Identifier: BSD-3-Clause */
/* Minimal SEGGER RTT implementation for HIL test output.
 * Replaces SWO/ITM — the J-Link reads RTT directly from SRAM
 * without needing ITM, TPIU, or any power-domain configuration. */
#ifndef SEGGER_RTT_H
#define SEGGER_RTT_H

#include <stdint.h>

#define SEGGER_RTT_MAX_NUM_UP_BUFFERS 1
#define SEGGER_RTT_MAX_NUM_DOWN_BUFFERS 1
#define SEGGER_RTT_BUFFER_SIZE 16384

/* SEGGER's RTT mode flags. This implementation only supports
 * NO_BLOCK_SKIP (Flags == 0) for the up buffer: a write that does not fully
 * fit in the free space drops the entire block — it never wraps mid-block
 * and never overwrites unread data. */
#define SEGGER_RTT_MODE_NO_BLOCK_SKIP (0)
#define SEGGER_RTT_MODE_NO_BLOCK_TRIM (1)
#define SEGGER_RTT_MODE_BLOCK_IF_FIFO_FULL (2)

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

/* Write data to RTT channel 0 (target → host). NO_BLOCK_SKIP semantics:
 * returns len when the whole block fits in the free space, 0 when it does
 * not (the block is dropped whole — never wrapped mid-block, never
 * overwriting unread data). */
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

#endif
