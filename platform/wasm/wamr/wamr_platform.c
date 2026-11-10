/* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception */
#include "platform_api_extension.h"
#include "platform_api_vmcore.h"
#include <string.h>

#include "nsx_mem.h"

/*
 * Apollo510L WAMR platform layer.
 *
 * Memory model: WAMR's runtime metadata (module, instance, exec env) lives in
 * the 224 KiB WAMR pool configured in wasm_engine.c. Linear memory — the WASM
 * sandbox's heap — is requested through os_mmap()/os_munmap()/os_mremap().
 * On a no-malloc firmware those calls must NOT land on the FreeRTOS heap:
 * heap_4 fragments and a multi-page module (the starter sketch declares 2
 * pages = 128 KiB) cannot find one contiguous block, which trips
 * vApplicationMallocFailedHook and hangs the reload. Instead we serve linear
 * memory from a dedicated static arena in SHARED_SRAM (deterministic, no
 * heap dependency).
 *
 * Two instances can be alive during a hot reload (the new one is created
 * before the old one is destroyed), so the arena must hold 2x the largest
 * sketch's linear memory. 512 KiB covers two 256 KiB instances.
 */
#define WASM_LINEAR_ARENA_BYTES (512U * 1024U)
#define WASM_ARENA_MAGIC 0xA11AC0DEU
#define WASM_ARENA_ALIGN 8U

static NSX_MEM_SRAM_BSS _Alignas(8) uint8_t g_wasm_linear_arena[WASM_LINEAR_ARENA_BYTES];

typedef struct wasm_arena_block {
    uint32_t magic; /* WASM_ARENA_MAGIC for allocated blocks, 0 for free */
    uint32_t size;  /* usable bytes (excluding this header) */
    struct wasm_arena_block *next; /* free-list link (free blocks only) */
    uint32_t pad;                  /* keep sizeof a multiple of 8 so payloads
                                      stay 8-aligned (WAMR requires 8-aligned
                                      linear memory and app-heap pool) */
} wasm_arena_block_t;

/* First-fit free list, ascending by address. All addresses are in the arena. */
static wasm_arena_block_t *s_arena_free_list;
static bool s_arena_initialized;

static void arena_init(void) {
    if (s_arena_initialized) {
        return;
    }
    /* The arena array is _Alignas(8) and its address is page-ish aligned from
     * the linker; make the first header's payload 8-aligned regardless. */
    uintptr_t base = (uintptr_t)g_wasm_linear_arena;
    uintptr_t aligned = (base + (WASM_ARENA_ALIGN - 1U)) & ~(uintptr_t)(WASM_ARENA_ALIGN - 1U);
    uintptr_t end = base + WASM_LINEAR_ARENA_BYTES;
    size_t usable = (size_t)(end - aligned - sizeof(wasm_arena_block_t));
    wasm_arena_block_t *first = (wasm_arena_block_t *)aligned;
    first->magic = 0U;
    first->size = (uint32_t)usable;
    first->next = NULL;
    s_arena_free_list = first;
    s_arena_initialized = true;
}

static void arena_coalesce(void) {
    /* Single pass over the free list merging adjacent free blocks. */
    wasm_arena_block_t *cur = s_arena_free_list;
    while (cur != NULL && cur->next != NULL) {
        uint8_t *cur_end = (uint8_t *)cur + sizeof(wasm_arena_block_t) + cur->size;
        if ((uint8_t *)cur->next == cur_end) {
            cur->size += sizeof(wasm_arena_block_t) + cur->next->size;
            cur->next = cur->next->next;
            continue; /* re-test the same cur against its new next */
        }
        cur = cur->next;
    }
}

static void *arena_alloc(size_t size) {
    arena_init();
    size_t usable = (size + (WASM_ARENA_ALIGN - 1U)) & ~(size_t)(WASM_ARENA_ALIGN - 1U);

    wasm_arena_block_t *prev = NULL;
    wasm_arena_block_t *cur = s_arena_free_list;
    while (cur != NULL) {
        if (cur->size >= usable) {
            if (cur->size >= usable + sizeof(wasm_arena_block_t) + WASM_ARENA_ALIGN) {
                /* Split: carve `usable` off the front, keep the rest free. */
                wasm_arena_block_t *split =
                    (wasm_arena_block_t *)((uint8_t *)cur + sizeof(wasm_arena_block_t) + usable);
                split->magic = 0U;
                split->size = cur->size - usable - sizeof(wasm_arena_block_t);
                split->next = cur->next;
                cur->size = (uint32_t)usable;
                cur->next = split;
            }
            /* Unlink cur from the free list. */
            if (prev != NULL) {
                prev->next = cur->next;
            } else {
                s_arena_free_list = cur->next;
            }
            cur->magic = WASM_ARENA_MAGIC;
            memset((uint8_t *)cur + sizeof(wasm_arena_block_t), 0, cur->size);
            return (uint8_t *)cur + sizeof(wasm_arena_block_t);
        }
        prev = cur;
        cur = cur->next;
    }
    return NULL; /* arena exhausted */
}

static void arena_free(void *ptr) {
    if (ptr == NULL) {
        return;
    }
    wasm_arena_block_t *block =
        (wasm_arena_block_t *)((uint8_t *)ptr - sizeof(wasm_arena_block_t));
    if (block->magic != WASM_ARENA_MAGIC) {
        return; /* not ours; ignore */
    }
    block->magic = 0U;
    /* Insert sorted by address so coalescing stays simple. */
    wasm_arena_block_t *prev = NULL;
    wasm_arena_block_t *cur = s_arena_free_list;
    while (cur != NULL && (uint8_t *)cur < (uint8_t *)block) {
        prev = cur;
        cur = cur->next;
    }
    block->next = cur;
    if (prev != NULL) {
        prev->next = block;
    } else {
        s_arena_free_list = block;
    }
    arena_coalesce();
}

static void *arena_resize(void *old_ptr, size_t old_size, size_t new_size) {
    (void)old_size; /* we do not shrink; grow via alloc+copy+free */
    void *new_ptr = arena_alloc(new_size);
    if (new_ptr != NULL) {
        memcpy(new_ptr, old_ptr, old_size);
        arena_free(old_ptr);
    }
    return new_ptr;
}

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

/*
 * WASM linear memory comes from the static arena, NOT the FreeRTOS heap.
 * See the file comment for why. The WAMR runtime is single-threaded (the
 * display task drives reload), so no locking is needed around the free list.
 */
void *os_mmap(void *hint, size_t size, int prot, int flags, os_file_handle file) {
    (void)hint;
    (void)prot;
    (void)flags;
    (void)file;
    return arena_alloc(size);
}

void *os_mremap(void *old_addr, size_t old_size, size_t new_size) {
    return arena_resize(old_addr, old_size, new_size);
}

void os_munmap(void *addr, size_t size) {
    (void)size;
    arena_free(addr);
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
