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

/*
 * Step 7: the scheduled image has no scheduler and no RTOS handle types.
 * WAMR is driven from one RTIC hardware task, so thread and lock identities
 * are single-owner tokens, not OS objects. The implementations live in
 * wamr_platform.c and are deliberately no-ops: there is no second thread to
 * block or to signal.
 */
#define BH_PLATFORM_AP510
#define BH_APPLET_PRESERVED_STACK_SIZE (2 * BH_KB)
#define BH_THREAD_DEFAULT_PRIORITY 3

typedef void *korp_tid;
typedef void *korp_thread;
typedef uint32_t korp_mutex;
typedef uint32_t korp_cond;
typedef uint32_t korp_rwlock;
typedef uint32_t korp_sem;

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
