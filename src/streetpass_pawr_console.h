/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_STREETPASS_PAWR_CONSOLE_H
#define AP510_STREETPASS_PAWR_CONSOLE_H

#include "miniBLE.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Feed every miniBLE event; only PAwR events are acted on. */
void streetpass_pawr_console_event(const mini_ble_evt_t *evt);

#ifdef __cplusplus
}
#endif

#endif /* AP510_STREETPASS_PAWR_CONSOLE_H */
