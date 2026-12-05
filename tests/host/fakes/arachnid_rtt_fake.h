/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef ARACHNID_RTT_FAKE_H
#define ARACHNID_RTT_FAKE_H

#include <stddef.h>

#include "arachnid_sink.h"

#define ARACHNID_RTT_FAKE_CAP 2048u

typedef struct {
  char bytes[ARACHNID_RTT_FAKE_CAP];
  size_t len;
  unsigned channels[16u];
  size_t writes;
  int fail_at;
} arachnid_rtt_fake_t;

void arachnid_rtt_fake_init(arachnid_rtt_fake_t *fake);
int arachnid_rtt_fake_write(void *ctx, unsigned channel,
                            const void *bytes, size_t len);

#endif /* ARACHNID_RTT_FAKE_H */
