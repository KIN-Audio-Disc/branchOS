/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef AP510_CREATIVE_RUNTIME_H
#define AP510_CREATIVE_RUNTIME_H

#include <stdbool.h>

#include "native_mailbox.h"

bool creative_runtime_start(void);
native_mailbox_t *creative_runtime_native_mailbox(void);

#endif
