/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * ui_source_as.h — the pure-WAMR UI source behind src/ui_source.h.
 *
 * The pinned leafOS core wasm and the pinned creative guest wasm are both
 * instantiated in WAMR (src/creative_guest.c); there is no native lk_core any
 * more. This header exists so a diagnostic caller can name the one guest
 * instance this source owns without reaching into the source file's statics.
 */
#ifndef AP510_UI_SOURCE_AS_H
#define AP510_UI_SOURCE_AS_H

#include "creative_guest.h"

/* NULL before ui_source_init() succeeds, the one instance afterwards. */
creative_guest_t *ui_source_as_guest(void);

#endif /* AP510_UI_SOURCE_AS_H */
