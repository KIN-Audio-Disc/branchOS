/* SPDX-License-Identifier: BSD-3-Clause */
/* Minimal SEGGER RTT implementation for HIL test output.
 * Replaces SWO/ITM — the J-Link reads RTT directly from SRAM
 * without needing ITM, TPIU, or any power-domain configuration. */
#ifndef SEGGER_RTT_H
#define SEGGER_RTT_H

#include <stdint.h>

#define SEGGER_RTT_MAX_NUM_UP_BUFFERS   1
#define SEGGER_RTT_MAX_NUM_DOWN_BUFFERS 1
#define SEGGER_RTT_BUFFER_SIZE          1024

/* Control block — J-Link scans SRAM for the "SEGGER RTT" signature */
typedef struct {
    const char *sName;
    char       *pBuffer;
    uint32_t    SizeOfBuffer;
    uint32_t    WrOff;
    uint32_t    RdOff;
    uint32_t    Flags;
} SEGGER_RTT_BUFFER_UP;

typedef struct {
    const char *sName;
    char       *pBuffer;
    uint32_t    SizeOfBuffer;
    uint32_t    WrOff;
    uint32_t    RdOff;
    uint32_t    Flags;
} SEGGER_RTT_BUFFER_DOWN;

typedef struct {
    char                  acID[16];
    int                   MaxNumUpBuffers;
    int                   MaxNumDownBuffers;
    SEGGER_RTT_BUFFER_UP  aUp[SEGGER_RTT_MAX_NUM_UP_BUFFERS];
    SEGGER_RTT_BUFFER_DOWN aDown[SEGGER_RTT_MAX_NUM_DOWN_BUFFERS];
} SEGGER_RTT_CB;

/* Write data to RTT channel. Returns bytes written. */
uint32_t SEGGER_RTT_Write(uint32_t channel, const void *pData, uint32_t len);

/* Initialize RTT (called once at boot). */
void SEGGER_RTT_Init(void);

#endif
