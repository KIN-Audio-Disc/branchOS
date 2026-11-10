/* SPDX-License-Identifier: BSD-3-Clause */
#include "emmc_store.h"

#include <stdio.h>
#include <string.h>

#include "am_bsp.h"
#include "am_mcu_apollo.h"

/*
 * Bus clock for the data phase.
 *
 * 48 MHz in default speed with an 8-bit bus is ~48 MB/s of headroom, far more
 * than MP3 playback or a USB mass-storage host will ask for, and it avoids the
 * tuning that HS200/HS400 require. Speed here is not the interesting problem;
 * getting the card enumerated reliably is.
 */
#define EMMC_BUS_CLOCK_HZ 48000000U

/*
 * The card is not guaranteed to answer the first CMD1. The spec allows up to a
 * second of busy after power-on, and the host controller may be probing before
 * the card's internal init finishes, so retry rather than declaring it absent.
 */
#define EMMC_FIND_RETRIES 128U

/*
 * The sync transfer calls pack two things into one uint32_t:
 *
 *   bits 31:16  blocks actually transferred
 *   bits 15:0   AM_HAL_STATUS_*
 *
 * am_hal_sdhc_xfer_data() ends with
 *   `return (ui32BlkNum - ui32BlkCnt) << 16 | AM_HAL_STATUS_SUCCESS;`
 * which the header documents only as "generic or interface specific status".
 * A successful single-block read therefore returns 0x00010000, not 0 - so
 * comparing the whole word against AM_HAL_STATUS_SUCCESS rejects every
 * successful transfer, and comparing it against a byte count rejects them too.
 *
 * Check both halves. The status alone would miss a short transfer, which is
 * precisely the failure the bond store's silent MRAM writes turned out to be.
 */
#define EMMC_XFER_BLOCKS(status) ((status) >> 16U)
#define EMMC_XFER_STATUS(status) ((status) & 0xFFFFU)

static am_hal_card_host_t *s_host;
static am_hal_card_t s_card;
static am_hal_card_info_t s_info;
static bool s_ready;
static emmc_store_status_t s_last_status = EMMC_STORE_OK;
static uint32_t s_read_count;
static uint32_t s_write_count;
static uint32_t s_error_count;

static emmc_store_status_t fail(emmc_store_status_t status, const char *what, uint32_t detail) {
    s_last_status = status;
    s_error_count++;
    printf("[ERROR] emmc: %s failed (status=%d hal=0x%08lx)\r\n", what, (int)status,
           (unsigned long)detail);
    return status;
}

emmc_store_status_t emmc_store_init(void) {
    uint32_t status;

    s_ready = false;
    memset(&s_card, 0, sizeof(s_card));
    memset(&s_info, 0, sizeof(s_info));

    /*
     * Pins first. The BSP knows the eMMC is on SDIO0 and 8 bits wide, so take
     * the width from it rather than restating it here - the board file is the
     * one thing guaranteed to match the schematic.
     */
    am_bsp_sdio_pins_enable(AM_BSP_SDIO_INSTANCE, AM_BSP_SDIO_BUS_WIDTH);

    /*
     * bReInit = true so a second call re-runs controller setup. Without it a
     * retry after a failed bring-up reuses the half-configured host and fails
     * the same way forever.
     */
    s_host = am_hal_get_card_host(AM_HAL_SDHC_CARD_HOST, true);
    if (s_host == NULL) {
        return fail(EMMC_STORE_ERR_HOST, "host find", 0U);
    }

    status = AM_HAL_STATUS_FAIL;
    for (uint32_t attempt = 0U; attempt < EMMC_FIND_RETRIES; ++attempt) {
        status = am_hal_card_host_find_card(s_host, &s_card);
        if (status == AM_HAL_STATUS_SUCCESS) {
            break;
        }
        am_hal_delay_us(10000U);
    }
    if (status != AM_HAL_STATUS_SUCCESS) {
        return fail(EMMC_STORE_ERR_CARD, "card find", status);
    }

    status = am_hal_card_init(&s_card, AM_HAL_CARD_TYPE_EMMC, NULL, AM_HAL_CARD_PWR_CTRL_NONE);
    if (status != AM_HAL_STATUS_SUCCESS) {
        return fail(EMMC_STORE_ERR_CARD, "card init", status);
    }

    /*
     * Width and speed are applied after init, not before: the card comes up in
     * 1-bit default speed and only accepts the wider bus once it has an RCA and
     * is in the transfer state.
     */
    status =
        am_hal_card_cfg_set(&s_card, AM_HAL_CARD_TYPE_EMMC, AM_BSP_SDIO_BUS_WIDTH,
                            EMMC_BUS_CLOCK_HZ, AM_HAL_HOST_BUS_VOLTAGE_1_8, AM_HAL_HOST_UHS_NONE);
    if (status != AM_HAL_STATUS_SUCCESS) {
        return fail(EMMC_STORE_ERR_CONFIG, "bus config", status);
    }

    status = am_hal_card_get_info(&s_card, &s_info);
    if ((status != AM_HAL_STATUS_SUCCESS) || (s_info.ui32BlkSize == 0U) ||
        (s_info.ui32MaxBlks == 0U)) {
        return fail(EMMC_STORE_ERR_CONFIG, "card info", status);
    }

    s_ready = true;
    s_last_status = EMMC_STORE_OK;
    printf("[INFO] emmc: %lu blocks x %lu bytes (%lu MB)\r\n", (unsigned long)s_info.ui32MaxBlks,
           (unsigned long)s_info.ui32BlkSize,
           (unsigned long)(emmc_store_capacity_bytes() / ((uint64_t)1024U * 1024U)));
    return EMMC_STORE_OK;
}

bool emmc_store_ready(void) {
    return s_ready;
}

uint32_t emmc_store_block_count(void) {
    return s_ready ? s_info.ui32MaxBlks : 0U;
}

uint32_t emmc_store_block_size(void) {
    return s_ready ? s_info.ui32BlkSize : 0U;
}

uint64_t emmc_store_capacity_bytes(void) {
    return s_ready ? ((uint64_t)s_info.ui32MaxBlks * s_info.ui32BlkSize) : 0U;
}

/*
 * Cache maintenance around DMA, for buffers that need it.
 *
 * Transfers are DMA, so the CPU's D-cache and the card can disagree: a dirty
 * line can land on top of freshly read data, and a write can transfer stale
 * memory. Only SSRAM is cached this way here - buffers below SSRAM_BASEADDR
 * need no maintenance, which is why the boot selftest worked before this
 * existed and why a FatFs buffer placed differently might not have.
 *
 * Ambiq's own FatFs driver applies exactly this address test, so the rule is
 * theirs rather than a guess.
 */
static void cache_clean(const void *buffer, uint32_t bytes) {
    if ((uint32_t)(uintptr_t)buffer < SSRAM_BASEADDR) {
        return;
    }
    am_hal_cachectrl_range_t range = {
        .ui32StartAddr = (uint32_t)(uintptr_t)buffer,
        .ui32Size = bytes,
    };
    am_hal_cachectrl_dcache_clean(&range);
}

static void cache_invalidate(const void *buffer, uint32_t bytes) {
    if ((uint32_t)(uintptr_t)buffer < SSRAM_BASEADDR) {
        return;
    }
    am_hal_cachectrl_range_t range = {
        .ui32StartAddr = (uint32_t)(uintptr_t)buffer,
        .ui32Size = bytes,
    };
    am_hal_cachectrl_dcache_invalidate(&range, false);
}

/*
 * Shared argument checking.
 *
 * The range check matters more than it looks: the HAL will happily issue a
 * transfer past the last block, and the card answers with an out-of-range error
 * that surfaces much later as a confusing I/O failure. Reject it here where the
 * caller's block number is still in hand.
 */
static bool arguments_valid(uint32_t block, uint32_t count, const void *buffer) {
    if (!s_ready || (buffer == NULL) || (count == 0U)) {
        return false;
    }
    if (((uintptr_t)buffer & 3U) != 0U) {
        return false;
    }
    if ((block > s_info.ui32MaxBlks) || (count > (s_info.ui32MaxBlks - block))) {
        return false;
    }
    return true;
}

emmc_store_status_t emmc_store_read(uint32_t block, uint32_t count, void *buffer) {
    if (!arguments_valid(block, count, buffer)) {
        s_last_status = EMMC_STORE_ERR_ARG;
        return EMMC_STORE_ERR_ARG;
    }

    const uint32_t bytes = count * s_info.ui32BlkSize;
    cache_clean(buffer, bytes);
    const uint32_t status = am_hal_card_block_read_sync(&s_card, block, count, (uint8_t *)buffer);
    cache_invalidate(buffer, bytes);
    if ((EMMC_XFER_STATUS(status) != AM_HAL_STATUS_SUCCESS) ||
        (EMMC_XFER_BLOCKS(status) != count)) {
        return fail(EMMC_STORE_ERR_IO, "read", status);
    }

    s_read_count++;
    s_last_status = EMMC_STORE_OK;
    return EMMC_STORE_OK;
}

emmc_store_status_t emmc_store_write(uint32_t block, uint32_t count, const void *buffer) {
    if (!arguments_valid(block, count, buffer)) {
        s_last_status = EMMC_STORE_ERR_ARG;
        return EMMC_STORE_ERR_ARG;
    }

    /*
     * The HAL takes a non-const buffer because the same entry point serves
     * reads; the write path does not modify it.
     */
    cache_clean(buffer, (uint32_t)count * s_info.ui32BlkSize);
    const uint32_t status = am_hal_card_block_write_sync(&s_card, block, count, (uint8_t *)buffer);
    if ((EMMC_XFER_STATUS(status) != AM_HAL_STATUS_SUCCESS) ||
        (EMMC_XFER_BLOCKS(status) != count)) {
        return fail(EMMC_STORE_ERR_IO, "write", status);
    }

    s_write_count++;
    s_last_status = EMMC_STORE_OK;
    return EMMC_STORE_OK;
}

/*
 * Signature written to the reserved last block. The generation counter makes a
 * stale readback distinguishable from a correct one: a card that returns the
 * previous contents rather than what was just written still matches a fixed
 * pattern, which is exactly the failure the MRAM bond store hid for weeks.
 */
#define EMMC_SIGNATURE_MAGIC 0x4B494E31UL /* "KIN1" */

static uint32_t s_selftest_generation;
/* DMA target, so keep it aligned and off the stack. */
static uint32_t s_selftest_buffer[512U / sizeof(uint32_t)] __attribute__((aligned(16)));

emmc_store_status_t emmc_store_selftest(void) {
    if (!s_ready) {
        return EMMC_STORE_ERR_CARD;
    }
    if (s_info.ui32BlkSize != sizeof(s_selftest_buffer)) {
        /* The buffer is one block; a card reporting anything else needs code. */
        return fail(EMMC_STORE_ERR_CONFIG, "selftest block size", s_info.ui32BlkSize);
    }

    emmc_store_status_t status = emmc_store_read(0U, 1U, s_selftest_buffer);
    if (status != EMMC_STORE_OK) {
        return status;
    }

    const uint32_t signature_block = s_info.ui32MaxBlks - 1U;
    const uint32_t generation = ++s_selftest_generation;

    memset(s_selftest_buffer, 0, sizeof(s_selftest_buffer));
    s_selftest_buffer[0] = EMMC_SIGNATURE_MAGIC;
    s_selftest_buffer[1] = generation;

    status = emmc_store_write(signature_block, 1U, s_selftest_buffer);
    if (status != EMMC_STORE_OK) {
        return status;
    }

    memset(s_selftest_buffer, 0, sizeof(s_selftest_buffer));
    status = emmc_store_read(signature_block, 1U, s_selftest_buffer);
    if (status != EMMC_STORE_OK) {
        return status;
    }

    if ((s_selftest_buffer[0] != EMMC_SIGNATURE_MAGIC) || (s_selftest_buffer[1] != generation)) {
        return fail(EMMC_STORE_ERR_IO, "selftest readback", s_selftest_buffer[0]);
    }

    printf("[INFO] emmc: selftest PASS (round trip on block %lu, generation %lu)\r\n",
           (unsigned long)signature_block, (unsigned long)generation);
    return EMMC_STORE_OK;
}

emmc_store_status_t emmc_store_last_status(void) {
    return s_last_status;
}

uint32_t emmc_store_read_count(void) {
    return s_read_count;
}

uint32_t emmc_store_write_count(void) {
    return s_write_count;
}

uint32_t emmc_store_error_count(void) {
    return s_error_count;
}
