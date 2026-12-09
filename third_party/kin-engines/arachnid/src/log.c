/* log.c — the freestanding logging core. One atomic claim, one release
 * publish, one acquire drain; no locks, no heap, no stdio, no clock.
 * Sequence 0 means "unpublished", so claim skips it on u32 wrap. A slot also
 * carries a reservation token: a claim that was overtaken by a later lap can
 * no longer publish its stale body into the reused slot. */
#include "arachnid/arachnid.h"

#define ARACHNID_MASK (ARACHNID_LOG_CAPACITY - 1u)
#define ARACHNID_SEQ_SIGN 0x80000000u

/* Sequence order is modular u32. `older` is reusable by `newer` only when it
 * is at least one whole ring lap behind; zero means "never published". The
 * signed half-range bound rejects a sequence from the future (or a stale
 * pre-wrap publication) instead of mistaking its huge unsigned distance for
 * an old slot. */
static int arachnid_lap_old(uint32_t newer, uint32_t older) {
  uint32_t distance;

  if (older == 0u) {
    return 1;
  }
  distance = newer - older;
  return distance >= ARACHNID_LOG_CAPACITY &&
         distance <= ARACHNID_SEQ_SIGN - 1u;
}

/* True when `a` precedes `b` on the circular u32 sequence line. */
static int arachnid_seq_before(uint32_t a, uint32_t b) {
  return ((a - b) & ARACHNID_SEQ_SIGN) != 0u;
}

void arachnid_ring_init(arachnid_ring_t *ring) {
  uint32_t i;

  atomic_init(&ring->next_seq, 0u);
  atomic_init(&ring->drops, 0u);
  ring->drain_seq = 0u;
  for (i = 0u; i < ARACHNID_LOG_CAPACITY; i++) {
    atomic_init(&ring->slots[i].reserved, 0u);
    atomic_init(&ring->slots[i].seq, 0u);
    ring->slots[i].record.seq = 0u;
    ring->slots[i].record.module = 0u;
    ring->slots[i].record.level = 0u;
    ring->slots[i].record.code = 0u;
    ring->slots[i].record.arg0 = 0u;
    ring->slots[i].record.arg1 = 0u;
  }
}

arachnid_record_t *arachnid_ring_claim(arachnid_ring_t *ring,
                                       uint32_t *seq_out) {
  uint32_t seq;
  arachnid_slot_t *slot;

  /* Multiple producers (tasks and ISRs) may claim concurrently. The only
   * shared write is this one fetch_add; each producer owns its slot until
   * commit, so no lock is needed. */
  do {
    seq = atomic_fetch_add_explicit(&ring->next_seq, 1u,
                                    memory_order_relaxed);
  } while (seq == 0u);

  slot = &ring->slots[seq & ARACHNID_MASK];
  /* Reserve the slot only while its published record is a lap old and no
   * live/in-flight reservation stands in the way. A CAS makes two producers
   * that meet at the same slot after a wrap resolve without a lock: the
   * loser's commit will no longer match its own reservation. A producer that
   * was overtaken before it could reserve abandons its body; the consumer
   * counts the unpublishable sequence as a drop. */
  {
    uint32_t attempt;
    for (attempt = 0u; attempt < ARACHNID_LOG_CAPACITY; attempt++) {
      uint32_t published =
          atomic_load_explicit(&slot->seq, memory_order_acquire);
      uint32_t held =
          atomic_load_explicit(&slot->reserved, memory_order_relaxed);

      if (!arachnid_lap_old(seq, published) ||
          !arachnid_lap_old(seq, held)) {
        break;
      }
      if (atomic_compare_exchange_weak_explicit(
              &slot->reserved, &held, seq, memory_order_acq_rel,
              memory_order_relaxed)) {
        *seq_out = seq;
        return &slot->record;
      }
    }
  }

  /* Unreserved: the caller may fill the slot, but commit refuses it. */
  *seq_out = seq;
  return &slot->record;
}

void arachnid_ring_commit(arachnid_ring_t *ring, uint32_t seq) {
  arachnid_slot_t *slot = &ring->slots[seq & ARACHNID_MASK];
  uint32_t expected = seq;
  uint32_t seen;
  uint32_t still_free;

  /* Only the producer whose reservation is still this exact sequence may
   * publish. A preempted producer that comes back after the slot was reused
   * fails this CAS and cannot overwrite the newer record's body. */
  if (!atomic_compare_exchange_strong_explicit(
          &slot->reserved, &expected, 0u, memory_order_acq_rel,
          memory_order_relaxed)) {
    return;
  }
  /* Give a competing claim of a newer lap the chance to take the slot back;
   * if it did, our sequence is dropped rather than published with a body we
   * no longer own. */
  still_free = 0u;
  if (!atomic_compare_exchange_strong_explicit(
          &slot->reserved, &still_free, 0u, memory_order_acquire,
          memory_order_relaxed)) {
    return;
  }
  seen = atomic_load_explicit(&slot->seq, memory_order_relaxed);
  if (seen != 0u && arachnid_seq_before(seq, seen)) {
    return; /* the slot has already moved past our sequence */
  }
  /* Release publishes every record field written by the producer. The CAS
   * keeps an even newer publication from being overwritten. */
  (void)atomic_compare_exchange_strong_explicit(
      &slot->seq, &seen, seq, memory_order_release, memory_order_relaxed);
}

int arachnid_ring_drain(arachnid_ring_t *ring, arachnid_record_t *out) {
  for (;;) {
    uint32_t want = ring->drain_seq + 1u;
    if (want == 0u) {
      want = 1u; /* the producer never assigns sequence 0; neither do we */
    }
    arachnid_slot_t *slot = &ring->slots[want & ARACHNID_MASK];
    uint32_t seen = atomic_load_explicit(&slot->seq, memory_order_acquire);

    if (seen == 0u) {
      return 0; /* never published and never claimed */
    }
    if (seen == want) {
      *out = slot->record;
      ring->drain_seq = want;
      return 1;
    }
    if (arachnid_seq_before(seen, want)) {
      /* Empty, or a claim that has not been published yet: a gap stops the
       * drain. Never return a later record out of order. Modular comparison
       * keeps this true when want has wrapped past 0xFFFFFFFF. */
      return 0;
    }
    /* seen > want in modular sequence order: the slot was overwritten while
     * the consumer lagged. The sequences from want to seen - 1 are gone;
     * skip them and retry so the oldest surviving record is still returned
     * in order. */
    atomic_fetch_add_explicit(&ring->drops, seen - want,
                              memory_order_relaxed);
    ring->drain_seq = seen - 1u;
  }
}

uint32_t arachnid_ring_drops(const arachnid_ring_t *ring) {
  return atomic_load_explicit(&ring->drops, memory_order_relaxed);
}

void arachnid_ring_log(arachnid_ring_t *ring, uint16_t module, uint8_t level,
                       uint8_t code, uint32_t arg0, uint32_t arg1) {
  uint32_t seq;
  arachnid_record_t *record = arachnid_ring_claim(ring, &seq);

  record->seq = seq;
  record->module = module;
  record->level = level;
  record->code = code;
  record->arg0 = arg0;
  record->arg1 = arg1;
  arachnid_ring_commit(ring, seq);
}
