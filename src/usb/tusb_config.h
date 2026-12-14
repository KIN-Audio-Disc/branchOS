/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * TinyUSB configuration for the ONE image: the composite board descriptors
 * expose MSC (the eMMC partition) and CDC-ACM (the KIN control line protocol).
 * Both classes were already declared here; integration 1 compiles the stack
 * unconditionally so CDC is always available.
 *
 * The old `_TUSB_CONFIG_H_` guard is a reserved identifier that clang-tidy now
 * sees in this image; same guard, non-reserved spelling, no config byte changed.
 */
#ifndef TUSB_CONFIG_H
#define TUSB_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CFG_TUSB_MCU OPT_MCU_APOLLO5
#define CFG_TUSB_OS OPT_OS_NONE

/*
 * Device only, and high speed: the Apollo510 USB controller is a high-speed
 * peripheral, and at 480 Mbit a 7.8 GB volume is browsable rather than painful.
 */
#define CFG_TUSB_RHPORT0_MODE (OPT_MODE_DEVICE | OPT_MODE_HIGH_SPEED)

/*
 * The Ambiq DCD reads these two directly rather than deriving them from
 * CFG_TUSB_RHPORT0_MODE above.
 *
 * Leaving BOARD_DEVICE_RHPORT_SPEED undefined is not benign: dcd_init()
 * switches on the requested speed and its #if chain compares this symbol
 * against OPT_MODE_HIGH_SPEED / OPT_MODE_FULL_SPEED. An undefined macro is 0 in
 * a preprocessor comparison, so neither arm matches, the default `return false`
 * is compiled in, and dcd_init fails before it ever touches the USB HAL - which
 * looks exactly like a dead controller.
 */
#define BOARD_DEVICE_RHPORT_NUM 0
#define BOARD_DEVICE_RHPORT_SPEED OPT_MODE_HIGH_SPEED

/*
 * USB DMA reaches these buffers, so they must live in SSRAM rather than TCM,
 * and on a cache-line boundary. Our linker script places `.shared` at
 * SSRAM_BASEADDR (0x20080000), which is also exactly the threshold
 * emmc_store's cache maintenance keys off - so a buffer that USB DMA fills is
 * one the card driver will correctly clean and invalidate.
 */
#define CFG_TUSB_MEM_SECTION __attribute__((section(".shared")))
#define CFG_TUSB_MEM_ALIGN __attribute__((aligned(32)))

#define CFG_TUD_ENDPOINT0_SIZE 64

#define CFG_TUD_MSC 1
#define CFG_TUD_CDC 1
#define CFG_TUD_HID 0
#define CFG_TUD_MIDI 0
#define CFG_TUD_VENDOR 0
#define CFG_TUD_AUDIO 0

/*
 * MSC endpoint buffer needs to match the high-speed max packet size (512).
 * The CDC configuration descriptor also uses wMaxPacketSize=512 for the
 * data endpoints when running at high speed; _prep_out_transaction() in
 * TinyUSB's CDC driver checks tu_fifo_remaining(&rx_ff) >= rx_mps before
 * preparing a bulk OUT transfer, so both the endpoint buffer and the RX
 * FIFO must be at least 512 bytes or the device never receives CDC data.
 */
#define CFG_TUD_MSC_EP_BUFSIZE 512
#define CFG_TUD_CDC_EP_BUFSIZE 512
#define CFG_TUD_CDC_RX_BUFSIZE 512
#define CFG_TUD_CDC_TX_BUFSIZE 512

#ifdef __cplusplus
}
#endif

#endif
