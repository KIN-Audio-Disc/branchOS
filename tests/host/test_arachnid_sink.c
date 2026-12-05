/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Arachnid RTT sink tests: the consumer-owned wire syntax and the drain
 * contract, driven through an injected write callback. No SEGGER runtime, no
 * board, no timing and no claim about what the J-Link displays.
 */
#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "arachnid_sink.h"
#include "arachnid_rtt_fake.h"

static void test_boot_marker(void) {
  arachnid_ring_t ring;
  arachnid_sink_t sink;
  arachnid_rtt_fake_t fake;
  arachnid_rtt_fake_init(&fake);
  arachnid_sink_init(&sink, &ring, arachnid_rtt_fake_write, &fake);

  arachnid_sink_boot(&sink);

  assert(fake.writes == 1u);
  assert(fake.channels[0] == ARACHNID_SINK_CHANNEL);
  assert(strstr(fake.bytes, "[ARACHNID] boot seq=1 module=1 level=1 code=1 "
                            "arg0=0 arg1=0\r\n") != NULL);
  assert(sink.records == 1u);
  assert(sink.drops == 0u);
}

static void test_drain_order(void) {
  arachnid_ring_t ring;
  arachnid_sink_t sink;
  arachnid_rtt_fake_t fake;
  arachnid_rtt_fake_init(&fake);
  arachnid_sink_init(&sink, &ring, arachnid_rtt_fake_write, &fake);

  arachnid_ring_log(&ring, 2u, 2u, 7u, 11u, 13u);
  arachnid_ring_log(&ring, 2u, 2u, 8u, 17u, 19u);
  assert(arachnid_sink_drain(&sink) == 2u);

  assert(fake.writes == 2u);
  assert(fake.channels[0] == ARACHNID_SINK_CHANNEL);
  assert(fake.channels[1] == ARACHNID_SINK_CHANNEL);
  const char *first = strstr(fake.bytes, "module=2 level=2 code=7 arg0=11 arg1=13");
  const char *second = strstr(fake.bytes, "module=2 level=2 code=8 arg0=17 arg1=19");
  assert(first != NULL && second != NULL && first < second);
  assert(sink.records == 2u);
  assert(sink.drops == 0u);
}

static void test_write_failure_stops_the_pass(void) {
  arachnid_ring_t ring;
  arachnid_sink_t sink;
  arachnid_rtt_fake_t fake;
  arachnid_rtt_fake_init(&fake);
  fake.fail_at = 1;
  arachnid_sink_init(&sink, &ring, arachnid_rtt_fake_write, &fake);

  arachnid_ring_log(&ring, 3u, 1u, 9u, 1u, 2u);
  arachnid_ring_log(&ring, 3u, 1u, 10u, 3u, 4u);
  assert(arachnid_sink_drain(&sink) == 0u);
  assert(fake.writes == 1u);
  assert(sink.records == 0u);
}

int main(void) {
  test_boot_marker();
  test_drain_order();
  test_write_failure_stops_the_pass();
  return 0;
}
