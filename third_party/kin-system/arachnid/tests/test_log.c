/* test_log.c — gate `log-ring`: the enabled logging core.
 *
 * Hosted CHECK-style proof of the header's claims: sequence-ordered drain,
 * payload survival, exact capacity, counted drops, unpublished gaps,
 * interleaved producers, and a version string that agrees with CMake.
 * stdio/string are allowed here; no hosted dependency is in src/ or include/.
 */
#include <stdio.h>
#include <string.h>

#include "arachnid/arachnid.h"
#include "arachnid/arachnid_version.h"

#ifndef ARACHNID_TEST_PROJECT_VERSION
#error "CMake must pass the project version to this test"
#endif

#if ARACHNID_ENABLED != 1
#error "test_log.c must be compiled with ARACHNID_ENABLED=1"
#endif

#define STRINGIFY_(x) #x
#define STRINGIFY(x) STRINGIFY_(x)

static int g_failures = 0;

#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      printf("CHECK FAILED: %s [%s:%d]\n", (msg), __FILE__, __LINE__);         \
      g_failures++;                                                            \
    }                                                                          \
  } while (0)

static void check_payload(const arachnid_record_t *r, uint16_t module,
                          uint8_t level, uint8_t code, uint32_t arg0,
                          uint32_t arg1) {
  CHECK(r->module == module, "payload: module survives the ring");
  CHECK(r->level == level, "payload: level survives the ring");
  CHECK(r->code == code, "payload: code survives the ring");
  CHECK(r->arg0 == arg0, "payload: arg0 survives the ring");
  CHECK(r->arg1 == arg1, "payload: arg1 survives the ring");
}

int main(void) {
  arachnid_ring_t ring;
  arachnid_record_t rec;
  arachnid_record_t *claimed_a;
  arachnid_record_t *claimed_b;
  uint32_t seq_a, seq_b;
  uint32_t i;

  /* Empty init: nothing to drain, no drops. */
  arachnid_ring_init(&ring);
  CHECK(arachnid_ring_drain(&ring, &rec) == 0, "empty: init drains nothing");
  CHECK(arachnid_ring_drops(&ring) == 0u, "empty: init counts no drops");

  /* FIFO: sequences start at 1, increase by one, and every field survives. */
  for (i = 0u; i < 4u; i++) {
    ARACHNID_LOG(&ring, (uint16_t)(0x1000u + i), (uint8_t)(10u + i),
                 (uint8_t)(0xA0u + i), 0x11110000u + i, 0x22220000u + i);
  }
  for (i = 0u; i < 4u; i++) {
    CHECK(arachnid_ring_drain(&ring, &rec) == 1, "FIFO: record is available");
    CHECK(rec.seq == i + 1u, "FIFO: drain order is sequence order");
    check_payload(&rec, (uint16_t)(0x1000u + i), (uint8_t)(10u + i),
                  (uint8_t)(0xA0u + i), 0x11110000u + i, 0x22220000u + i);
  }
  CHECK(arachnid_ring_drain(&ring, &rec) == 0, "FIFO: drain ends at the gap");
  CHECK(arachnid_ring_drops(&ring) == 0u, "FIFO: no drops when capacity fits");

  /* Exact capacity: a full ring holds exactly CAPACITY records, no drops. */
  arachnid_ring_init(&ring);
  for (i = 0u; i < ARACHNID_LOG_CAPACITY; i++) {
    ARACHNID_LOG(&ring, (uint16_t)i, (uint8_t)i, (uint8_t)i, i, i + 1u);
  }
  for (i = 0u; i < ARACHNID_LOG_CAPACITY; i++) {
    CHECK(arachnid_ring_drain(&ring, &rec) == 1, "capacity: every slot drains");
    CHECK(rec.seq == i + 1u, "capacity: sequences stay ordered to the bound");
  }
  CHECK(arachnid_ring_drain(&ring, &rec) == 0,
        "capacity: exactly CAPACITY records, not one more");
  CHECK(arachnid_ring_drops(&ring) == 0u, "capacity: no drops at the bound");
  ARACHNID_LOG(&ring, 0u, 0u, 0u, 0u, 0u);
  CHECK(arachnid_ring_drain(&ring, &rec) == 1,
        "capacity: the next record is available after the drain");
  CHECK(rec.seq == ARACHNID_LOG_CAPACITY + 1u,
        "capacity: sequence keeps growing past the bound");
  CHECK(arachnid_ring_drops(&ring) == 0u,
        "capacity: a drained ring loses nothing");

  /* Logging one past a full ring overwrites the oldest slot: the consumer
   * sees CAPACITY skipped sequences and only the newest record survives. */
  arachnid_ring_init(&ring);
  for (i = 0u; i < ARACHNID_LOG_CAPACITY + 1u; i++) {
    ARACHNID_LOG(&ring, (uint16_t)i, (uint8_t)i, (uint8_t)i, i, i + 1u);
  }
  CHECK(arachnid_ring_drain(&ring, &rec) == 1,
        "capacity: a full ring plus one still yields a record");
  CHECK(rec.seq == ARACHNID_LOG_CAPACITY + 1u,
        "capacity: the overwritten slot holds the newest sequence");
  CHECK(arachnid_ring_drops(&ring) == ARACHNID_LOG_CAPACITY,
        "capacity: skipped sequences are counted as drops");
  CHECK(arachnid_ring_drain(&ring, &rec) == 0,
        "capacity: no stale record leaks after the overwrite");

  /* Overwrite with a lagging consumer: only surviving records are returned,
   * still in order, and the skipped count is exact. */
  arachnid_ring_init(&ring);
  for (i = 0u; i < ARACHNID_LOG_CAPACITY + 5u; i++) {
    ARACHNID_LOG(&ring, (uint16_t)(0x2000u + i), 1u, (uint8_t)i, i, i * 3u);
  }
  CHECK(arachnid_ring_drops(&ring) == 0u,
        "overwrite: drops are counted by the consumer, not the producer");
  for (i = 0u; i < 5u; i++) {
    uint32_t producer = ARACHNID_LOG_CAPACITY + i;
    CHECK(arachnid_ring_drain(&ring, &rec) == 1,
          "overwrite: a surviving record drains");
    CHECK(rec.seq == producer + 1u,
          "overwrite: drained sequences are in order, oldest first");
    check_payload(&rec, (uint16_t)(0x2000u + producer), 1u, (uint8_t)producer,
                  producer, producer * 3u);
  }
  CHECK(arachnid_ring_drops(&ring) == ARACHNID_LOG_CAPACITY,
        "overwrite: skipped sequences are counted as drops");
  CHECK(arachnid_ring_drain(&ring, &rec) == 0,
        "overwrite: no stale record leaks after the survivors");

  /* A claimed-but-unpublished slot is a gap: seq 2 may be published first,
   * but the consumer must not return it before seq 1 (or a torn record). */
  arachnid_ring_init(&ring);
  claimed_a = arachnid_ring_claim(&ring, &seq_a);
  claimed_b = arachnid_ring_claim(&ring, &seq_b);
  CHECK(seq_a == 1u && seq_b == 2u, "gap: claims are monotonic sequences");
  claimed_a->arg0 = 0xDEADBEEFu; /* deliberately torn: never publish it yet */
  claimed_b->seq = seq_b;
  claimed_b->module = 0xBEEFu;
  claimed_b->level = 2u;
  claimed_b->code = 0x22u;
  claimed_b->arg0 = 0x2222u;
  claimed_b->arg1 = 0x3333u;
  arachnid_ring_commit(&ring, seq_b);
  CHECK(arachnid_ring_drain(&ring, &rec) == 0,
        "gap: an unpublished claim blocks the drain without reordering");
  CHECK(arachnid_ring_drops(&ring) == 0u, "gap: a stalled claim is not a drop");
  claimed_a->seq = seq_a;
  claimed_a->module = 0xCAFEu;
  claimed_a->level = 1u;
  claimed_a->code = 0x11u;
  claimed_a->arg0 = 0x1111u;
  claimed_a->arg1 = 0xA5A5u;
  arachnid_ring_commit(&ring, seq_a);
  CHECK(arachnid_ring_drain(&ring, &rec) == 1,
        "gap: seq 1 appears once published");
  CHECK(rec.seq == 1u, "gap: the torn record is replaced, not leaked");
  check_payload(&rec, 0xCAFEu, 1u, 0x11u, 0x1111u, 0xA5A5u);
  CHECK(arachnid_ring_drain(&ring, &rec) == 1,
        "gap: the already published seq 2 follows");
  CHECK(rec.seq == 2u, "gap: drain order is sequence order after the gap");
  check_payload(&rec, 0xBEEFu, 2u, 0x22u, 0x2222u, 0x3333u);

  /* Two interleaved producer contexts (manual claim/commit and macro):
   * B claims seq 1 first but commits last; A logs seq 2 and commits first.
   * Drain order follows claim order, not commit order. */
  arachnid_ring_init(&ring);
  claimed_b = arachnid_ring_claim(&ring, &seq_b); /* context B: seq 1 */
  ARACHNID_LOG(&ring, 0x1111u, 3u, 0x31u, 11u, 12u); /* context A: seq 2 */
  CHECK(arachnid_ring_drain(&ring, &rec) == 0,
        "interleave: the uncommitted first claim blocks the drain");
  claimed_b->seq = seq_b;
  claimed_b->module = 0x2222u;
  claimed_b->level = 4u;
  claimed_b->code = 0x41u;
  claimed_b->arg0 = 21u;
  claimed_b->arg1 = 22u;
  arachnid_ring_commit(&ring, seq_b);
  CHECK(arachnid_ring_drain(&ring, &rec) == 1,
        "interleave: first claim drains after its commit");
  CHECK(rec.seq == 1u, "interleave: earlier claim comes first");
  check_payload(&rec, 0x2222u, 4u, 0x41u, 21u, 22u);
  CHECK(arachnid_ring_drain(&ring, &rec) == 1,
        "interleave: second claim follows");
  CHECK(rec.seq == 2u, "interleave: later claim follows");
  check_payload(&rec, 0x1111u, 3u, 0x31u, 11u, 12u);

  /* Regression: a producer claimed seq 1 and was preempted before commit.
   * 64 later logs (seq 2..65) reuse its slot on the ring lap. The old code
   * let its late commit overwrite seq 65 with a stale body, wedging the
   * drain at 64. Reservation + CAS commit must refuse that stale body.
   */
  arachnid_ring_init(&ring);
  claimed_a = arachnid_ring_claim(&ring, &seq_a);
  CHECK(seq_a == 1u, "wrap-preempt: the held claim is sequence 1");
  claimed_a->seq = seq_a;
  claimed_a->module = 0xAAAAu;
  claimed_a->level = 9u;
  claimed_a->code = 0xA5u; /* deliberately stale: must never be drained */
  claimed_a->arg0 = 0xDEADBEEFu;
  claimed_a->arg1 = 0xFEEDFACEu;
  for (i = 0u; i < ARACHNID_LOG_CAPACITY; i++) {
    ARACHNID_LOG(&ring, 0x1234u, 5u, (uint8_t)i, 0x5000u + i, 0x6000u + i);
  }
  arachnid_ring_commit(&ring, seq_a); /* after the slot was reused */
  CHECK(atomic_load_explicit(&ring.next_seq, memory_order_relaxed) ==
            ARACHNID_LOG_CAPACITY + 2u,
        "wrap-preempt: no sequence was lost by the held claim");
  CHECK(arachnid_ring_drain(&ring, &rec) == 1,
        "wrap-preempt: the newest record survives the stale commit");
  CHECK(rec.seq == ARACHNID_LOG_CAPACITY + 1u,
        "wrap-preempt: the reused slot still publishes its own sequence");
  CHECK(rec.code == (uint8_t)(ARACHNID_LOG_CAPACITY - 1u),
        "wrap-preempt: no stale body from the preempted producer");
  check_payload(&rec, 0x1234u, 5u, (uint8_t)(ARACHNID_LOG_CAPACITY - 1u),
                0x5000u + ARACHNID_LOG_CAPACITY - 1u,
                0x6000u + ARACHNID_LOG_CAPACITY - 1u);
  CHECK(arachnid_ring_drops(&ring) == ARACHNID_LOG_CAPACITY,
        "wrap-preempt: skipped sequences are counted exactly");
  CHECK(arachnid_ring_drain(&ring, &rec) == 0,
        "wrap-preempt: the drain converges at the newest sequence");

  /* The other wrap: next_seq crosses 0xFFFFFFFF, sequence 0 is skipped by
   * producers and by the consumer, and drain order stays modular. */
  arachnid_ring_init(&ring);
  atomic_store_explicit(&ring.next_seq, 0xFFFFFFFFu, memory_order_relaxed);
  ring.drain_seq = 0xFFFFFFFEu;
  claimed_a = arachnid_ring_claim(&ring, &seq_a);
  claimed_b = arachnid_ring_claim(&ring, &seq_b);
  CHECK(seq_a == 0xFFFFFFFFu && seq_b == 1u,
        "u32-wrap: claim skips sequence 0 after the rollover");
  claimed_a->seq = seq_a;
  claimed_a->code = 0xEEu;
  arachnid_ring_commit(&ring, seq_a);
  claimed_b->seq = seq_b;
  claimed_b->code = 0x11u;
  arachnid_ring_commit(&ring, seq_b);
  CHECK(arachnid_ring_drain(&ring, &rec) == 1 && rec.seq == 0xFFFFFFFFu &&
            rec.code == 0xEEu,
        "u32-wrap: the last sequence before rollover drains");
  CHECK(arachnid_ring_drain(&ring, &rec) == 1 && rec.seq == 1u &&
            rec.code == 0x11u,
        "u32-wrap: the first sequence after rollover drains next");
  CHECK(arachnid_ring_drops(&ring) == 0u,
        "u32-wrap: rolling over adds no drops");
  CHECK(arachnid_ring_drain(&ring, &rec) == 0,
        "u32-wrap: the drain stops after the rollover pair");

  /* One source of truth: header numbers, header string and CMake project. */
  CHECK(strcmp(ARACHNID_VERSION_STRING, ARACHNID_TEST_PROJECT_VERSION) == 0,
        "version: header string equals the CMake project version");
  CHECK(strcmp(ARACHNID_VERSION_STRING,
               STRINGIFY(ARACHNID_VERSION_MAJOR) "." STRINGIFY(
                   ARACHNID_VERSION_MINOR) "." STRINGIFY(
                   ARACHNID_VERSION_PATCH)) == 0,
        "version: header string equals the header numbers");

  if (g_failures != 0) {
    printf("FAILURES: %d (gate log-ring)\n", g_failures);
    return 1;
  }
  printf("OK log-ring\n");
  return 0;
}
