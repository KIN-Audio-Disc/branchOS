/* SPDX-License-Identifier: BSD-3-Clause */
/* Minimal SEGGER RTT implementation for HIL test output.
 * The control block is placed in a dedicated SRAM section so the J-Link
 * finds it by scanning for the "SEGGER RTT" signature. */
#include "segger_rtt.h"
#include <string.h>

/* Up buffer (target → host): terminal output */
static char s_up_buffer[SEGGER_RTT_BUFFER_SIZE];

/* Control block — placed in a dedicated section so the linker puts it
 * at a known SRAM address. The J-Link scans all of SRAM for "SEGGER RTT". */
static SEGGER_RTT_CB s_rtt_cb __attribute__((section(".rtt_cb")));

void SEGGER_RTT_Init(void) {
    memcpy(s_rtt_cb.acID, "SEGGER RTT\0\0\0\0\0\0", 16);
    s_rtt_cb.MaxNumUpBuffers = 1;
    s_rtt_cb.MaxNumDownBuffers = 0;
    s_rtt_cb.aUp[0].sName = "Terminal";
    s_rtt_cb.aUp[0].pBuffer = s_up_buffer;
    s_rtt_cb.aUp[0].SizeOfBuffer = sizeof(s_up_buffer);
    s_rtt_cb.aUp[0].WrOff = 0;
    s_rtt_cb.aUp[0].RdOff = 0;
    s_rtt_cb.aUp[0].Flags = 2; /* SEGGER_RTT_MODE_NO_BLOCK_SKIP */
}

uint32_t SEGGER_RTT_Write(uint32_t channel, const void *pData, uint32_t len) {
    if (channel >= SEGGER_RTT_MAX_NUM_UP_BUFFERS)
        return 0;

    SEGGER_RTT_BUFFER_UP *pBuf = &s_rtt_cb.aUp[channel];
    const char *pSrc = (const char *)pData;
    uint32_t remaining = len;
    uint32_t wrOff = pBuf->WrOff;
    uint32_t size = pBuf->SizeOfBuffer;

    while (remaining > 0) {
        uint32_t avail = size - wrOff;
        if (avail > remaining)
            avail = remaining;
        memcpy(pBuf->pBuffer + wrOff, pSrc, avail);
        pSrc += avail;
        wrOff += avail;
        remaining -= avail;
        if (wrOff >= size)
            wrOff = 0;
    }
    pBuf->WrOff = wrOff;
    return len;
}
