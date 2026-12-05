/* SPDX-License-Identifier: BSD-3-Clause */
#include "arachnid_rtt_fake.h"

#include <string.h>

void arachnid_rtt_fake_init(arachnid_rtt_fake_t *fake) {
  memset(fake, 0, sizeof(*fake));
}

int arachnid_rtt_fake_write(void *ctx, unsigned channel,
                            const void *bytes, size_t len) {
  arachnid_rtt_fake_t *fake = (arachnid_rtt_fake_t *)ctx;
  if (fake == NULL || bytes == NULL || fake->writes >= 16u) {
    return -1;
  }
  fake->writes++;
  fake->channels[fake->writes - 1u] = channel;
  if (fake->fail_at != 0 && fake->writes == (size_t)fake->fail_at) {
    return -1;
  }
  const size_t room = ARACHNID_RTT_FAKE_CAP - 1u - fake->len;
  const size_t take = len < room ? len : room;
  memcpy(&fake->bytes[fake->len], bytes, take);
  fake->len += take;
  fake->bytes[fake->len] = '\0';
  return (int)take;
}
