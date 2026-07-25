/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_NEMA_CUSTOM_MALLOC_H
#define AP510_NEMA_CUSTOM_MALLOC_H

#include "FreeRTOS.h"

#define NEMA_CUSTOM_MALLOC(pool, size) ((void)(pool), pvPortMalloc(size))
#define NEMA_CUSTOM_FREE(pointer) vPortFree(pointer)

#endif
