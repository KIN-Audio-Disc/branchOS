/**
 * @file nt_alloc_hook.h
 * @brief Counting allocator for nautilus's "no heap in the gesture path" gate.
 *
 * nt_gesture.h claims "No float, no libm, no heap, no globals". Review and a
 * grep can check the source text; this turns the heap half into a gate.
 * nt_alloc_hook.c counts every malloc/calloc/realloc/free the process makes,
 * and test_gesture_no_alloc.c asserts the count is zero across a full gesture
 * script.
 *
 * One mechanism: strong malloc/calloc/realloc/free definitions in the test
 * binary, forwarding to the real allocator (malloc zones on Apple, __libc_*
 * on glibc). The library is linked STATICALLY, so its calls resolve to these
 * definitions at link time. nt_alloc_hook_mechanism() reports which one is
 * live and the test prints it, because a broken hook would make a zero count
 * prove nothing.
 *
 * The counter is a plain global: the test is single-threaded by design.
 */

#ifndef NAUTILUS_TEST_NT_ALLOC_HOOK_H
#define NAUTILUS_TEST_NT_ALLOC_HOOK_H

#include <stddef.h>

/* Which mechanism is compiled in, for the transcript. */
const char *nta_alloc_hook_mechanism(void);

/* 1 = the mechanism is available on this platform/libc; 0 = the test must
 * SKIP loudly rather than pass vacuously. */
int nta_alloc_hook_available(void);

/* Install the hook (idempotent). */
void nta_alloc_hook_install(void);

/* Counting gate: allocations are only counted while enabled, so the test can
 * ignore the harness's own noise. */
void nta_alloc_hook_enable(int on);
int nta_alloc_hook_enabled(void);

/* Reset the counters (and the byte accounting). */
void nta_alloc_hook_reset(void);

/* Counts accumulated while enabled. */
size_t nta_alloc_hook_allocs(void); /* malloc + calloc + realloc calls */
size_t nta_alloc_hook_frees(void);
size_t nta_alloc_hook_live(void);       /* allocs - frees */
size_t nta_alloc_hook_bytes_live(void); /* net bytes still held */

#endif /* NAUTILUS_TEST_NT_ALLOC_HOOK_H */
