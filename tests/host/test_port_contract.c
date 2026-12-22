/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * The port contract (docs/PORTS.md), made failable.
 *
 * docs/PORTS.md states, per port, which entry points the platform offers and
 * which seam is "the whole hardware boundary". Prose cannot keep that true on
 * its own: a renamed entry point, a changed argument list, or a vtable that
 * grew a field leaves the document lying and nothing red. This test is the
 * executable half of the document:
 *
 *   1. every entry point the document names is DECLARED with the signature the
 *      document quotes — a compile-time _Generic check, so a signature change
 *      fails the build of this file;
 *   2. the object that implements the port is on this target's link line, and
 *      the runtime block calls one cheap, pure function per port, so a removed
 *      *definition of a function this file calls* is an undefined symbol here
 *      rather than a document that lies later. The entry points that are not
 *      called are pinned at COMPILE time only: delete a definition and keep its
 *      declaration and this target still builds — that port's own test is what
 *      catches it, which is why docs/PORTS.md names one per port (§0);
 *   3. the seam vtables the document calls "the whole hardware boundary" have
 *      exactly the members it names, and nothing else (`sizeof` pin);
 *   4. the constants the document quotes (paths, identity, geometry, format
 *      version) are the values it states.
 *
 * WHAT THIS DOES NOT PROVE: behaviour. Each section of docs/PORTS.md names the
 * ctest that proves its port's behaviour; this file only keeps the contract's
 * names and seams from drifting away from the code underneath them. That is the
 * F-15 class the tree has already paid for once (a comment-pinned parity that
 * nothing checked).
 *
 * The transport glue (src/ble_mini_host.c) is deliberately HEADER-ONLY here:
 * it has no test, and cannot cheaply have one — docs/PORTS.md §8.1 records why
 * rather than papering over it with a stub set that asserts the stubs.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The six ports, in the order docs/PORTS.md presents them. */
#include "storage_lfs.h"   /* §1 storage/littlefs */
#include "catalog_mount.h" /* §2 catalog_mount */
#include "asset_store.h"   /* §3 asset_store */
#include "i2s_out.h"       /* §4 i2s_out */
#include "aic3204_i2c.h"   /* §5 aic3204 */
#include "ble_mini_host.h" /* §6 ble_mini_host (identity only — see above) */

/* ---- compile-time: declared signatures --------------------------------
 *
 * `ABI_IS(expr, type)` is 1 when `expr`'s type is exactly `type`. The
 * controlling expression is unevaluated, so these checks emit no relocation
 * and no symbol reference: they are pure compile-time pins.
 */
#define ABI_IS(expr, type)                                                                         \
    _Static_assert(_Generic((expr), type: 1, default: 0),                                          \
                   #expr " is not declared as " #type)

/* §1 storage/littlefs. */
ABI_IS(&kin_lfs_format, int (*)(kin_lfs_t *, kin_blockdev_io_t));
ABI_IS(&kin_lfs_mount, int (*)(kin_lfs_t *, kin_blockdev_io_t));
ABI_IS(&kin_lfs_unmount, void (*)(kin_lfs_t *));
ABI_IS(&kin_lfs_mounted, int (*)(const kin_lfs_t *));
ABI_IS(&kin_lfs_catalog_write, int (*)(kin_lfs_t *, const uint8_t *, uint32_t));
ABI_IS(&kin_lfs_catalog_size, int (*)(kin_lfs_t *, uint32_t *));
ABI_IS(&kin_lfs_catalog_read, int (*)(kin_lfs_t *, uint32_t, uint8_t *, uint32_t));
ABI_IS(&kin_lfs_log_append, int (*)(kin_lfs_t *, const uint8_t *, uint32_t));
ABI_IS(&kin_lfs_log_read, int (*)(kin_lfs_t *, uint32_t, uint8_t *, uint32_t, uint32_t *));
ABI_IS(&kin_lfs_file_size, int (*)(kin_lfs_t *, const char *, uint32_t *));
ABI_IS(&kin_lfs_stream_open,
       int (*)(kin_lfs_t *, const char *, kin_lfs_stream_t *, uint8_t *, uint32_t, uint32_t *));
ABI_IS(&kin_lfs_stream_seek, int (*)(kin_lfs_t *, kin_lfs_stream_t *, uint32_t));
ABI_IS(&kin_lfs_stream_read, int (*)(kin_lfs_t *, kin_lfs_stream_t *, uint8_t *, uint32_t));
ABI_IS(&kin_lfs_stream_close, void (*)(kin_lfs_t *, kin_lfs_stream_t *));
ABI_IS(&kin_lfs_stream_buffer_bytes, uint32_t (*)(const kin_lfs_t *));

/* §2 catalog_mount. */
ABI_IS(&kin_catalog_mount, int (*)(kin_catalog_io_t, uint32_t, kin_catalog_t *));
ABI_IS(&kin_catalog_unmount, void (*)(kin_catalog_t *));
ABI_IS(&kin_catalog_row_at, int (*)(kin_catalog_t *, uint32_t, kin_catalog_row_t *));
ABI_IS(&kin_catalog_first_row, int (*)(kin_catalog_t *, kin_catalog_row_t *));
ABI_IS(&kin_catalog_string_at,
       int (*)(const kin_catalog_t *, uint32_t, uint8_t, uint8_t *, uint32_t, uint32_t *));

/* §3 asset_store. */
ABI_IS(&kin_asset_store_bind,
       int (*)(kin_asset_store_t *, kin_lfs_t *, uint8_t *, uint32_t));
ABI_IS(&kin_asset_manifest_count, int (*)(const kin_asset_store_t *, uint32_t *));
ABI_IS(&kin_asset_lookup, int (*)(const kin_asset_store_t *, uint32_t, kin_asset_t *));
ABI_IS(&kin_asset_verify, int (*)(const kin_asset_store_t *, kin_asset_check_t *));
ABI_IS(&kin_asset_read_begin,
       int (*)(const kin_asset_store_t *, const kin_asset_t *, kin_asset_reader_t *));
ABI_IS(&kin_asset_read,
       int (*)(const kin_asset_store_t *, kin_asset_reader_t *, uint8_t *, uint32_t));
ABI_IS(&kin_asset_read_end, void (*)(const kin_asset_store_t *, kin_asset_reader_t *));
ABI_IS(&kin_asset_stream_buffer_bytes, uint32_t (*)(const kin_lfs_t *));

/* §4 i2s_out. */
ABI_IS(&i2s_out_plan_clock, i2s_out_clock_plan_t (*)(uint32_t));
ABI_IS(&i2s_out_plan_clock_integer_only, i2s_out_clock_plan_t (*)(uint32_t));
ABI_IS(&i2s_out_register_values, i2s_out_regs_t (*)(const i2s_out_clock_plan_t *));
ABI_IS(&i2s_out_build_config, i2s_out_config_t (*)(uint32_t));
ABI_IS(&i2s_out_init, void (*)(i2s_out_t *, const i2s_out_hal_t *));
ABI_IS(&i2s_out_start, i2s_out_status_t (*)(i2s_out_t *, uint32_t));
ABI_IS(&i2s_out_stop, void (*)(i2s_out_t *));
ABI_IS(&i2s_out_write, size_t (*)(i2s_out_t *, const int16_t *, size_t));
ABI_IS(&i2s_out_dma_event, bool (*)(i2s_out_t *, native_event_type_t, native_mailbox_t *));
ABI_IS(&i2s_out_ready, bool (*)(const i2s_out_t *));

/* §5 aic3204. */
ABI_IS(&aic3204_i2c_run_sequence,
       aic3204_status_t (*)(const aic3204_i2c_hal_t *, const aic3204_reg_step_t *, size_t,
                            aic3204_init_report_t *));
ABI_IS(&aic3204_i2c_init,
       aic3204_status_t (*)(const aic3204_i2c_hal_t *, aic3204_init_report_t *));
ABI_IS(&aic3204_plan_dividers,
       aic3204_status_t (*)(uint32_t, uint32_t, aic3204_divider_plan_t *));
ABI_IS(&aic3204_decode_image,
       void (*)(const aic3204_reg_step_t *, size_t, aic3204_reg_image_t *));
ABI_IS(&aic3204_image_fs_hz, uint32_t (*)(const aic3204_reg_image_t *, uint32_t));

/* §6 ble_mini_host (the two entry points the platform exposes; the stack under
 * them is proved by the miniBLE test, docs/PORTS.md §6). */
ABI_IS(&ble_mini_host_init, int (*)(void));
ABI_IS(&ble_mini_host_poll, void (*)(void));

/* ---- compile-time: the seam vtables -----------------------------------
 *
 * docs/PORTS.md calls each of these "the whole hardware boundary" (or, for the
 * block device, the media seam). A member added to one of them is a new
 * hardware assumption on the platform side, so the count is pinned here: the
 * document's claim and the struct must change together.
 *
 * Never defined: referenced only in unevaluated operands.
 */
extern kin_blockdev_io_t g_port_blockdev_seam;
extern kin_catalog_io_t g_port_catalog_seam;
extern aic3204_i2c_hal_t g_port_aic3204_seam;
extern i2s_out_hal_t g_port_i2s_seam;

#define SEAM_IS(member, type) ABI_IS(&(member), type)

/* §1: read / write / erase / geometry / ctx — the medium states its own
 * geometry rather than the filesystem assuming one. */
SEAM_IS(g_port_blockdev_seam.read, int (**)(void *, uint32_t, uint8_t *, uint32_t));
SEAM_IS(g_port_blockdev_seam.write, int (**)(void *, uint32_t, const uint8_t *, uint32_t));
SEAM_IS(g_port_blockdev_seam.erase, int (**)(void *, uint32_t, uint32_t));
SEAM_IS(g_port_blockdev_seam.geom, kin_block_geometry_t *);
_Static_assert(sizeof(kin_blockdev_io_t) == 3 * sizeof(void *) + sizeof(kin_block_geometry_t) +
                                                     sizeof(void *),
               "kin_blockdev_io_t gained or lost a member (docs/PORTS.md §1)");

/* §2: read / capacity / ctx — and nothing that could write. The mount is
 * read-only by construction, not by discipline (src/catalog_mount.h:128-133). */
SEAM_IS(g_port_catalog_seam.read, int (**)(void *, uint32_t, uint8_t *, uint32_t));
SEAM_IS(g_port_catalog_seam.capacity, uint32_t (**)(void *));
_Static_assert(sizeof(kin_catalog_io_t) == 3 * sizeof(void *),
               "kin_catalog_io_t gained or lost a member (docs/PORTS.md §2)");

/* §5: select_page + write_reg + context. Two functions is the entire codec
 * boundary; the sequence and the page cache are above it and host-tested. */
SEAM_IS(g_port_aic3204_seam.select_page, aic3204_status_t (**)(void *, uint8_t));
SEAM_IS(g_port_aic3204_seam.write_reg, aic3204_status_t (**)(void *, uint8_t, uint8_t));
_Static_assert(sizeof(aic3204_i2c_hal_t) == 3 * sizeof(void *),
               "aic3204_i2c_hal_t gained or lost a member (docs/PORTS.md §5)");

/* §4: configure / start / stop / submit + context — the DMA boundary. */
SEAM_IS(g_port_i2s_seam.configure,
        i2s_out_status_t (**)(void *, const i2s_out_config_t *));
SEAM_IS(g_port_i2s_seam.start, i2s_out_status_t (**)(void *));
SEAM_IS(g_port_i2s_seam.stop, i2s_out_status_t (**)(void *));
SEAM_IS(g_port_i2s_seam.submit,
        i2s_out_status_t (**)(void *, const int16_t *, uint16_t, uint8_t));
_Static_assert(sizeof(i2s_out_hal_t) == 5 * sizeof(void *),
               "i2s_out_hal_t gained or lost a member (docs/PORTS.md §4)");

/* ---- runtime: the definitions, and the quoted constants ---------------- */

static int g_checks;
static int g_failures;

static void check(int ok, const char *what) {
    g_checks++;
    if (!ok) {
        g_failures++;
        printf("port_contract: FAIL %s\n", what);
    }
}

static void check_name(const char *actual, const char *expected, const char *what) {
    check(actual != NULL && strcmp(actual, expected) == 0, what);
    if (actual != NULL && strcmp(actual, expected) != 0) {
        printf("port_contract:   expected %s, got %s\n", expected, actual);
    }
}

int main(void) {
    printf("\n=== Port contract (docs/PORTS.md) ===\n\n");

    /* §1: the two fixed names and the write-once refusal's name. Each of these
     * calls a function defined in src/storage_lfs.c, so this block is also the
     * link proof that the port is in the build. */
    check_name(kin_lfs_status_name(KIN_LFS_ERR_READONLY), "KIN_LFS_ERR_READONLY",
               "storage: the write-once refusal is named");
    check_name(kin_lfs_status_name(KIN_LFS_ERR_TORN), "KIN_LFS_ERR_TORN",
               "storage: a torn record is named");
    check(strcmp(KIN_LFS_CATALOG_PATH, "/catalog.pica") == 0, "storage: catalog path");
    check(strcmp(KIN_LFS_LOG_PATH, "/user.log") == 0, "storage: log path");
    check(kin_lfs_cache_size_for(256U) >= 256U, "storage: cache_size serves a 256-byte page");

    /* §2: the format the document claims (pica v3), and a refusal's name. */
    check_name(kin_catalog_status_name(KIN_CATALOG_ERR_MAGIC), "KIN_CATALOG_ERR_MAGIC",
               "catalog: a not-a-pack refusal is named");
    check(KIN_CATALOG_VERSION == 3U, "catalog: version is the pica v3 it mirrors");
    check(KIN_CATALOG_FRAME_AUDIO == 0x000AU &&
              KIN_CATALOG_AUDIO_PAYLOAD_SIZE == 12U,
          "catalog: AUDIO is one 12-byte frame at 0x000A");
    check(KIN_CATALOG_MAGIC0 == (uint8_t)'P' && KIN_CATALOG_MAGIC3 == (uint8_t)'A',
          "catalog: magic spells the pack identity");

    /* §3: the index geometry the document quotes, and a refusal's name. */
    check_name(kin_asset_status_name(KIN_ASSET_ERR_SIZE), "KIN_ASSET_ERR_SIZE",
               "asset: a wrong-length refusal is named");
    check(KIN_ASSET_INDEX_HEADER_SIZE == 16U && KIN_ASSET_INDEX_ENTRY_SIZE == 40U,
          "asset: /audio.index is a 16-byte header plus 40-byte entries");

    /* §4: the geometry the document quotes, produced by the plan it names. */
    {
        const i2s_out_clock_plan_t plan = i2s_out_plan_clock(I2S_OUT_FS_HZ);
        check(I2S_OUT_CHANNELS == 2U && I2S_OUT_BITS_PER_SAMPLE == 16U,
              "i2s: 16-bit stereo");
        check(plan.exact && plan.fs_hz == 48000U, "i2s: the plan is exact at 48 kHz");
    }

    /* §5: the codec's clock relation, from the constants the document quotes. */
    {
        aic3204_divider_plan_t plan;
        memset(&plan, 0, sizeof(plan));
        check(aic3204_plan_dividers(AIC3204_MCLK_HZ, AIC3204_FS_HZ, &plan) == AIC3204_OK,
              "aic3204: a divider plan exists for the board's MCLK");
        check(plan.exact && plan.fs_hz == AIC3204_FS_HZ,
              "aic3204: the plan is exact at the documented rate");
    }

    /* §6: the advertised identity the document quotes (header constant only —
     * the glue is not linked, docs/PORTS.md §8.1). */
    check(strcmp(BLE_MINI_HOST_NAME, "KIN Media") == 0, "transport: advertised name");
    check(BLE_MINI_HOST_ADV_INTERVAL_MS == 100U, "transport: advertising cadence");

    printf("port_contract: %d checks, %d failures\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
