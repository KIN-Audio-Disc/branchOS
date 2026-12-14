/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host no-op implementation of the KDP stream lock.
 *
 * kdp_stream.c serialises every shared-state transition through
 * src/kdp_lock.c — a bare-metal PRIMASK critical section on the device, a
 * pthread mutex in the threaded host tests (KDP_LOCK_PTHREAD). The miniBLE
 * host suite (test_miniBLE) is single-threaded and needs no real lock, so it
 * provides the same three symbols as no-ops instead of compiling
 * src/kdp_lock.c; the type and signatures still come from the real header
 * so the stub can never drift from the API the stream actually uses.
 */
#ifndef AP510_KDP_LOCK_STUB_H
#define AP510_KDP_LOCK_STUB_H

#include "kdp_lock.h"

#endif /* AP510_KDP_LOCK_STUB_H */
