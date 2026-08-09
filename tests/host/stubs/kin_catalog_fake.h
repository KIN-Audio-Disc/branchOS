/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host fake for src/kin_catalog.c: an in-memory catalog the tests seed and
 * the real track_list builder reads through the real kin_catalog.h contract.
 * Keeps track_list/player_state host tests free of FatFs.
 */
#ifndef TEST_KIN_CATALOG_FAKE_H
#define TEST_KIN_CATALOG_FAKE_H

#include <stdint.h>

#include "kin_catalog.h"

/* Replace the fake's contents. Copies the records. */
void test_kin_catalog_fake_set(const kin_catalog_record_t *records, uint32_t count);

#endif
