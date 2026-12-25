/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Arachnid Speak device-side proof: header + state snapshot, verb/key=value
 * facts with ticks and cause links, and the RTT query responder. The write
 * callback is injected, so this tests the wire syntax the bridge parses, not
 * RTT, a probe or a board.
 */
#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "arachnid_speak.h"

typedef struct {
  char bytes[8192];
  size_t len;
  size_t writes;
} speak_capture_t;

static int capture_write(void *ctx, const void *bytes, size_t len) {
  speak_capture_t *capture = (speak_capture_t *)ctx;
  assert(capture != NULL && bytes != NULL);
  assert(capture->len + len < sizeof(capture->bytes));
  memcpy(capture->bytes + capture->len, bytes, len);
  capture->len += len;
  capture->bytes[capture->len] = '\0';
  capture->writes += 1u;
  return (int)len;
}

static void reset_capture(speak_capture_t *capture) {
  memset(capture, 0, sizeof(*capture));
}

static void test_boot_and_state(void) {
  arachnid_speak_t speak;
  speak_capture_t capture;
  reset_capture(&capture);
  arachnid_speak_init(&speak, capture_write, &capture);
  arachnid_speak_boot(&speak, 0u);

  assert(strstr(capture.bytes, "A0 branchos/apollo510d w1\r\n") != NULL);
  assert(strstr(capture.bytes,
                "S ble=0 status=0 radio=0 opmode=0 adv=0 ipc=0 sync=0 ui=0 kdp=0\r\n") != NULL);
  assert(strcmp(arachnid_speak_key_name(ARACHNID_SPEAK_BLE), "ble") == 0);
  assert(strcmp(arachnid_speak_verb_name(ARACHNID_SPEAK_FAIL), "fail") == 0);
}

static void test_fact_lines_and_queries(void) {
  arachnid_speak_t speak;
  speak_capture_t capture;
  reset_capture(&capture);
  arachnid_speak_init(&speak, capture_write, &capture);
  arachnid_speak_boot(&speak, 0u);
  capture.len = 0u;
  capture.bytes[0] = '\0';

  const uint32_t f1 =
      arachnid_speak_event(&speak, ARACHNID_SPEAK_TRY, ARACHNID_SPEAK_BLE, 3, 7u, 0u);
  const uint32_t f2 = arachnid_speak_event(&speak, ARACHNID_SPEAK_FAIL, ARACHNID_SPEAK_OPMODE,
                                           -1, 10u, f1);
  const uint32_t f3 = arachnid_speak_event(&speak, ARACHNID_SPEAK_FAIL, ARACHNID_SPEAK_STATUS,
                                           -1, 10u, f2);
  (void)arachnid_speak_event(&speak, ARACHNID_SPEAK_FAIL, ARACHNID_SPEAK_UI, 0, 20u, f3);
  assert(f1 == 1u && f2 == 2u && f3 == 3u);
  assert(strstr(capture.bytes, "#1+7 try ble=3\r\n") != NULL);
  assert(strstr(capture.bytes, "#2+3 fail opmode=-1 ~1\r\n") != NULL);
  assert(strstr(capture.bytes, "#3+0 fail status=-1 ~2\r\n") != NULL);
  assert(strstr(capture.bytes, "#4+10 fail ui=0 ~3\r\n") != NULL);

  /* Tick reset uses @absolute, matching the reader's decoder. */
  reset_capture(&capture);
  (void)arachnid_speak_event(&speak, ARACHNID_SPEAK_RESET, ARACHNID_SPEAK_BLE, 0, 0u, 0u);
  assert(strcmp(capture.bytes, "#5@0 reset ble=0\r\n") == 0);

  /* Re-add the incident facts for query checks (history still holds 1..4). */
  reset_capture(&capture);
  assert(arachnid_speak_handle_query(&speak, "?s") == 1);
  assert(strstr(capture.bytes,
                "=S ble=0 status=-1 radio=0 opmode=-1 adv=0 ipc=0 sync=0 ui=0 kdp=0\r\n") !=
         NULL);
  assert(strstr(capture.bytes, "=.\r\n") != NULL);

  reset_capture(&capture);
  assert(arachnid_speak_handle_query(&speak, "?c 4 3") == 1);
  const char *chain = capture.bytes;
  assert(strstr(chain, "=#1@7 try ble=3\r\n") != NULL);
  assert(strstr(chain, "=#2@10 fail opmode=-1 ~1\r\n") != NULL);
  assert(strstr(chain, "=#3@10 fail status=-1 ~2\r\n") != NULL);
  assert(strstr(chain, "=#4@20 fail ui=0 ~3\r\n") != NULL);
  assert(strstr(chain, "=.\r\n") != NULL);

  reset_capture(&capture);
  assert(arachnid_speak_handle_query(&speak, "?a 2 1") == 1);
  assert(strstr(capture.bytes, "=#1@7 try ble=3") != NULL);
  assert(strstr(capture.bytes, "=#3@10 fail status=-1") != NULL);
  assert(strstr(capture.bytes, "=.\r\n") != NULL);

  reset_capture(&capture);
  assert(arachnid_speak_handle_query(&speak, "?r opmode 1 5") == 1);
  assert(strstr(capture.bytes, "=#2@10 fail opmode=-1 ~1\r\n") != NULL);
  assert(strstr(capture.bytes, "=.\r\n") != NULL);

  reset_capture(&capture);
  assert(arachnid_speak_handle_query(&speak, "?r ui 1 5") == 1);
  assert(strstr(capture.bytes, "ui=0") != NULL);

  reset_capture(&capture);
  assert(arachnid_speak_handle_query(&speak, "?h") == 1);
  assert(strstr(capture.bytes, "=?s ?a<seq><n>") != NULL);
  assert(strstr(capture.bytes, "=.\r\n") != NULL);

  reset_capture(&capture);
  assert(arachnid_speak_handle_query(&speak, "?nope") == 1);
  assert(strstr(capture.bytes, "! unknown query ?nope; try ?h\r\n") != NULL);
  assert(strstr(capture.bytes, "=.\r\n") != NULL);

  assert(arachnid_speak_handle_query(&speak, "not a query") == 0);
}

static void test_history_wrap_and_default_emit(void) {
  arachnid_speak_t speak;
  speak_capture_t capture;
  reset_capture(&capture);
  arachnid_speak_init(&speak, capture_write, &capture);

  /* Unbound default is a silent no-op, not a crash. */
  arachnid_speak_default = NULL;
  assert(arachnid_speak_emit(ARACHNID_SPEAK_SET, ARACHNID_SPEAK_IPC, 7, 0u, 0u) == 0u);
  assert(arachnid_speak_console_line("?s") == 0);

  arachnid_speak_default = &speak;
  for (uint32_t i = 0u; i < ARACHNID_SPEAK_HISTORY + 4u; ++i) {
    (void)arachnid_speak_event(&speak, ARACHNID_SPEAK_SET, ARACHNID_SPEAK_IPC, (int32_t)i,
                               i, 0u);
  }
  assert(speak.seq == ARACHNID_SPEAK_HISTORY + 4u);
  reset_capture(&capture);
  assert(arachnid_speak_console_line("?r ipc 1 40") == 1);
  /* Only the newest ARACHNID_SPEAK_HISTORY facts are still in the ring. */
  assert(strstr(capture.bytes, "=#1@0") == NULL);
  assert(strstr(capture.bytes, "=#5@4") != NULL);
  assert(strstr(capture.bytes, "=#36@35") != NULL);
  arachnid_speak_default = NULL;
}

int main(void) {
  test_boot_and_state();
  test_fact_lines_and_queries();
  test_history_wrap_and_default_emit();
  return 0;
}
