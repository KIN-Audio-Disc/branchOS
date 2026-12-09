/* arachnid.h — the logging leg: a bounded, sequence-ordered record ring.
 *
 * The ring has one consumer and multiple producer contexts, including ISRs:
 * producers claim a sequence with one atomic fetch_add, CAS-reserve the slot
 * for that sequence (only when its published record is a ring lap old), fill
 * it and publish it with release semantics. A producer overtaken after its
 * claim cannot publish a stale body into a reused slot: commit CASes its own
 * reservation away before publishing. The single consumer drains in modular
 * u32 sequence order with acquire loads. An unpublished gap stops the drain
 * without reordering; slots overwritten while the consumer lags are skipped
 * and counted as drops. No heap, no float, no clock, no vendor SDK — the RTT
 * (or any other) sink is the consumer's job, not this library's.
 *
 * ARACHNID_ENABLED is 0 by default: in that configuration ARACHNID_LOG(...)
 * evaluates no arguments and emits no code and no call. The function remains
 * in the archive so a linker's dead-stripping can drop it; enabled call sites
 * call arachnid_ring_log() directly. ARACHNID_LOG_CAPACITY is 64 by default
 * and must be a power of two, so a slot is found by masking the sequence.
 */
#ifndef ARACHNID_ARACHNID_H
#define ARACHNID_ARACHNID_H

#include <stdatomic.h>
#include <stdint.h>

#ifndef ARACHNID_ENABLED
#define ARACHNID_ENABLED 0
#endif

#ifndef ARACHNID_LOG_CAPACITY
#define ARACHNID_LOG_CAPACITY 64u
#endif

#if ARACHNID_LOG_CAPACITY < 2u || \
    (ARACHNID_LOG_CAPACITY & (ARACHNID_LOG_CAPACITY - 1u)) != 0u
#error "ARACHNID_LOG_CAPACITY must be a power of two >= 2"
#endif

/* Fixed-size wire vocabulary: no pointers, no timestamps, no float. */
typedef struct {
  uint32_t seq;     /* monotonic, starting at 1 */
  uint16_t module;  /* caller's module id */
  uint8_t level;
  uint8_t code;
  uint32_t arg0;
  uint32_t arg1;
} arachnid_record_t;

_Static_assert(sizeof(arachnid_record_t) == 16,
               "arachnid_record_t must be a fixed 16 bytes");

typedef struct {
  _Atomic uint32_t reserved; /* owning claim's sequence; 0 when free */
  _Atomic uint32_t seq;      /* 0 until the producer publishes the slot */
  arachnid_record_t record;
} arachnid_slot_t;

typedef struct {
  arachnid_slot_t slots[ARACHNID_LOG_CAPACITY];
  _Atomic uint32_t next_seq; /* claimed by producers with fetch_add */
  _Atomic uint32_t drops;    /* records skipped by the consumer */
  uint32_t drain_seq;        /* private to the single consumer */
} arachnid_ring_t;

/* Reset every slot and counter; call once before any producer or consumer. */
void arachnid_ring_init(arachnid_ring_t *ring);

/* Claim the next sequence and return its writable record. The slot is
 * reserved by a CAS while its published record is at least one ring lap old;
 * an overtaken claim is left unreserved and its commit is a no-op. The
 * returned pointer is only valid until commit; finish all fields first. */
arachnid_record_t *arachnid_ring_claim(arachnid_ring_t *ring,
                                       uint32_t *seq_out);

/* Publish a claimed slot with release semantics only if its reservation is
 * still ours: its record is then visible in sequence order. A stale claim
 * that lost its slot publishes nothing. */
void arachnid_ring_commit(arachnid_ring_t *ring, uint32_t seq);

/* Copy the next in-order record to *out and return 1; return 0 without
 * touching *out when the next sequence is unpublished. Overwritten slots are
 * skipped and counted in the drop counter. Only one consumer may call this. */
int arachnid_ring_drain(arachnid_ring_t *ring, arachnid_record_t *out);

uint32_t arachnid_ring_drops(const arachnid_ring_t *ring);

/* The function behind ARACHNID_LOG: claim, fill, commit. Never call it
 * directly from an off-build call site; the macro is the switch. */
void arachnid_ring_log(arachnid_ring_t *ring, uint16_t module, uint8_t level,
                       uint8_t code, uint32_t arg0, uint32_t arg1);

#if ARACHNID_ENABLED
#define ARACHNID_LOG(ring_, module_, level_, code_, arg0_, arg1_)            \
  arachnid_ring_log((ring_), (module_), (level_), (code_), (arg0_), (arg1_))
#else
#define ARACHNID_LOG(...) ((void)0)
#endif

#endif /* ARACHNID_ARACHNID_H */
