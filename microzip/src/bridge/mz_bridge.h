/* Host-driven ASR bridge: microphone audio in over J-Link RTT, transcript and
 * timing out.
 *
 * This is the end-to-end target test. It deliberately does not use the
 * creative runtime's FreeRTOS tasks: the ASR path is a poll loop over an RTT
 * ring, so running it bare-metal keeps the measurement free of scheduler
 * jitter and lets --gc-sections drop the display/WASM/BLE statics that would
 * otherwise leave no SRAM for the model state.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Never returns. Streams PCM from the host, emits transcript lines and a
 * real-time factor derived from the DWT cycle counter. */
void mz_bridge_run(void);
