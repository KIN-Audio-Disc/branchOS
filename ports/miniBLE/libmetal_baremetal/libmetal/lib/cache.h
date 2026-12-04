/* SPDX-License-Identifier: BSD-3-Clause */
/* Bare-metal cache hooks; implemented in libmetal_baremetal.c with the HAL. */
#ifndef AP510_BAREMETAL_METAL_CACHE_H
#define AP510_BAREMETAL_METAL_CACHE_H

extern void metal_machine_cache_flush(void *addr, unsigned int len);
extern void metal_machine_cache_invalidate(void *addr, unsigned int len);

static inline void __metal_cache_flush(void *addr, unsigned int len) {
    metal_machine_cache_flush(addr, len);
}

static inline void __metal_cache_invalidate(void *addr, unsigned int len) {
    metal_machine_cache_invalidate(addr, len);
}

static inline void metal_cache_flush(void *addr, unsigned int len) {
    __metal_cache_flush(addr, len);
}

static inline void metal_cache_invalidate(void *addr, unsigned int len) {
    __metal_cache_invalidate(addr, len);
}

#endif /* AP510_BAREMETAL_METAL_CACHE_H */
