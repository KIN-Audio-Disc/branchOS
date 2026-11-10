/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Block access to the on-board eMMC.
 *
 * The part is an ISSI IS21EF08G-JCLI - 8 Gbit (1 GB) eMMC on SDIO0, wired
 * 8-bit wide (AM_BSP_SDIO_BUS_WIDTH). It is the only mass storage on the
 * board: MRAM holds the application and the bond store, the APS51216N PSRAM on
 * MSPI0 is volatile scratch, and neither is anywhere near big enough for audio.
 *
 * This layer is deliberately just blocks. A filesystem goes on top of it, and
 * the same blocks are what a USB mass-storage class hands to a host, so the
 * device and the host see one medium rather than two views that can disagree.
 *
 * Blocks are 512 bytes. Reads and writes are synchronous and run on the calling
 * task; at 8 bits wide this is fast enough that the async variants are not
 * worth the completion plumbing until streaming playback needs them.
 */
#ifndef AP510_EMMC_STORE_H
#define AP510_EMMC_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    EMMC_STORE_OK = 0,
    EMMC_STORE_ERR_HOST,   /* no SDHC host instance */
    EMMC_STORE_ERR_CARD,   /* host found, card did not answer */
    EMMC_STORE_ERR_CONFIG, /* card answered, bus/speed setup rejected */
    EMMC_STORE_ERR_IO,     /* a transfer failed */
    EMMC_STORE_ERR_ARG,    /* caller passed a bad range or buffer */
} emmc_store_status_t;

/*
 * Bring up SDIO0 and the card, and leave it in the transfer state.
 *
 * Safe to call again: a second call re-initialises rather than failing, which
 * is what a USB host re-enumerating or a failed first attempt both want.
 */
emmc_store_status_t emmc_store_init(void);

/* True once init() has succeeded and the geometry below is valid. */
bool emmc_store_ready(void);

/* Card geometry, or zero before a successful init. */
uint32_t emmc_store_block_count(void);
uint32_t emmc_store_block_size(void);
uint64_t emmc_store_capacity_bytes(void);

/*
 * Transfer `count` blocks starting at `block`.
 *
 * The buffer must be 4-byte aligned and at least count * block_size bytes;
 * these go to a DMA engine, so a misaligned buffer is rejected rather than
 * quietly corrected. Ranges past the end of the card are rejected too.
 */
emmc_store_status_t emmc_store_read(uint32_t block, uint32_t count, void *buffer);
emmc_store_status_t emmc_store_write(uint32_t block, uint32_t count, const void *buffer);

/*
 * Prove the data path on real hardware: read the first block, then write a
 * signature to the last block and read it back.
 *
 * Enumerating the card only shows the command path works. Until something moves
 * data, the transfer path is not merely unverified - with --gc-sections it is
 * not even linked, so a broken read would not be discoverable at all.
 *
 * The last block is reserved for this on purpose. A filesystem is created below
 * it, so the round trip never lands on user data, and the signature doubles as
 * a marker that this device's storage has been through bring-up.
 */
emmc_store_status_t emmc_store_selftest(void);

/* Status of the last init or transfer, for HIL assertions and reporting. */
emmc_store_status_t emmc_store_last_status(void);

/* Transfer counters, for the same reason. */
uint32_t emmc_store_read_count(void);
uint32_t emmc_store_write_count(void);
uint32_t emmc_store_error_count(void);

#endif
