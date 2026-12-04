/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Bare-metal libmetal system hooks for the miniBLE image.
 *
 * These are the functions the generic OpenAMP/libmetal sources link against.
 * They replace the vendored FreeRTOS system-port files without touching or
 * linking any of it: PRIMASK for IRQ critical sections, the HAL
 * for cache maintenance, nsx_delay_us() for sleeps, and a CMSIS/DWT tick for
 * the shared app layer's xTaskGetTickCount() call sites (remapped at compile
 * time by CMakeLists.txt).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "am_hal_cachectrl.h"
#include "am_mcu_apollo.h"
#include "nsx_core.h"

#include <libmetal/lib/device.h>
#include <libmetal/lib/io.h>
#include <libmetal/lib/irq.h>
#include <libmetal/lib/log.h>
#include <libmetal/lib/shmem.h>
#include <libmetal/lib/sys.h>
#include <libmetal/lib/utilities.h>

struct metal_state _metal;

/* ---- CMSIS IRQ helpers -------------------------------------------------- */
unsigned int sys_irq_save_disable(void) {
    const unsigned int flags = (unsigned int)__get_PRIMASK();
    __disable_irq();
    return flags;
}

void sys_irq_restore_enable(unsigned int flags) {
    if ((flags & 1U) == 0U) {
        __enable_irq();
    }
}

void sys_irq_enable(unsigned int vector) {
    (void)vector; /* The IPC mailbox IRQ is owned by the radio driver. */
}

void sys_irq_disable(unsigned int vector) {
    (void)vector;
}

unsigned int metal_irq_save_disable(void) {
    return sys_irq_save_disable();
}

void metal_irq_restore_enable(unsigned int flags) {
    sys_irq_restore_enable(flags);
}

void metal_irq_enable(unsigned int vector) {
    sys_irq_enable(vector);
}

void metal_irq_disable(unsigned int vector) {
    sys_irq_disable(vector);
}

/* ---- Cache and identity mapping ----------------------------------------- */
void metal_machine_cache_flush(void *addr, unsigned int len) {
    am_hal_cachectrl_range_t range;

    range.ui32StartAddr = (uint32_t)(uintptr_t)addr;
    range.ui32Size = (uint32_t)len;
    (void)am_hal_cachectrl_dcache_clean(&range);
}

void metal_machine_cache_invalidate(void *addr, unsigned int len) {
    am_hal_cachectrl_range_t range;

    range.ui32StartAddr = (uint32_t)(uintptr_t)addr;
    range.ui32Size = (uint32_t)len;
    (void)am_hal_cachectrl_dcache_invalidate(&range, false);
}

void *metal_machine_io_mem_map(void *va, metal_phys_addr_t pa, size_t size, unsigned int flags) {
    metal_unused(pa);
    metal_unused(size);
    metal_unused(flags);
    /* Apollo510L SRAM is identity-mapped; the radio driver sets the MPU. */
    return va;
}

void metal_sys_io_mem_map(struct metal_io_region *io) {
    unsigned long p;
    size_t psize;
    char *va = (char *)io->virt;

    psize = io->size;
    if (psize == 0U) {
        return;
    }
    if ((io->page_shift < (sizeof(size_t) * 8U)) && ((size_t)1U << io->page_shift) < psize) {
        psize = (size_t)1U << io->page_shift;
    }
    for (p = 0UL; p <= (io->size >> io->page_shift); ++p) {
        (void)metal_machine_io_mem_map(va, io->physmap[p], psize, io->mem_flags);
        va += psize;
    }
}

/* ---- Init / device / shmem ---------------------------------------------- */
int metal_sys_init(const struct metal_init_params *params) {
    (void)params;
    return metal_bus_register(&metal_generic_bus);
}

void metal_sys_finish(void) {
    metal_bus_unregister(&metal_generic_bus);
}

int metal_generic_dev_sys_open(struct metal_device *dev) {
    unsigned int i;

    for (i = 0U; i < dev->num_regions; ++i) {
        struct metal_io_region *io = &dev->regions[i];
        if (io->size == 0U) {
            break;
        }
        metal_sys_io_mem_map(io);
    }
    return 0;
}

int metal_shmem_open(const char *name, size_t size, struct metal_io_region **io) {
    return metal_shmem_open_generic(name, size, io);
}

void metal_generic_default_poll(void) {
    /* Cooperative loop: radio_mini_poll() owns the drain. */
}

/* No bare-metal waiter exists; callers never reach this on the BLE path. */
int metal_condition_wait(struct metal_condition *cv, metal_mutex_t *m) {
    (void)cv;
    (void)m;
    return -1;
}

/* ---- Millisecond tick (replaces xTaskGetTickCount in this image) -------- */
uint32_t ap510_baremetal_tick_ms(void) {
    static bool s_cyccnt_ready;

    if (!s_cyccnt_ready) {
        CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
        DWT->CYCCNT = 0U;
        DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
        s_cyccnt_ready = true;
    }
    return DWT->CYCCNT / (SystemCoreClock / 1000U);
}
