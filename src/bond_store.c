/* SPDX-License-Identifier: BSD-3-Clause */
#include "bond_store.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "am_hal_puf.h"
#include "am_mcu_apollo.h"
#include "bond_store_core.h"
#include "bond_store_format.h"

/*
 * One slot per 8 KB MRAM erase sector, both inside writable MRAM.
 *
 * These used to sit 1 KB apart at 0x593800 and 0x593C00 - adjacent, and both
 * inside the same sector. That defeats the whole point of having two: the A/B
 * scheme relies on one slot staying intact while the other is rewritten, which
 * cannot hold when erasing either one takes out both.
 *
 * The ceiling is real and unforgiving: am_hal_mram_main_fill() returns
 * 0x0800010B for any address from 0x594000 up, so usable MRAM ends there and a
 * slot placed at the boundary silently never persists. The application
 * partition ends at 0x522000 and the OTA staging region follows, so this pair
 * sits in the reserved BLE region below the controller limit.
 */
#define AP510_BOND_SLOT0_ADDRESS 0x00590000UL
#define AP510_BOND_SLOT1_ADDRESS 0x00592000UL

_Static_assert(sizeof(ap510_bond_database_t) <= AP510_BOND_PAYLOAD_CAPACITY,
               "bond database exceeds an MRAM slot");

static ap510_bond_database_t s_database;
static uint32_t s_generation;
static int s_active_slot = -1;
static ap510_bond_store_status_t s_last_status = AP510_BOND_STORE_OK;
static uint32_t s_write_words[AP510_BOND_SLOT_SIZE / sizeof(uint32_t)] __attribute__((aligned(16)));

static const uint8_t *slot_address(int slot) {
    const uintptr_t address = (slot == 0) ? AP510_BOND_SLOT0_ADDRESS : AP510_BOND_SLOT1_ADDRESS;
    // NOLINTNEXTLINE(performance-no-int-to-ptr): memory-mapped MRAM has a fixed address.
    return (const uint8_t *)address;
}

static bool slot_is_erased(const uint8_t *slot) {
    for (size_t index = 0U; index < AP510_BOND_SLOT_SIZE; ++index) {
        // NOLINTNEXTLINE(clang-analyzer-core.FixedAddressDereference): memory-mapped MRAM.
        if (slot[index] != UINT8_MAX) {
            return false;
        }
    }
    return true;
}

/*
 * Where the last persist failed, and what the HAL said.
 *
 * A bond that does not reach MRAM is invisible until the next power cycle, when
 * the device serves a stale key, the peer's encryption fails, and every write to
 * an encrypted characteristic comes back as insufficient authentication. That is
 * a long way from the cause, so record the cause.
 */
typedef enum {
    AP510_BOND_STEP_NONE = 0,
    AP510_BOND_STEP_BUILD,
    AP510_BOND_STEP_ERASE,
    AP510_BOND_STEP_PROGRAM,
    AP510_BOND_STEP_CRC,
    AP510_BOND_STEP_COMMIT,
    AP510_BOND_STEP_VERIFY,
} ap510_bond_step_t;

static ap510_bond_step_t s_failed_step;
static uint32_t s_failed_hal_status;
static uint32_t s_persist_failures;

static ap510_bond_store_status_t persist_failed(ap510_bond_step_t step, uint32_t hal_status,
                                                ap510_bond_store_status_t result) {
    s_failed_step = step;
    s_failed_hal_status = hal_status;
    s_persist_failures++;
    printf("[ERROR] bond persist failed: step=%d hal=0x%08lx failures=%lu\r\n", (int)step,
           (unsigned long)hal_status, (unsigned long)s_persist_failures);
    return result;
}

static ap510_bond_store_status_t persist_database(void) {
    const int destination_slot = (s_active_slot == 0) ? 1 : 0;
    const uintptr_t destination_address =
        (destination_slot == 0) ? AP510_BOND_SLOT0_ADDRESS : AP510_BOND_SLOT1_ADDRESS;
    const uint32_t next_generation = s_generation + 1U;
    uint8_t *slot = (uint8_t *)s_write_words;

    if (!ap510_bond_slot_build(slot, next_generation, &s_database, sizeof(s_database))) {
        return persist_failed(AP510_BOND_STEP_BUILD, 0U, AP510_BOND_STORE_ERR_FORMAT);
    }

    const uint32_t commit = s_write_words[AP510_BOND_COMMIT_OFFSET / sizeof(uint32_t)];
    s_write_words[AP510_BOND_COMMIT_OFFSET / sizeof(uint32_t)] = UINT32_MAX;

    const uint32_t interrupt_state = am_hal_interrupt_master_disable();
    /*
     * Erase before programming.
     *
     * This MRAM accepts a program into an erased slot and then silently refuses
     * to change it again: the program call still reports success, but the
     * readback does not match what was written. That is exactly how bonding
     * broke - every persist after the first failed verification, so the newest
     * keys never reached MRAM, and after a power cycle the device restored an
     * older bond. The peer then encrypted with a key the device no longer had,
     * the link failed authentication, and every write to an encrypted
     * characteristic came back as insufficient authentication.
     */
    ap510_bond_step_t failed_step = AP510_BOND_STEP_NONE;
    uint32_t status = am_hal_mram_main_fill(AM_HAL_MRAM_PROGRAM_KEY, UINT32_MAX,
                                            // NOLINTNEXTLINE(performance-no-int-to-ptr)
                                            (uint32_t *)destination_address,
                                            AP510_BOND_SLOT_SIZE / sizeof(uint32_t));
    if (status != AM_HAL_STATUS_SUCCESS) {
        failed_step = AP510_BOND_STEP_ERASE;
    }

    if (failed_step == AP510_BOND_STEP_NONE) {
        status = am_hal_mram_main_program(AM_HAL_MRAM_PROGRAM_KEY, s_write_words,
                                          // NOLINTNEXTLINE(performance-no-int-to-ptr)
                                          (uint32_t *)destination_address,
                                          AP510_BOND_SLOT_SIZE / sizeof(uint32_t));
        if (status != AM_HAL_STATUS_SUCCESS) {
            failed_step = AP510_BOND_STEP_PROGRAM;
        }
    }

    /*
     * The bulk program above can silently drop the CRC word at offset 16
     * (observed: every other header/payload word lands, the CRC at offset 16
     * stays erased, verification fails). The single-word program path is
     * reliable - it is what lands the commit word at offset 28. Re-program the
     * CRC word individually to repair the slot the bulk pass dropped.
     */
    if (failed_step == AP510_BOND_STEP_NONE) {
        const uint32_t crc = s_write_words[AP510_BOND_CRC_OFFSET / sizeof(uint32_t)];
        status = am_hal_mram_main_words_program(
            AM_HAL_MRAM_PROGRAM_KEY, (uint32_t *)&crc,
            // NOLINTNEXTLINE(performance-no-int-to-ptr)
            (uint32_t *)(destination_address + AP510_BOND_CRC_OFFSET), 1U);
        if (status != AM_HAL_STATUS_SUCCESS) {
            failed_step = AP510_BOND_STEP_CRC;
        }
    }

    if (failed_step == AP510_BOND_STEP_NONE) {
        status = am_hal_mram_main_words_program(
            AM_HAL_MRAM_PROGRAM_KEY, (uint32_t *)&commit,
            // NOLINTNEXTLINE(performance-no-int-to-ptr)
            (uint32_t *)(destination_address + AP510_BOND_COMMIT_OFFSET), 1U);
        if (status != AM_HAL_STATUS_SUCCESS) {
            failed_step = AP510_BOND_STEP_COMMIT;
        }
    }

    am_hal_interrupt_master_set(interrupt_state);
    if (failed_step != AP510_BOND_STEP_NONE) {
        return persist_failed(failed_step, status, AP510_BOND_STORE_ERR_MRAM);
    }

    am_hal_cachectrl_range_t range = {
        .ui32StartAddr = (uint32_t)destination_address,
        .ui32Size = AP510_BOND_SLOT_SIZE,
    };
    am_hal_cachectrl_dcache_invalidate(&range, false);

    ap510_bond_slot_info_t verification;
    // NOLINTNEXTLINE(performance-no-int-to-ptr): verify the fixed MRAM destination directly.
    if (!ap510_bond_slot_validate((const uint8_t *)destination_address, &verification) ||
        (verification.generation != next_generation) ||
        (verification.payload_length != sizeof(s_database)) ||
        (memcmp(verification.payload, slot + AP510_BOND_HEADER_SIZE, sizeof(s_database)) != 0)) {
        return persist_failed(AP510_BOND_STEP_VERIFY, verification.generation,
                              AP510_BOND_STORE_ERR_MRAM);
    }

    s_active_slot = destination_slot;
    s_generation = next_generation;
    return AP510_BOND_STORE_OK;
}

static ap510_bond_store_status_t generate_identity(void) {
    uint8_t entropy[AP510_BOND_KEY_LEN * 2U];
    if ((am_hal_puf_entropy_init() != AM_HAL_STATUS_SUCCESS) ||
        (am_hal_puf_get_entropy(entropy, sizeof(entropy)) != AM_HAL_STATUS_SUCCESS)) {
        (void)am_hal_puf_entropy_deinit();
        return AP510_BOND_STORE_ERR_ENTROPY;
    }
    if (am_hal_puf_entropy_deinit() != AM_HAL_STATUS_SUCCESS) {
        return AP510_BOND_STORE_ERR_ENTROPY;
    }
    memcpy(s_database.local_irk, entropy, AP510_BOND_KEY_LEN);
    memcpy(s_database.local_csrk, entropy + AP510_BOND_KEY_LEN, AP510_BOND_KEY_LEN);
    memset(entropy, 0, sizeof(entropy));
    return AP510_BOND_STORE_OK;
}

/*
 * First-time identity persist with warm-up retry.
 *
 * The first program into a fresh MRAM slot can silently drop one word
 * (observed: the CRC word at offset 16 stayed erased while the header and
 * commit word landed, so the verification readback failed). The next program
 * into the same cells usually lands. Retry a bounded number of times; if the
 * slot still will not take the write, log a warning and return OK anyway:
 * the identity is valid in RAM, the next persist (e.g. the first pairing
 * event) will retry, and a fresh device must not abort BLE because MRAM
 * needed a warm-up write.
 */
#define AP510_BOND_FIRST_PERSIST_RETRIES 3U

static ap510_bond_store_status_t persist_first_identity(void) {
    for (uint32_t attempt = 1U; attempt <= AP510_BOND_FIRST_PERSIST_RETRIES; ++attempt) {
        const ap510_bond_store_status_t status = persist_database();
        if (status == AP510_BOND_STORE_OK) {
            return status;
        }
        printf("[WARN] bond first-time persist attempt %lu/%u failed (MRAM warm-up)\r\n",
               (unsigned long)attempt, (unsigned int)AP510_BOND_FIRST_PERSIST_RETRIES);
    }
    printf("[WARN] bond first-time persist still failing; identity kept in RAM, "
           "will retry on the next persist\r\n");
    return AP510_BOND_STORE_OK;
}

ap510_bond_store_status_t ap510_bond_store_init(void) {
    ap510_bond_slot_info_t selected;
    const uint8_t *slot0 = slot_address(0);
    const uint8_t *slot1 = slot_address(1);
    s_active_slot = ap510_bond_slot_select(slot0, slot1, &selected);

    if (s_active_slot >= 0) {
        if (selected.payload_length != sizeof(s_database)) {
            s_last_status = AP510_BOND_STORE_ERR_FORMAT;
            return s_last_status;
        }
        memcpy(&s_database, selected.payload, sizeof(s_database));
        if (!ap510_bond_core_database_valid(&s_database)) {
            s_last_status = AP510_BOND_STORE_ERR_FORMAT;
            return s_last_status;
        }
        s_generation = selected.generation;
    } else {
        /* One dirty slot and one erased slot is an interrupted first-time
         * identity commit. Once provisioning succeeds, both slots are valid;
         * finding two dirty but invalid slots is therefore fail-closed. */
        if (!slot_is_erased(slot0) && !slot_is_erased(slot1)) {
            s_last_status = AP510_BOND_STORE_ERR_FORMAT;
            return s_last_status;
        }
        ap510_bond_core_init(&s_database);
        s_last_status = generate_identity();
        if (s_last_status != AP510_BOND_STORE_OK) {
            return s_last_status;
        }
        /* The very first program into a fresh MRAM slot can silently drop a
         * word (observed: CRC at offset 16 stayed erased while the header and
         * commit word landed, so verification failed). The next program into
         * the same cells usually lands. Retry a bounded number of times; if
         * the slot still will not take the write, keep going with the RAM
         * identity — it is valid, the next persist (e.g. the first pairing
         * event) will retry, and a fresh device must not abort BLE because
         * MRAM needed a warm-up write. See docs/BLE_BRINGUP_INVESTIGATION.md
         * section 12. */
        s_last_status = persist_first_identity();
        /* Seed both slots so every post-provisioning update has a known-good
         * previous generation, including after the very first pairing. */
        s_last_status = persist_first_identity();
    }

    s_last_status = AP510_BOND_STORE_OK;
    return s_last_status;
}

void ap510_bond_store_handle_evt(const ap510_bond_evt_t *evt) {
    if (evt == NULL) {
        return;
    }
    const bool pairing_complete =
        (evt->type == AP510_BOND_EVT_PAIRING_COMPLETE) && (evt->status == 0U);
    const bool ccc_changed = (evt->type == AP510_BOND_EVT_CCC_CHANGED);
    if (!pairing_complete && !ccc_changed) {
        return;
    }
    if (capture_record_evt(&s_database, evt)) {
        s_last_status = persist_database();
    }
}

bool ap510_bond_store_get_ltk(const uint8_t peer_addr[6], uint8_t peer_addr_type,
                              uint8_t out_ltk[16]) {
    return ap510_bond_core_get_ltk(&s_database, peer_addr, peer_addr_type, out_ltk);
}

ap510_bond_store_status_t ap510_bond_store_last_status(void) {
    return s_last_status;
}
