/* test_storage_powercut.c — the power-cut gate for src/storage_lfs.c.
 *
 * The question: if the device stops accepting writes at an arbitrary point,
 * does the filesystem come back with (a) a successful mount, (b) every record
 * that was committed before the cut, and (c) the record that was in flight
 * absent rather than half-valid?
 *
 * The method is exhaustive, not sampled. One clean burst is run first to count
 * the mutation operations it costs — every program and every erase, in order.
 * Then, for every N from 1 to that count, the device is freshly formatted,
 * provisioned with the same catalog, and the same burst is replayed with the
 * Nth mutation failing: after that the device is dead, as it would be with the
 * rail down. The write that dies is torn — half of its bytes land before the
 * failure — because a clean refusal is the easy case and a partial program is
 * the one that actually happens.
 *
 * Both geometries are swept, because the page is what littlefs programs
 * through and cache_size is now derived from it (src/storage_lfs.h):
 *
 *   - 256-byte pages, 4 KiB blocks — the host fake the rest of the suite uses;
 *   - 4 KiB pages, 128 KiB blocks — the ULP NAND shape of the product media.
 *
 * A larger page means littlefs gathers more before each program, so the cut
 * points are not in the same places; a sweep at one geometry is not evidence
 * for the other. Each sweep re-derives its own op count and prints its own
 * result.
 *
 * The cut is modelled honestly in RAM too: after the failure the `kin_lfs_t`
 * is memset to zero instead of unmounted. A power cut does not give littlefs
 * the chance to write anything on the way out, and unmounting would.
 *
 * The fake is duplicated from tests/host/test_storage_lfs.c rather than
 * factored into a shared header: the fault injector is a test instrument and
 * this stage's contract names exactly two test files for the storage layer.
 */
#include "storage_lfs.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The geometries swept. Both must fit MAX_DEVICE_BYTES below. */
typedef struct geometry {
    const char *name;
    uint32_t blocks;
    uint32_t block_bytes;
    uint32_t page_bytes;
    uint32_t erase_bytes;
} geometry_t;

static const geometry_t g_geometries[] = {
    {"256 B pages / 4 KiB blocks", 64u, 4096u, 256u, 4096u},
    {"4 KiB pages / 128 KiB blocks", 16u, 131072u, 4096u, 131072u},
};

#define GEOMETRY_COUNT ((uint32_t)(sizeof(g_geometries) / sizeof(g_geometries[0])))

/* One binary, one geometry per CTest row. No argument means the original full
 * sweep (both geometries in one process); `--list` and `--counts` are the
 * cheap partition proof the union row uses. `--summary-file=PATH` records the
 * machine-readable counts of a row so the union row can prove that the two
 * rows together swept every cut point of the old full test. */
static const char *g_summary_file;

#define MAX_DEVICE_BYTES (16u * 131072u)
#define MAX_BLOCKS ((uint32_t)128)

/* Records in one burst. Large enough that the metadata block fills and littlefs
 * compacts — a compaction erase is exactly the operation a cut must survive —
 * and small enough that sweeping every operation in it stays a host test. With
 * 96 records the burst costs roughly a thousand mutation ops, so the sweep is
 * about a thousand formats and replays. */
#define BURST_RECORDS ((uint32_t)96)
#define MAX_OPS ((uint32_t)16384)

/* ---- the instrumented RAM fake ----

 * Modes:
 *   d->fail_at == 0        every mutation succeeds
 *   d->fail_at == N        the Nth mutation and every one after it fails
 *   d->torn == 1           a failing program lands half its bytes first
 */
typedef struct ram_disk {
    uint8_t *mem;
    uint32_t size;
    kin_block_geometry_t geom;
    uint32_t prog_hi[MAX_BLOCKS];
    uint32_t ops; /* mutation ops attempted since the counter was zeroed */
    uint32_t writes;
    uint32_t erases;
    uint32_t torn_bytes;
    int fail_at;
    int torn;
    int powered_off;
    uint32_t prog_refused;
} ram_disk_t;

static uint8_t g_op_kind[MAX_OPS]; /* 1 = program, 2 = erase, per op index */

static int ram_read(void *ctx, uint32_t addr, uint8_t *out, uint32_t len) {
    ram_disk_t *d = (ram_disk_t *)ctx;
    if (d == NULL || (out == NULL && len != 0u)) {
        return -1;
    }
    if (addr > d->size || len > d->size - addr) {
        return -1;
    }
    if (len != 0u) {
        memcpy(out, d->mem + addr, (size_t)len);
    }
    return 0;
}

/* Returns 1 when this mutation is allowed to land. */
static int mutation_allowed(ram_disk_t *d, uint8_t kind) {
    d->ops++;
    if (d->ops <= MAX_OPS) {
        g_op_kind[d->ops - 1u] = kind;
    }
    if (d->powered_off != 0) {
        return 0;
    }
    if (d->fail_at > 0 && d->ops >= (uint32_t)d->fail_at) {
        d->powered_off = 1;
        return 0;
    }
    return 1;
}

static int ram_write(void *ctx, uint32_t addr, const uint8_t *in, uint32_t len) {
    ram_disk_t *d = (ram_disk_t *)ctx;
    uint32_t blk;
    uint32_t off;
    if (d == NULL || (in == NULL && len != 0u)) {
        return -1;
    }
    if (addr > d->size || len > d->size - addr) {
        return -1;
    }
    if ((addr % d->geom.page_size) != 0u || (len % d->geom.page_size) != 0u) {
        return -1;
    }
    blk = addr / d->geom.block_size;
    off = addr % d->geom.block_size;
    if (blk >= MAX_BLOCKS || len > d->geom.block_size - off) {
        return -1;
    }
    d->writes++;
    if (mutation_allowed(d, 1u) == 0) {
        if (d->torn != 0 && len != 0u) {
            /* A partial program: some of the page made it, then the rail dropped.
             * Not page-granular and not aligned — real flash does not promise
             * anything better. */
            uint32_t keep = len / 2u;
            if (keep == 0u) {
                keep = 1u;
            }
            memcpy(d->mem + addr, in, (size_t)keep);
            if (off + keep > d->prog_hi[blk]) {
                d->prog_hi[blk] = off + keep;
            }
            d->torn_bytes += keep;
        }
        return -1;
    }
    if (off < d->prog_hi[blk]) {
        d->prog_refused++;
        return -1;
    }
    if (len != 0u) {
        memcpy(d->mem + addr, in, (size_t)len);
    }
    d->prog_hi[blk] = off + len;
    return 0;
}

static int ram_erase(void *ctx, uint32_t addr, uint32_t len) {
    ram_disk_t *d = (ram_disk_t *)ctx;
    uint32_t blk;
    if (d == NULL) {
        return -1;
    }
    if (addr > d->size || len > d->size - addr) {
        return -1;
    }
    if ((addr % d->geom.erase_size) != 0u || (len % d->geom.erase_size) != 0u) {
        return -1;
    }
    d->erases++;
    if (mutation_allowed(d, 2u) == 0) {
        return -1; /* a cut during an erase leaves the block "undefined"; unchanged
                       is the conservative model and the harder one to recover */
    }
    for (blk = addr / d->geom.block_size;
         blk < (addr + len) / d->geom.block_size && blk < MAX_BLOCKS; blk++) {
        d->prog_hi[blk] = 0;
    }
    memset(d->mem + addr, 0xFF, (size_t)len);
    return 0;
}

static kin_blockdev_io_t ram_io(ram_disk_t *d) {
    kin_blockdev_io_t io;
    io.read = ram_read;
    io.write = ram_write;
    io.erase = ram_erase;
    io.geom = d->geom;
    io.ctx = d;
    return io;
}

static void ram_init(ram_disk_t *d, uint8_t *mem, const geometry_t *g) {
    uint32_t bytes = g->blocks * g->block_bytes;
    memset(d, 0, sizeof(*d));
    memset(mem, 0xFF, (size_t)bytes);
    d->mem = mem;
    d->size = bytes;
    d->geom.capacity = bytes;
    d->geom.block_size = g->block_bytes;
    d->geom.page_size = g->page_bytes;
    d->geom.erase_size = g->erase_bytes;
}

/* ---- tiny assertion harness ---- */

static int g_failures;
static long g_checks;

static void check(int cond, const char *what) {
    g_checks++;
    if (cond == 0) {
        g_failures++;
        printf("powercut: FAIL %s\n", what);
    }
}

static void fail_status(int got, int want, const char *what) {
    g_checks++;
    if (got != want) {
        g_failures++;
        printf("powercut: FAIL %s (got %s, want %s)\n", what, kin_lfs_status_name(got),
               kin_lfs_status_name(want));
    }
}

/* Every row prints its counts; CTest rows also append them to a per-row file
 * so the fast union row can check the partition without repeating the sweep. */
static void emit_summary(const char *line) {
    printf("%s\n", line);
    if (g_summary_file != NULL) {
        FILE *f = fopen(g_summary_file, "a");
        if (f == NULL) {
            g_failures++;
            printf("powercut: FAIL cannot write summary file %s\n", g_summary_file);
            return;
        }
        fprintf(f, "%s\n", line);
        fclose(f);
    }
}

/* ---- the burst ----
 *
 * Record i has a length and content derived from i alone, so "record i is
 * present and whole" is a check any replay can repeat without carrying a
 * saved copy of the log. */
static uint32_t record_len(uint32_t i) {
    return 40u + (i % 100u);
}

static void record_fill(uint8_t *buf, uint32_t i) {
    uint32_t n = record_len(i);
    uint32_t k;
    for (k = 0; k < n; k++) {
        buf[k] = (uint8_t)((i * 31u + k * 37u + (k >> 3)) & 0xFFu);
    }
}

/* The catalog is written before the burst and must be untouched by it: a
 * power cut in the log is not allowed to cost the read-only file. */
static uint8_t g_catalog[4096];

static void catalog_fill(void) {
    uint32_t i;
    for (i = 0; i < sizeof(g_catalog); i++) {
        g_catalog[i] = (uint8_t)((0x5Au + i * 17u) & 0xFFu);
    }
}

/* Format, mount and provision: the state every sweep iteration starts from. */
static void provision(ram_disk_t *d, kin_lfs_t *fs, const char *what) {
    memset(fs, 0, sizeof(*fs));
    fail_status(kin_lfs_format(fs, ram_io(d)), KIN_LFS_OK, what);
    fail_status(kin_lfs_catalog_write(fs, g_catalog, (uint32_t)sizeof(g_catalog)), KIN_LFS_OK,
                "provision: catalog");
}

/* Replay the burst under the armed injector. Returns the number of records
 * whose append returned OK — the committed prefix, by definition of this
 * module's contract, since kin_lfs_log_append returns only after the commit. */
static uint32_t run_burst(kin_lfs_t *fs, int *first_error) {
    uint8_t payload[KIN_LFS_LOG_MAX_PAYLOAD];
    uint32_t i;
    *first_error = KIN_LFS_OK;
    for (i = 0; i < BURST_RECORDS; i++) {
        uint32_t len = record_len(i);
        int rc;
        record_fill(payload, i);
        rc = kin_lfs_log_append(fs, payload, len);
        if (rc != KIN_LFS_OK) {
            *first_error = rc;
            return i;
        }
    }
    return BURST_RECORDS;
}

/* The cost of one clean burst, measured the same way in the sweep's pass 0 and
 * in `--counts`. This is the exhaustive set of cut points the sweep must cover:
 * every program and every erase, in order, not a sample. */
typedef struct burst_cost {
    uint32_t ops;
    uint32_t writes;
    uint32_t erases;
    uint32_t prog_refused;
} burst_cost_t;

/* `fs` is the caller's stable object: src/storage_lfs.c keeps a single-owner
 * pointer, so a temporary here would dangle and the next format would be
 * refused as BUSY. */
static void measure_burst(const geometry_t *g, uint8_t *mem, kin_lfs_t *fs, burst_cost_t *out,
                          int *err) {
    ram_disk_t d;
    ram_init(&d, mem, g);
    provision(&d, fs, "pass 0: format");
    d.ops = 0;
    d.writes = 0;
    d.erases = 0;
    check(run_burst(fs, err) == BURST_RECORDS, "pass 0: the clean burst commits");
    fail_status(*err, KIN_LFS_OK, "pass 0: no error in a clean burst");
    out->ops = d.ops;
    out->writes = d.writes;
    out->erases = d.erases;
    out->prog_refused = d.prog_refused;
}

/* One geometry, swept end to end: count the ops of a clean burst, then fail the
 * Nth mutation for every N and check the three properties after each cut. */
static void sweep_geometry(const geometry_t *g, uint8_t *mem) {
    ram_disk_t d;
    kin_lfs_t fs;
    uint8_t payload[KIN_LFS_LOG_MAX_PAYLOAD];
    uint8_t back[KIN_LFS_LOG_MAX_PAYLOAD];
    uint8_t catalog_back[sizeof(g_catalog)];
    uint32_t ops_clean;
    uint32_t n;
    uint32_t swept = 0;
    uint32_t cuts_in_write = 0;
    uint32_t cuts_in_erase = 0;
    uint32_t absent_clean = 0;
    uint32_t absent_torn = 0;
    uint32_t late_commits = 0;
    uint32_t torn_on_media = 0;
    uint32_t tail_bytes = 0;
    uint32_t prog_refused_before = 0;
    long checks_before = g_checks;
    int failures_before = g_failures;
    int err = 0;

    printf("powercut: --- geometry: %s, %u blocks of %u B, %u B pages, %u B erase ---\n", g->name,
           (unsigned)g->blocks, (unsigned)g->block_bytes, (unsigned)g->page_bytes,
           (unsigned)g->erase_bytes);

    /* ---- pass 0: how many mutation operations does a clean burst cost? ---- */
    {
        burst_cost_t cost;
        measure_burst(g, mem, &fs, &cost, &err);
        ops_clean = cost.ops;
        prog_refused_before = cost.prog_refused;
        printf("powercut: %s: clean burst of %u records costs %u mutation ops "
               "(%u programs, %u erases)\n",
               g->name, (unsigned)BURST_RECORDS, (unsigned)ops_clean, (unsigned)cost.writes,
               (unsigned)cost.erases);
        check(ops_clean > 0u, "the burst touches the device");
        check(ops_clean <= MAX_OPS, "the burst fits the op-kind table");
        check(cost.erases > 0u, "the burst contains at least one erase to cut");
    }

    /* Every op index in the sweep must land on a real program or erase. */
    for (n = 0; n < ops_clean && n < MAX_OPS; n++) {
        if (g_op_kind[n] == 2u) {
            cuts_in_erase++;
        } else {
            cuts_in_write++;
        }
    }
    printf("powercut: %s: op mix to be swept: %u programs, %u erases\n", g->name,
           (unsigned)cuts_in_write, (unsigned)cuts_in_erase);
    check(cuts_in_write + cuts_in_erase == ops_clean, "every op is classified");

    /* ---- the sweep: fail the Nth mutation of the burst, for every N ---- */
    for (n = 1; n <= ops_clean; n++) {
        uint32_t committed;
        uint32_t count = 0;
        uint32_t bytes = 0;
        uint32_t i;
        int append_error = KIN_LFS_OK;

        ram_init(&d, mem, g);
        provision(&d, &fs, "sweep: format");

        /* Arm the cut: from the Nth program or erase on, the device is dead. */
        d.ops = 0;
        d.fail_at = (int)n;
        d.torn = 1;

        {
            uint32_t torn_before = d.torn_bytes;
            committed = run_burst(&fs, &append_error);
            if (d.torn_bytes > torn_before) {
                torn_on_media++;
            }
        }
        check(append_error != KIN_LFS_OK, "every arming point actually stops the burst");
        check(committed <= BURST_RECORDS, "the committed prefix is inside the burst");

        /* Power cut: RAM is gone. No unmount, no flush, no final write. */
        memset(&fs, 0, sizeof(fs));
        /* Power restored: the device answers again, with whatever it kept. */
        d.fail_at = 0;
        d.torn = 0;
        d.powered_off = 0;

        /* (a) the filesystem mounts. */
        if (kin_lfs_mount(&fs, ram_io(&d)) != KIN_LFS_OK) {
            g_failures++;
            printf("powercut: FAIL N=%u: remount refused\n", (unsigned)n);
            continue;
        }
        g_checks++;
        swept++;

        /* The read-only catalog was committed before the burst: intact. */
        memset(catalog_back, 0, sizeof(catalog_back));
        if (kin_lfs_catalog_read(&fs, 0u, catalog_back, (uint32_t)sizeof(catalog_back)) !=
                KIN_LFS_OK ||
            memcmp(catalog_back, g_catalog, sizeof(g_catalog)) != 0) {
            g_failures++;
            printf("powercut: FAIL N=%u: the catalog did not survive\n", (unsigned)n);
        }

        /* (b) every record committed before the cut is present, whole, in order. */
        fail_status(kin_lfs_log_count(&fs, &count), KIN_LFS_OK, "count after remount");
        if (count < committed) {
            g_failures++;
            printf("powercut: FAIL N=%u: %u records committed but only %u present\n", (unsigned)n,
                   (unsigned)committed, (unsigned)count);
        }
        if (count > committed + 1u) {
            g_failures++;
            printf("powercut: FAIL N=%u: %u records present, only %u committed\n", (unsigned)n,
                   (unsigned)count, (unsigned)committed);
        }
        for (i = 0; i < count && i < BURST_RECORDS; i++) {
            uint32_t got = 0;
            int rc;
            record_fill(payload, i);
            memset(back, 0, sizeof(back));
            rc = kin_lfs_log_read(&fs, i, back, sizeof(back), &got);
            if (rc != KIN_LFS_OK || got != record_len(i) || memcmp(back, payload, got) != 0) {
                g_failures++;
                printf("powercut: FAIL N=%u: record %u (of %u) is not what was "
                       "committed (%s, %u bytes)\n",
                       (unsigned)n, (unsigned)i, (unsigned)count, kin_lfs_status_name(rc),
                       (unsigned)got);
                break;
            }
        }
        if (count == committed + 1u) {
            /* The commit landed and the error came after it. Legal, and it is still
             * a whole record: the check below proves it. */
            late_commits++;
        }

        /* (c) the record in flight is absent, not half-valid. */
        if (count == committed) {
            uint32_t got = 0;
            int rc = kin_lfs_log_read(&fs, committed, back, sizeof(back), &got);
            if (rc == KIN_LFS_OK) {
                g_failures++;
                printf("powercut: FAIL N=%u: the torn record reads back as valid\n", (unsigned)n);
            } else if (rc == KIN_LFS_ERR_RANGE) {
                absent_clean++;
            } else if (rc == KIN_LFS_ERR_TORN) {
                absent_torn++;
            } else {
                g_failures++;
                printf("powercut: FAIL N=%u: the torn record reports %s\n", (unsigned)n,
                       kin_lfs_status_name(rc));
            }
        }

        /* Evidence, not an assertion: a physical tail past the valid frames would
         * be the torn record's bytes kept by the device and refused by the reader.
         * littlefs' commit ordering is what keeps this at zero — the file size only
         * moves in a metadata commit whose CRC either lands or does not — and the
         * reader's framing check is the second line. The torn bytes themselves are
         * on the media either way; `torn_on_media` counts the cuts that left them. */
        if (kin_lfs_log_bytes(&fs, &bytes) == KIN_LFS_OK) {
            uint32_t framed = 0;
            for (i = 0; i < count; i++) {
                framed += KIN_LFS_LOG_HEADER_SIZE + record_len(i);
            }
            g_checks++;
            if (bytes < framed) {
                g_failures++;
                printf("powercut: FAIL N=%u: %u valid records need %u bytes but the "
                       "file is %u\n",
                       (unsigned)n, (unsigned)count, (unsigned)framed, (unsigned)bytes);
            }
            tail_bytes += bytes - framed;
        }

        /* Recovery, not merely readability: the very next append after the power
         * comes back must commit. This is the check that catches a filesystem that
         * survives a cut only until it has to write again — a torn page left behind
         * on the media that littlefs would program over instead of erasing shows up
         * here, because the fake refuses to program the same bytes twice. */
        {
            uint32_t post_len = record_len(BURST_RECORDS + 1u);
            uint32_t got = 0;
            g_checks++;
            record_fill(payload, BURST_RECORDS + 1u);
            if (kin_lfs_log_append(&fs, payload, post_len) != KIN_LFS_OK) {
                g_failures++;
                printf("powercut: FAIL N=%u: the first append after recovery failed\n",
                       (unsigned)n);
            } else {
                uint32_t after = 0;
                memset(back, 0, sizeof(back));
                if (kin_lfs_log_count(&fs, &after) != KIN_LFS_OK || after != count + 1u ||
                    kin_lfs_log_read(&fs, count, back, sizeof(back), &got) != KIN_LFS_OK ||
                    got != post_len || memcmp(back, payload, got) != 0) {
                    g_failures++;
                    printf("powercut: FAIL N=%u: the post-recovery record did not land "
                           "whole (%u records after, expected %u)\n",
                           (unsigned)n, (unsigned)after, (unsigned)(count + 1u));
                }
            }
        }

        kin_lfs_unmount(&fs);
    }

    check(d.prog_refused == prog_refused_before,
          "no replay tried to reprogram a written byte (the device never had to "
          "refuse a program)");

    printf("powercut: %s: swept %u of %u cut points (%u programs, %u erases): "
           "%u left a half-programmed page on the media, %u in-flight records "
           "were absent at a clean end, %u were refused as torn, %u commits "
           "landed but reported the error, %u bytes of torn tail ever became "
           "part of a file\n",
           g->name, (unsigned)swept, (unsigned)ops_clean, (unsigned)cuts_in_write,
           (unsigned)cuts_in_erase, (unsigned)torn_on_media, (unsigned)absent_clean,
           (unsigned)absent_torn, (unsigned)late_commits, (unsigned)tail_bytes);
    check(swept == ops_clean, "every cut point was exercised");
    check(absent_clean + absent_torn + late_commits == ops_clean,
          "every cut point either lost the in-flight record or committed it "
          "whole");
    check(torn_on_media > 0u,
          "the cut really did tear pages: a partial program, not a clean refusal");
    check(tail_bytes == 0u, "no torn tail ever became part of a file: littlefs' commit ordering "
                            "keeps the file size at the last good commit");
    printf("powercut: %s: %ld checks, %d failures\n", g->name, g_checks - checks_before,
           g_failures - failures_before);
    {
        char line[512];
        snprintf(line, sizeof(line),
                 "powercut: SUMMARY geometry=%u swept=%u ops=%u programs=%u erases=%u "
                 "checks=%ld failures=%d burst=%u max_ops=%u",
                 (unsigned)(g - g_geometries), (unsigned)swept, (unsigned)ops_clean,
                 (unsigned)cuts_in_write, (unsigned)cuts_in_erase, g_checks - checks_before,
                 g_failures - failures_before, (unsigned)BURST_RECORDS, (unsigned)MAX_OPS);
        emit_summary(line);
    }
}

int main(int argc, char **argv) {
    uint8_t *mem;
    uint32_t i;
    uint32_t selected = UINT32_MAX; /* no argument: the original full sweep */
    int list = 0;
    int counts = 0;

    for (int a = 1; a < argc; a++) {
        const char *arg = argv[a];
        if (strncmp(arg, "--summary-file=", 15) == 0) {
            g_summary_file = arg + 15;
            if (*g_summary_file == '\0') {
                printf("powercut: FAIL empty summary file path\n");
                return 2;
            }
        } else if (strcmp(arg, "--list") == 0) {
            list = 1;
        } else if (strcmp(arg, "--counts") == 0) {
            counts = 1;
        } else if (arg[0] >= '0' && arg[0] <= '9') {
            char *end = NULL;
            unsigned long v = strtoul(arg, &end, 10);
            if (*end != '\0' || v >= GEOMETRY_COUNT || selected != UINT32_MAX) {
                printf("powercut: FAIL bad geometry index '%s' (want 0..%u, once)\n", arg,
                       (unsigned)(GEOMETRY_COUNT - 1u));
                return 2;
            }
            selected = (uint32_t)v;
        } else {
            printf("powercut: FAIL unknown argument '%s'\n", arg);
            return 2;
        }
    }
    if ((list && (counts || selected != UINT32_MAX || g_summary_file != NULL)) ||
        (counts && (selected != UINT32_MAX || g_summary_file != NULL))) {
        printf("powercut: FAIL --list, --counts, a geometry index and "
               "--summary-file are mutually exclusive\n");
        return 2;
    }

    if (list) {
        for (i = 0; i < GEOMETRY_COUNT; i++) {
            const geometry_t *g = &g_geometries[i];
            printf("powercut: GEOMETRY index=%u name=\"%s\" blocks=%u block_bytes=%u "
                   "page_bytes=%u erase_bytes=%u\n",
                   (unsigned)i, g->name, (unsigned)g->blocks, (unsigned)g->block_bytes,
                   (unsigned)g->page_bytes, (unsigned)g->erase_bytes);
        }
        return 0;
    }

    /* Each row must prove its own output: a stale summary from an earlier run
     * is removed before any sweep can fail early. */
    if (g_summary_file != NULL) {
        remove(g_summary_file);
    }
    catalog_fill();
    mem = (uint8_t *)malloc(MAX_DEVICE_BYTES);
    if (mem == NULL) {
        printf("powercut: FAIL device allocation\n");
        return 1;
    }

    if (counts) {
        /* The exhaustive cut-point count for EVERY geometry, measured by the
         * same code path as each row's pass 0. Cheap: no cut replays. */
        {
            kin_lfs_t fs;
            for (i = 0; i < GEOMETRY_COUNT; i++) {
                burst_cost_t cost;
                int err = 0;
                measure_burst(&g_geometries[i], mem, &fs, &cost, &err);
            printf("powercut: COUNTS geometry=%u ops=%u programs=%u erases=%u "
                   "available=%u burst=%u max_ops=%u\n",
                   (unsigned)i, (unsigned)cost.ops, (unsigned)cost.writes, (unsigned)cost.erases,
                   (kin_lfs_cache_size_for(g_geometries[i].page_bytes) != 0u) ? 1u : 0u,
                   (unsigned)BURST_RECORDS, (unsigned)MAX_OPS);
            }
        }
        free(mem);
        printf("powercut: %ld checks, %d failures (counts only, no sweep)\n", g_checks,
               g_failures);
        return (g_failures == 0) ? 0 : 1;
    }

    {
        char selected_name[32];
        if (selected == UINT32_MAX) {
            snprintf(selected_name, sizeof(selected_name), "all");
        } else {
            snprintf(selected_name, sizeof(selected_name), "%u", (unsigned)selected);
        }
        printf("powercut: LFS_NO_MALLOC, cache_size derived from the device page, "
               "KIN_LFS_MAX_PAGE_SIZE %u B, %u geometries, selected=%s\n",
               (unsigned)KIN_LFS_MAX_PAGE_SIZE, (unsigned)GEOMETRY_COUNT, selected_name);
    }

    /* Both geometries, each with its own op count, cut points and result. A
     * build that cannot serve a geometry says so instead of sweeping it
     * vacuously. A row with an explicit index sweeps exactly that geometry. */
    for (i = 0; i < GEOMETRY_COUNT; i++) {
        const geometry_t *g = &g_geometries[i];
        if (selected != UINT32_MAX && i != selected) {
            continue;
        }
        if (kin_lfs_cache_size_for(g->page_bytes) == 0u) {
            printf("powercut: SKIP %s: this build serves pages up to %u B\n", g->name,
                   (unsigned)KIN_LFS_MAX_PAGE_SIZE);
            continue;
        }
        sweep_geometry(g, mem);
    }

    free(mem);
    printf("powercut: %ld checks, %d failures\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
