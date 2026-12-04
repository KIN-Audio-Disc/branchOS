/* SPDX-License-Identifier: BSD-3-Clause */
/* Bare-metal libmetal allocation: the bounded NSX/newlib heap, not pvPortMalloc. */
#ifndef AP510_BAREMETAL_METAL_ALLOC_H
#define AP510_BAREMETAL_METAL_ALLOC_H

#include <stdlib.h>

static inline void *metal_allocate_memory(unsigned int size) {
    return malloc(size);
}

static inline void metal_free_memory(void *ptr) {
    free(ptr);
}

#endif /* AP510_BAREMETAL_METAL_ALLOC_H */
