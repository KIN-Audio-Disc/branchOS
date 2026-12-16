/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Repo-owned bare-metal libmetal system layer and include prelude.
 *
 * This header is force-included (-include) into the ap510_ble_transport
 * sources. It defines the upstream generic-header guards BEFORE the vendored
 * libmetal .c files can include their own copies: quoted includes inside
 * those files resolve to the vendored libmetal/lib directory first, so an
 * -I order alone cannot keep the legacy scheduler system-port tails out. Our
 * shadows use AP510_BAREMETAL_* guards and are included by path below.
 *
 * Nothing here edits a pinned tree. The generic OpenAMP/libmetal sources are
 * compiled as they ship; the system hooks they need are implemented in
 * ports/miniBLE/libmetal_baremetal.c.
 */
#ifndef AP510_BAREMETAL_METAL_SYS_H
#define AP510_BAREMETAL_METAL_SYS_H

#include <stddef.h>
#include <stdint.h>

#include <libmetal/lib/log.h>
#include <libmetal/lib/metal_list.h>

#define METAL_INTERNAL

typedef unsigned long metal_phys_addr_t;
typedef int metal_irq_t;

#define METAL_BAD_OFFSET ((unsigned long)-1)
#define METAL_BAD_PHYS   ((metal_phys_addr_t)-1)
#define METAL_BAD_VA     ((void *)-1)
#define METAL_BAD_IRQ    ((metal_irq_t)-1)

#ifndef METAL_MAX_DEVICE_REGIONS
#define METAL_MAX_DEVICE_REGIONS 1
#endif

struct metal_init_params {
    metal_log_handler log_handler;
    enum metal_log_level log_level;
};

struct metal_common_state {
    int ref_count;
    enum metal_log_level log_level;
    metal_log_handler log_handler;
    struct metal_list bus_list;
    struct metal_list generic_shmem_list;
    struct metal_list generic_device_list;
};

struct metal_io_region;

struct metal_state {
    struct metal_common_state common;
};

#ifndef METAL_INIT_DEFAULTS
#define METAL_INIT_DEFAULTS                                                                        \
    {                                                                                              \
        .log_handler = metal_default_log_handler, .log_level = METAL_LOG_INFO,                     \
    }
#endif

extern struct metal_state _metal;

int metal_init(const struct metal_init_params *params);
void metal_finish(void);

#ifdef METAL_INTERNAL
int metal_sys_init(const struct metal_init_params *params);
void metal_sys_finish(void);
void metal_sys_io_mem_map(struct metal_io_region *io);
void sys_irq_restore_enable(unsigned int flags);
unsigned int sys_irq_save_disable(void);
void sys_irq_enable(unsigned int vector);
void sys_irq_disable(unsigned int vector);
#endif

/* CMSIS/DWT millisecond tick used by the BLE host. */
uint32_t ap510_baremetal_tick_ms(void);

#endif /* AP510_BAREMETAL_METAL_SYS_H */

#ifndef AP510_BAREMETAL_METAL_PRELUDE_H
#define AP510_BAREMETAL_METAL_PRELUDE_H

/* Upstream generic header guards: suppress the vendored copies whose bodies
 * include the legacy scheduler system-port tails. Our shadows use different
 * guards. */
#define __METAL_ASSERT__H__     1
#define __METAL_ALLOC__H__      1
#define __METAL_CACHE__H__      1
#define __METAL_CONDITION__H__  1
#define __METAL_IO__H__         1
#define __METAL_IRQ__H__        1
#define __METAL_LOG_METAL__H__  1
#define __METAL_METAL_LOG__H__  1
#define __METAL_MQUEUE__H__     1
#define __METAL_MUTEX__H__      1
#define __METAL_SLEEP__H__      1
#define __METAL_SYS__H__        1
#define __METAL_THREAD__H__     1

#include <libmetal/lib/metal_assert.h>
#include <libmetal/lib/alloc.h>
#include <libmetal/lib/cache.h>
#include <libmetal/lib/condition.h>
#include <libmetal/lib/io.h>
#include <libmetal/lib/irq.h>
#include <libmetal/lib/log.h>
#include <libmetal/lib/mqueue.h>
#include <libmetal/lib/mutex.h>
#include <libmetal/lib/sleep.h>
#include <libmetal/lib/thread.h>

#endif /* AP510_BAREMETAL_METAL_PRELUDE_H */
