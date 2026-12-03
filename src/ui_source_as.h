/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * ui_source_as.h — the adopted-guest UI source behind src/ui_source.h.
 *
 * The native leafOS core is the only renderer; the pinned v4 creative guest
 * (src/creative_guest.c) draws into that core through the "leafos" doors. This
 * header exists so a diagnostic caller can name the one core this source owns
 * without reaching into the source file's statics.
 */
#ifndef AP510_UI_SOURCE_AS_H
#define AP510_UI_SOURCE_AS_H

struct lk_core;

/* NULL before ui_source_init() succeeds, the one core afterwards. */
struct lk_core *ui_source_as_core(void);

#endif /* AP510_UI_SOURCE_AS_H */
