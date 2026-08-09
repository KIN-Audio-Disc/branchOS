/* SPDX-License-Identifier: BSD-3-Clause */
#include "kin_catalog_fake.h"

#include <string.h>

#define KIN_CATALOG_FAKE_MAX 80U

static kin_catalog_record_t s_records[KIN_CATALOG_FAKE_MAX];
static uint32_t s_count;

void test_kin_catalog_fake_set(const kin_catalog_record_t *records, uint32_t count) {
    uint32_t i;

    s_count = (count > KIN_CATALOG_FAKE_MAX) ? KIN_CATALOG_FAKE_MAX : count;
    for (i = 0; i < s_count; ++i) {
        s_records[i] = records[i];
    }
}

uint32_t kin_catalog_count(void) {
    return s_count;
}

bool kin_catalog_get(uint32_t index, kin_catalog_record_t *out) {
    if (out == NULL || index >= s_count) {
        return false;
    }
    *out = s_records[index];
    return true;
}
