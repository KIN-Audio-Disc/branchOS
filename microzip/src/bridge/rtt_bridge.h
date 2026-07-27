/* Minimal SEGGER-RTT-compatible host bridge.
 *
 * Implements the target half of the RTT protocol directly rather than
 * vendoring SEGGER's sources: the control block is a documented, stable
 * structure that J-Link locates in RAM, and the ring semantics are ~80 lines.
 * That keeps the bridge free of third-party licensing and makes the buffer
 * sizing explicit, which matters because the audio down-channel is the one
 * place a stall becomes a dropped 10 ms hop.
 *
 * Channels:
 *   up[0]   "mztxt"  target -> host, newline-terminated ASCII messages
 *   down[0] "mzpcm"  host -> target, raw int16 LE PCM, 16 kHz mono
 *   down[1] "mzctl"  host -> target, one-byte commands (see mz_rtt_cmd_t)
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MZ_RTT_UP_BYTES 4096
#define MZ_RTT_PCM_BYTES 32768 /* 1.0 s of 16 kHz mono -- absorbs host bursts */
#define MZ_RTT_CTL_BYTES 64

typedef enum
{
    MZ_CMD_RESET = 'R',  /* start a new note */
    MZ_CMD_STATS = 'S',  /* emit a stats line */
    MZ_CMD_FLUSH = 'F',  /* force an endpoint and emit the final text */
    MZ_CMD_CALIB = 'C',  /* measure the core clock and report it */
} mz_rtt_cmd_t;

void mz_rtt_init(void);

/* Address of the RTT control block. The host resolves the `_mz_rtt_cb` symbol
 * from the ELF and hands the same address to J-Link, which is more reliable
 * than letting J-Link scan RAM for the ID string. */
const void *mz_rtt_control_block(void);

/* Bytes available from the host on the PCM channel. */
uint32_t mz_rtt_pcm_available(void);

/* Read up to `max` bytes of PCM. Returns bytes read. */
uint32_t mz_rtt_pcm_read(void *dst, uint32_t max);

/* Read one control byte; returns false when none is pending. */
bool mz_rtt_ctl_read(uint8_t *cmd);

/* Write a message to the host. Never blocks: if the host is not draining,
 * the message is dropped and the drop counted rather than stalling audio. */
void mz_rtt_write(const char *text, uint32_t len);
void mz_rtt_print(const char *text);
uint32_t mz_rtt_dropped_messages(void);
