/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * NemaGFX allocator for the scheduled, RTIC-only image.
 *
 * Authority: nsx-core's bounded newlib heap. CMakeLists.txt compiles
 * modules/nsx-ambiq-sdk/modules/nsx-core/src/sbrk.c directly into the
 * executable; that _sbrk honours __HeapBase / __HeapLimit from the Apollo510L
 * linker script (modules/nsx-ambiq-sdk/modules/nsx-core/src/apollo510L/gcc/
 * linker_script_sbl.ld:123-142). The BLE compatibility image already uses the
 * same heap for libmetal allocation
 * (ports/miniBLE/libmetal_baremetal/libmetal/lib/alloc.h). There is no
 * scheduler heap and no allocator in the Rust half; this is a C-side heap
 * with a named owner, not an unproven newlib malloc.
 */
#ifndef AP510_NEMA_CUSTOM_MALLOC_H
#define AP510_NEMA_CUSTOM_MALLOC_H

#include <stdlib.h>

#define NEMA_CUSTOM_MALLOC(pool, size) ((void)(pool), malloc(size))
#define NEMA_CUSTOM_FREE(pointer) free(pointer)

#endif
