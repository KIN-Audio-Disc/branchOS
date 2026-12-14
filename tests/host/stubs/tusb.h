/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Minimal TinyUSB CDC surface for the host poll-accessor test.
 *
 * src/usb_cdc.c is the real source under test; it only needs these five
 * device-class calls and the line-coding type. The fakes live in
 * system_task_poll_stubs.c, so no TinyUSB device stack or USB hardware enters
 * the host binary.
 */
#ifndef AP510_HOST_TEST_TUSB_H
#define AP510_HOST_TEST_TUSB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Mirrors CFG_TUD_CDC_RX_BUFSIZE in src/usb/tusb_config.h:73. */
#define HOST_CDC_FIFO_BYTES 512U

typedef struct host_cdc_line_coding host_cdc_line_coding_t;
typedef host_cdc_line_coding_t cdc_line_coding_t;

bool tud_cdc_connected(void);
uint32_t tud_cdc_available(void);
uint32_t tud_cdc_read(void *buffer, uint32_t bufsize);
uint32_t tud_cdc_write(const void *buffer, uint32_t bufsize);
uint32_t tud_cdc_write_flush(void);

#ifdef __cplusplus
}
#endif

#endif /* AP510_HOST_TEST_TUSB_H */
