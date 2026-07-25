/* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception */
#ifndef AP510_WAMR_PLATFORM_INTERNAL_H
#define AP510_WAMR_PLATFORM_INTERNAL_H

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#define BH_PLATFORM_AP510
#define BH_APPLET_PRESERVED_STACK_SIZE (2 * BH_KB)
#define BH_THREAD_DEFAULT_PRIORITY 3

typedef TaskHandle_t korp_tid;
typedef TaskHandle_t korp_thread;
typedef SemaphoreHandle_t korp_mutex;
typedef SemaphoreHandle_t korp_cond;
typedef SemaphoreHandle_t korp_rwlock;
typedef SemaphoreHandle_t korp_sem;

struct os_thread_wait_node;
typedef struct os_thread_wait_node *os_thread_wait_list;

typedef int os_file_handle;
typedef void *os_dir_stream;
typedef int os_raw_file_handle;

static inline os_file_handle os_get_invalid_handle(void) {
    return -1;
}

static inline int os_getpagesize(void) {
    return 1024;
}

#endif
