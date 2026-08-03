/* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception */
#include "platform_api_extension.h"
#include "platform_api_vmcore.h"
#include <string.h>

int bh_platform_init(void) {
    return BHT_OK;
}

void bh_platform_destroy(void) {
}

void *os_malloc(unsigned size) {
    return pvPortMalloc((size_t)size);
}

void *os_realloc(void *ptr, unsigned size) {
    void *new_ptr = pvPortMalloc((size_t)size);
    if (new_ptr != NULL && ptr != NULL) {
        memcpy(new_ptr, ptr, size);
        vPortFree(ptr);
    }
    return new_ptr;
}

void os_free(void *ptr) {
    vPortFree(ptr);
}

int os_dumps_proc_mem_info(char *out, unsigned int size) {
    (void)out;
    (void)size;
    return BHT_ERROR;
}

int os_printf(const char *format, ...) {
    va_list args;
    va_start(args, format);
    const int result = vprintf(format, args);
    va_end(args);
    return result;
}

int os_vprintf(const char *format, va_list args) {
    return vprintf(format, args);
}

uint64 os_time_get_boot_us(void) {
    return ((uint64)xTaskGetTickCount() * 1000000ULL) / configTICK_RATE_HZ;
}

uint64 os_time_thread_cputime_us(void) {
    return os_time_get_boot_us();
}

korp_tid os_self_thread(void) {
    return xTaskGetCurrentTaskHandle();
}

uint8 *os_thread_get_stack_boundary(void) {
    return NULL;
}

void os_thread_jit_write_protect_np(bool enabled) {
    (void)enabled;
}

int os_mutex_init(korp_mutex *mutex) {
    *mutex = xSemaphoreCreateMutex();
    return *mutex != NULL ? BHT_OK : BHT_ERROR;
}

int os_mutex_destroy(korp_mutex *mutex) {
    if (*mutex != NULL) {
        vSemaphoreDelete(*mutex);
        *mutex = NULL;
    }
    return BHT_OK;
}

int os_mutex_lock(korp_mutex *mutex) {
    return xSemaphoreTake(*mutex, portMAX_DELAY) == pdTRUE ? BHT_OK : BHT_ERROR;
}

int os_mutex_unlock(korp_mutex *mutex) {
    return xSemaphoreGive(*mutex) == pdTRUE ? BHT_OK : BHT_ERROR;
}

int os_recursive_mutex_init(korp_mutex *mutex) {
    *mutex = xSemaphoreCreateRecursiveMutex();
    return *mutex != NULL ? BHT_OK : BHT_ERROR;
}

int os_usleep(uint32 usec) {
    const TickType_t ticks = pdMS_TO_TICKS((usec + 999U) / 1000U);
    vTaskDelay(ticks == 0 ? 1 : ticks);
    return BHT_OK;
}

void *os_mmap(void *hint, size_t size, int prot, int flags, os_file_handle file) {
    (void)hint;
    (void)prot;
    (void)flags;
    (void)file;
    void *memory = pvPortMalloc(size);
    if (memory != NULL) {
        memset(memory, 0, size);
    }
    return memory;
}

void *os_mremap(void *old_addr, size_t old_size, size_t new_size) {
    return os_mremap_slow(old_addr, old_size, new_size);
}

void os_munmap(void *addr, size_t size) {
    (void)size;
    vPortFree(addr);
}

int os_mprotect(void *addr, size_t size, int prot) {
    (void)addr;
    (void)size;
    (void)prot;
    return BHT_OK;
}

void os_dcache_flush(void) {
}

void os_icache_flush(void *start, size_t len) {
    (void)start;
    (void)len;
}
