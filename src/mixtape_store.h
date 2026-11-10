/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_MIXTAPE_STORE_H
#define AP510_MIXTAPE_STORE_H

#include "mixtape.h"

/*
 * The FatFs-backed io binding (src/mixtape_store_fatfs.c). Compiled into the
 * firmware target only; host tests provide their own in-memory fake instead
 * and never reference this symbol.
 */
const mixtape_io_t *mixtape_store_fatfs_io(void);

#endif
