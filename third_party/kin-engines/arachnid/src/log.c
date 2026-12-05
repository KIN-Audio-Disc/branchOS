/* log.c — the freestanding logging core. One atomic claim, one release
 * publish, one acquire drain; no locks, no heap, no stdio, no clock.
 * Sequence 0 means "unpublished", so claim skips it on u32 wrap. */
#include "arachnid/arachnid.h"

#define ARACHNID_MASK (ARACHNID_LOG_CAPACITY - 1u)

void arachnid_ring_init(arachnid_ring_t *ring) {
  uint32_t i;

  atomic_init(&ring->next_seq, 0u);
  atomic_init(&ring->drops, 0u);
  ring->drain_seq = 0u;
  for (i = 0u; i < ARACHNID_LOG_CAPACITY; i++) {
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

  /* Multiple producers (tasks and ISRs) may claim concurrently. The only
   * shared write is this one fetch_add; each producer owns its slot until
   * commit, so no lock is needed. */
  do {
    seq = atomic_fetch_add_explicit(&ring->next_seq, 1u,
                                    memory_order_relaxed);
  } while (seq == 0u);

  *seq_out = seq;
  return &ring->slots[seq & ARACHNID_MASK].record;
}

void arachnid_ring_commit(arachnid_ring_t *ring, uint32_t seq) {
  /* Release publishes every record field written by the producer. */
  atomic_store_explicit(&ring->slots[seq & ARACHNID_MASK].seq, seq,
                        memory_order_release);
}

int arachnid_ring_drain(arachnid_ring_t *ring, arachnid_record_t *out) {
  for (;;) {
    uint32_t want = ring->drain_seq + 1u;
    arachnid_slot_t *slot = &ring->slots[want & ARACHNID_MASK];
    uint32_t seen = atomic_load_explicit(&slot->seq, memory_order_acquire);

    if (seen == want) {
      *out = slot->record;
      ring->drain_seq = want;
      return 1;
    }
    if (seen < want) {
      /* Empty, or a claim that has not been published yet: a gap stops the
       * drain. Never return a later record out of order. */
      return 0;
    }
    /* seen > want: the slot was overwritten while the consumer lagged. The
     * sequences from want to seen - 1 are gone; skip them and retry so the
     * oldest surviving record is still returned in order. */
    atomic_fetch_add_explicit(&ring->drops, seen - want, memory_order_relaxed);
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
