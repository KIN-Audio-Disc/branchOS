/* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception */
#include "platform_api_extension.h"
#include "platform_api_vmcore.h"
#include <string.h>

#include "nsx_mem.h"
/* CMSIS/Apollo510L device header for the bare-metal DWT tick; brought in by
 * nsx::ambiq_hal in cmake/WAMR.cmake. */
#include "am_mcu_apollo.h"

/*
 * Apollo510L WAMR platform layer (step 7: no scheduler in this image).
 *
 * Memory model: WAMR's runtime metadata (module, instance, exec env) lives in
 * the 224 KiB WAMR pool configured in wasm_engine.c. Linear memory — the WASM
 * sandbox's heap — is requested through os_mmap()/os_munmap()/os_mremap().
 * It is served from a dedicated static arena in SHARED_SRAM so a multi-page
 * module still gets contiguous pages deterministically, with no dependency on
 * a general allocator for the WASM linear memory.
 *
 * The general allocator for runtime metadata has a named authority too:
 * nsx-core's bounded newlib heap (modules/nsx-ambiq-sdk/modules/nsx-core/
 * src/sbrk.c with __HeapBase/__HeapLimit from the Apollo510L linker script),
 * compiled directly into the executable by CMakeLists.txt. No Rust half
 * allocator and no scheduler heap are involved.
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

/* Telemetry only: bytes of the arena committed by live blocks (header plus
 * payload), and the high water of that value. The allocator never reads them.
 * Both are uint32_t, bounded by WASM_LINEAR_ARENA_BYTES, so the saturating
 * updates below cannot overflow. */
static uint32_t s_arena_committed_bytes;
static uint32_t s_arena_high_water_bytes;

/* Named queries for host/call-site inspection; no new public header is needed. */
uint32_t wasm_arena_committed_bytes(void) {
    return s_arena_committed_bytes;
}

uint32_t wasm_arena_high_water_bytes(void) {
    return s_arena_high_water_bytes;
}

static void arena_init(void) {
    if (s_arena_initialized) {
        return;
    }
    s_arena_committed_bytes = 0U;
    s_arena_high_water_bytes = 0U;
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
            uint32_t footprint = (uint32_t)(sizeof(wasm_arena_block_t) + cur->size);
            if (footprint > WASM_LINEAR_ARENA_BYTES - s_arena_committed_bytes) {
                s_arena_committed_bytes = WASM_LINEAR_ARENA_BYTES;
            } else {
                s_arena_committed_bytes += footprint;
            }
            if (s_arena_committed_bytes >= s_arena_high_water_bytes) {
                s_arena_high_water_bytes = s_arena_committed_bytes;
            }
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
    uint32_t footprint = (uint32_t)(sizeof(wasm_arena_block_t) + block->size);
    if (footprint > s_arena_committed_bytes) {
        s_arena_committed_bytes = 0U;
    } else {
        s_arena_committed_bytes -= footprint;
    }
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

/* Bounded nsx-core newlib heap (see the file comment). newlib's realloc uses
 * the same bounded _sbrk, so no second allocator is introduced here. */
void *os_malloc(unsigned size) {
    return malloc((size_t)size);
}

void *os_realloc(void *ptr, unsigned size) {
    return realloc(ptr, (size_t)size);
}

void os_free(void *ptr) {
    free(ptr);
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

/* Bare-metal time authority: the CMSIS/DWT cycle counter, the same source
 * the BLE compatibility image uses for ap510_baremetal_tick_ms. There is no
 * scheduler tick in this image. */
static uint64_t wamr_dwt_us(void) {
    static bool s_dwt_ready;
    if (!s_dwt_ready) {
        CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
        DWT->CYCCNT = 0U;
        DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
        s_dwt_ready = true;
    }
    return (uint64_t)DWT->CYCCNT / (uint64_t)(SystemCoreClock / 1000000U);
}

uint64 os_time_get_boot_us(void) {
    return wamr_dwt_us();
}

uint64 os_time_thread_cputime_us(void) {
    return os_time_get_boot_us();
}

/* One cooperative owner: the RTIC UI hardware task. The token is an address,
 * never a scheduler handle; no thread is created or enumerated. */
korp_tid os_self_thread(void) {
    static char s_wamr_owner;
    return &s_wamr_owner;
}

uint8 *os_thread_get_stack_boundary(void) {
    return NULL;
}

void os_thread_jit_write_protect_np(bool enabled) {
    (void)enabled;
}

/* Step 7: WAMR runs in one cooperative RTIC hardware task. A mutex is a
 * ready-token, not a blocking object; lock/unlock are no-ops because there is
 * no second thread to contend with. This is honest about the absence of a
 * scheduler, not a hidden reimplementation of one. */
#define WAMR_LOCK_READY 0xA11AU

int os_mutex_init(korp_mutex *mutex) {
    *mutex = WAMR_LOCK_READY;
    return BHT_OK;
}

int os_mutex_destroy(korp_mutex *mutex) {
    *mutex = 0U;
    return BHT_OK;
}

int os_mutex_lock(korp_mutex *mutex) {
    (void)mutex;
    return BHT_OK;
}

int os_mutex_unlock(korp_mutex *mutex) {
    (void)mutex;
    return BHT_OK;
}

int os_recursive_mutex_init(korp_mutex *mutex) {
    return os_mutex_init(mutex);
}

int os_usleep(uint32 usec) {
    const uint64_t start = wamr_dwt_us();
    while ((wamr_dwt_us() - start) < (uint64_t)usec) {
        /* No scheduler to yield to: the DWT counter is the delay. */
    }
    return BHT_OK;
}

/*
 * WASM linear memory comes from the static arena, not from the general heap.
 * See the file comment for why. The WAMR runtime is single-threaded (the RTIC
 * UI hardware task drives reload), so no locking is needed around the free
 * list.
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
