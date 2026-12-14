/* SPDX-License-Identifier: BSD-3-Clause */
/* Counting fakes for the host proof of src/system_tasks.c's two bounded
 * transport poll accessors. Declared here so a test can read the counts
 * without reaching into the stub's file-static state. */
#ifndef AP510_HOST_SYSTEM_TASK_POLL_STUBS_H
#define AP510_HOST_SYSTEM_TASK_POLL_STUBS_H

#include <stdint.h>

void test_poll_fakes_reset(void);
uint32_t test_mini_ble_poll_calls(void);
uint32_t test_ble_mini_host_poll_calls(void);
uint32_t test_usb_cdc_task_calls(void);
uint32_t test_cdc_available_calls(void);
uint32_t test_cdc_read_calls(void);
uint32_t test_cdc_bytes_read(void);
uint32_t test_cdc_max_read(void);
void test_cdc_fifo_fill(uint32_t bytes);

#endif /* AP510_HOST_SYSTEM_TASK_POLL_STUBS_H */
