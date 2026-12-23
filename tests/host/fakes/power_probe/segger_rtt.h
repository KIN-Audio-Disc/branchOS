/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * segger_rtt.h — host shim for src/power_probe.h's firmware-mode RTT path.
 *
 * power_probe.c formats PWRM/PWRBEGIN/PWREND lines into a stack buffer and
 * calls SEGGER_RTT_Write(0, ...), deriving <seq> from s_rtt_cb.aUp[0].WrOff.
 * This shim declares the same control-block shape and routes channel-0 writes
 * into a bounded capture buffer owned by the test TU. The guard matches the
 * real header so src/power_probe.h's quoted `#include "segger_rtt.h"` resolves
 * to these declarations. No J-Link, no probe, no RTT ring hardware is involved.
 */
#ifndef SEGGER_RTT_H
#define SEGGER_RTT_H

#include <stdint.h>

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
    SEGGER_RTT_BUFFER_UP aUp[1];
    SEGGER_RTT_BUFFER_DOWN aDown[1];
} SEGGER_RTT_CB;

extern SEGGER_RTT_CB s_rtt_cb;

/* Implemented by the test TU: appends channel-0 bytes to its capture buffer
 * and advances s_rtt_cb.aUp[0].WrOff by the number of bytes accepted. */
uint32_t SEGGER_RTT_Write(uint32_t channel, const void *pData, uint32_t len);

#endif /* SEGGER_RTT_H */
