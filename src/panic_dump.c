/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Panic-dump crash forensics (docs/PANIC_DUMP_SPEC.md) — implementation.
 *
 * Split into two layers on purpose:
 *
 *  - Pure logic (always compiled): record serialization/parse + CRC, TRIM
 *    ring-tail extraction, seq assignment, and the boot-replay banner/dump
 *    formatter. This is what tests/test_panic_dump.c and
 *    tests/test_panic_replay.c cover on the host (PANIC_DUMP_HOST_TEST).
 *
 *  - Target glue (AP510_ENABLE_PANIC_DUMP only): the 40 KiB Shared-SRAM
 *    panic page (`.sram_bss`, the only mutable static the module owns — no
 *    new TCM statics, spec §6), the capture/flush paths, and the weak BLE
 *    health hook. The page state (pending flag + "captured once per power
 *    session" latch, Q2) lives at the END of the page buffer, outside the
 *    record area (record max 33,024 B vs 40,960 B page).
 *
 * Memory discipline: ALL mutable state is inside s_panic_page (Shared
 * SRAM); DTCM usage is unchanged by this module.
 */
#include "panic_dump.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#if defined(AP510_ENABLE_PANIC_DUMP) && !defined(PANIC_DUMP_HOST_TEST)
#include "am_hal_cachectrl.h"
#include "emmc_store.h"
#include "segger_rtt.h"
#endif

/* ---- record header offsets (spec §1.3; see the NOTE in panic_dump.h) --- */

#define PD_OFF_MAGIC 0x00U
#define PD_OFF_VERSION 0x04U
#define PD_OFF_FLAGS 0x08U
#define PD_OFF_REASON 0x0CU
#define PD_OFF_SEQ 0x10U
#define PD_OFF_CRC32 0x14U
#define PD_OFF_RECORD_LEN 0x18U
#define PD_OFF_PC 0x1CU
#define PD_OFF_LR 0x20U
#define PD_OFF_XPSR 0x24U
#define PD_OFF_PSP 0x28U
#define PD_OFF_MSP 0x2CU
#define PD_OFF_CFSR 0x30U
#define PD_OFF_HFSR 0x34U
#define PD_OFF_MMFAR 0x38U
#define PD_OFF_BFAR 0x3CU
#define PD_OFF_R0 0x40U /* r0..r3: 16 B */
#define PD_OFF_R4 0x50U /* r4..r11: 32 B */
#define PD_OFF_RTT_RD 0x70U
#define PD_OFF_RTT_WR 0x74U
#define PD_OFF_RTT_LEN 0x78U
#define PD_OFF_RTT_SIZE 0x7CU
#define PD_OFF_UPTIME 0x80U
#define PD_OFF_HEALTH 0x84U /* 6 x u32 = 24 B */
#define PD_OFF_LAST_CAUSE 0x9CU
#define PD_OFF_ASSERT_SITE 0xA0U /* 96 B */
#define PD_OFF_TAIL 0x100U

/* ---- little-endian field accessors (bond_store_format.c pattern) ------- */

static uint32_t read_u32(const uint8_t *source) {
    return (uint32_t)source[0] | ((uint32_t)source[1] << 8U) | ((uint32_t)source[2] << 16U) |
           ((uint32_t)source[3] << 24U);
}

static void write_u32(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)value;
    destination[1] = (uint8_t)(value >> 8U);
    destination[2] = (uint8_t)(value >> 16U);
    destination[3] = (uint8_t)(value >> 24U);
}

/* ---- CRC-32 (IEEE 802.3, reflected 0xEDB88320) ------------------------- */

uint32_t panic_dump_crc32_update(uint32_t crc, const uint8_t *data, size_t length) {
    while (length-- != 0U) {
        crc ^= *data++;
        for (uint32_t bit = 0U; bit < 8U; ++bit) {
            const uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0xEDB88320UL & mask);
        }
    }
    return crc;
}

uint32_t panic_dump_crc32(const uint8_t *data, size_t length) {
    return ~panic_dump_crc32_update(UINT32_MAX, data, length);
}

/* CRC over [0, crc32_field) and [crc32_field+4, record_len) — everything
 * except the CRC field itself (spec §1.3). */
static uint32_t record_crc(const uint8_t *rec, uint32_t record_len) {
    uint32_t crc = panic_dump_crc32_update(UINT32_MAX, rec, PD_OFF_CRC32);
    crc = panic_dump_crc32_update(crc, rec + PD_OFF_CRC32 + 4U,
                                  (size_t)record_len - (PD_OFF_CRC32 + 4U));
    return ~crc;
}

/* ---- pure logic: ring-tail extraction ---------------------------------- */

uint32_t panic_dump_extract_ring_tail(const uint8_t *ring, uint32_t ring_size, uint32_t rd_off,
                                      uint32_t wr_off, uint8_t *dst, uint32_t cap) {
    if ((ring == NULL) || (dst == NULL) || (ring_size == 0U) || (rd_off >= ring_size) ||
        (wr_off >= ring_size) || (cap == 0U)) {
        return 0U;
    }

    /* NO_BLOCK_TRIM one-slot discipline: WrOff == RdOff unambiguously means
     * empty (src/segger_rtt.c:122-132); a full ring keeps one slot free. */
    const uint32_t used = (wr_off >= rd_off) ? (wr_off - rd_off) : (ring_size - rd_off + wr_off);
    if (used == 0U) {
        return 0U;
    }

    uint32_t len = used;
    if (len > cap) {
        len = cap;
    }
    uint32_t first = ring_size - rd_off;
    if (first > len) {
        first = len;
    }
    memcpy(dst, ring + rd_off, first);
    const uint32_t rest = len - first;
    if (rest > 0U) {
        memcpy(dst + first, ring, rest);
    }
    return len;
}

/* ---- pure logic: record serialize / parse / seq ------------------------ */

/* The assert-site string runs from 0xA0 to the tail at 0x100. */
_Static_assert(PANIC_DUMP_ASSERT_SITE_BYTES == (PD_OFF_TAIL - PD_OFF_ASSERT_SITE),
               "assert site must end exactly at the tail offset");

uint32_t panic_dump_record_build(const panic_dump_record_t *rec, const uint8_t *tail,
                                 uint32_t tail_len, uint8_t *dst, uint32_t cap) {
    if ((rec == NULL) || (dst == NULL) || (tail_len > PANIC_DUMP_RING_MAX_BYTES) ||
        (cap < PANIC_DUMP_HEADER_BYTES + tail_len)) {
        return 0U;
    }

    memset(dst, 0, PANIC_DUMP_HEADER_BYTES);
    const uint32_t record_len = PANIC_DUMP_HEADER_BYTES + tail_len;

    /* Header fields first; magic and CRC are committed last (§2.2). */
    write_u32(dst + PD_OFF_VERSION, PANIC_DUMP_VERSION);
    write_u32(dst + PD_OFF_FLAGS, rec->flags);
    write_u32(dst + PD_OFF_REASON, rec->reason);
    write_u32(dst + PD_OFF_SEQ, rec->seq);
    write_u32(dst + PD_OFF_RECORD_LEN, record_len);
    write_u32(dst + PD_OFF_PC, rec->pc);
    write_u32(dst + PD_OFF_LR, rec->lr);
    write_u32(dst + PD_OFF_XPSR, rec->xpsr);
    write_u32(dst + PD_OFF_PSP, rec->psp);
    write_u32(dst + PD_OFF_MSP, rec->msp);
    write_u32(dst + PD_OFF_CFSR, rec->cfsr);
    write_u32(dst + PD_OFF_HFSR, rec->hfsr);
    write_u32(dst + PD_OFF_MMFAR, rec->mmfar);
    write_u32(dst + PD_OFF_BFAR, rec->bfar);
    for (uint32_t i = 0U; i < 4U; ++i) {
        write_u32(dst + PD_OFF_R0 + 4U * i, rec->r0_r3[i]);
    }
    for (uint32_t i = 0U; i < 8U; ++i) {
        write_u32(dst + PD_OFF_R4 + 4U * i, rec->r4_r11[i]);
    }
    write_u32(dst + PD_OFF_RTT_RD, rec->rtt_rd_off);
    write_u32(dst + PD_OFF_RTT_WR, rec->rtt_wr_off);
    write_u32(dst + PD_OFF_RTT_LEN, rec->rtt_len);
    write_u32(dst + PD_OFF_RTT_SIZE, rec->rtt_size);
    write_u32(dst + PD_OFF_UPTIME, rec->uptime_ms);
    {
        const uint32_t *health = (const uint32_t *)&rec->health;
        for (uint32_t i = 0U; i < 6U; ++i) {
            write_u32(dst + PD_OFF_HEALTH + 4U * i, health[i]);
        }
    }
    write_u32(dst + PD_OFF_LAST_CAUSE, rec->last_recovery_cause);
    if (rec->assert_site[0] != '\0') {
        memcpy(dst + PD_OFF_ASSERT_SITE, rec->assert_site, PANIC_DUMP_ASSERT_SITE_BYTES);
    }

    if (tail != NULL) {
        memcpy(dst + PD_OFF_TAIL, tail, tail_len);
    }

    /* Commit: magic, then CRC last. */
    write_u32(dst + PD_OFF_MAGIC, PANIC_DUMP_MAGIC);
    write_u32(dst + PD_OFF_CRC32, record_crc(dst, record_len));
    return record_len;
}

bool panic_dump_record_parse(const uint8_t *src, uint32_t src_len, panic_dump_record_t *rec) {
    if ((src == NULL) || (rec == NULL) || (src_len < PANIC_DUMP_HEADER_BYTES) ||
        (read_u32(src + PD_OFF_MAGIC) != PANIC_DUMP_MAGIC) ||
        (read_u32(src + PD_OFF_VERSION) != PANIC_DUMP_VERSION)) {
        return false;
    }

    const uint32_t record_len = read_u32(src + PD_OFF_RECORD_LEN);
    if ((record_len < PANIC_DUMP_HEADER_BYTES) || (record_len > PANIC_DUMP_MAX_RECORD_BYTES) ||
        (record_len > src_len)) {
        return false;
    }
    if (read_u32(src + PD_OFF_CRC32) != record_crc(src, record_len)) {
        return false;
    }

    memset(rec, 0, sizeof(*rec));
    rec->magic = PANIC_DUMP_MAGIC;
    rec->version = PANIC_DUMP_VERSION;
    rec->flags = read_u32(src + PD_OFF_FLAGS);
    rec->reason = read_u32(src + PD_OFF_REASON);
    rec->seq = read_u32(src + PD_OFF_SEQ);
    rec->crc32 = read_u32(src + PD_OFF_CRC32);
    rec->record_len = record_len;
    rec->pc = read_u32(src + PD_OFF_PC);
    rec->lr = read_u32(src + PD_OFF_LR);
    rec->xpsr = read_u32(src + PD_OFF_XPSR);
    rec->psp = read_u32(src + PD_OFF_PSP);
    rec->msp = read_u32(src + PD_OFF_MSP);
    rec->cfsr = read_u32(src + PD_OFF_CFSR);
    rec->hfsr = read_u32(src + PD_OFF_HFSR);
    rec->mmfar = read_u32(src + PD_OFF_MMFAR);
    rec->bfar = read_u32(src + PD_OFF_BFAR);
    for (uint32_t i = 0U; i < 4U; ++i) {
        rec->r0_r3[i] = read_u32(src + PD_OFF_R0 + 4U * i);
    }
    for (uint32_t i = 0U; i < 8U; ++i) {
        rec->r4_r11[i] = read_u32(src + PD_OFF_R4 + 4U * i);
    }
    rec->rtt_rd_off = read_u32(src + PD_OFF_RTT_RD);
    rec->rtt_wr_off = read_u32(src + PD_OFF_RTT_WR);
    rec->rtt_len = read_u32(src + PD_OFF_RTT_LEN);
    rec->rtt_size = read_u32(src + PD_OFF_RTT_SIZE);
    rec->uptime_ms = read_u32(src + PD_OFF_UPTIME);
    {
        uint32_t *health = (uint32_t *)&rec->health;
        for (uint32_t i = 0U; i < 6U; ++i) {
            health[i] = read_u32(src + PD_OFF_HEALTH + 4U * i);
        }
    }
    rec->last_recovery_cause = read_u32(src + PD_OFF_LAST_CAUSE);
    memcpy(rec->assert_site, src + PD_OFF_ASSERT_SITE, PANIC_DUMP_ASSERT_SITE_BYTES);
    rec->assert_site[PANIC_DUMP_ASSERT_SITE_BYTES - 1U] = '\0';
    return true;
}

uint32_t panic_dump_record_set_seq(uint8_t *rec, uint32_t record_len, uint32_t seq) {
    if ((rec == NULL) || (record_len < PANIC_DUMP_HEADER_BYTES) ||
        (record_len > PANIC_DUMP_MAX_RECORD_BYTES) ||
        (read_u32(rec + PD_OFF_MAGIC) != PANIC_DUMP_MAGIC)) {
        return 0U;
    }
    write_u32(rec + PD_OFF_SEQ, seq);
    write_u32(rec + PD_OFF_CRC32, record_crc(rec, record_len));
    return record_len;
}

/* ---- pure logic: reason + replay formatting ---------------------------- */

const char *panic_dump_reason_name(uint32_t reason) {
    switch (reason) {
    case PANIC_DUMP_REASON_HARDFAULT:
        return "HARDFAULT";
    case PANIC_DUMP_REASON_BUSFAULT:
        return "BUSFAULT";
    case PANIC_DUMP_REASON_USAGEFAULT:
        return "USAGEFAULT";
    case PANIC_DUMP_REASON_MEMMANAGE:
        return "MEMMANAGE";
    case PANIC_DUMP_REASON_NMI:
        return "NMI";
    case PANIC_DUMP_REASON_ASSERT:
        return "ASSERT";
    case PANIC_DUMP_REASON_RECOVERY_CONN_STALE:
        return "RECOVERY_CONN_STALE";
    case PANIC_DUMP_REASON_RECOVERY_CONN_DROP:
        return "RECOVERY_CONN_DROP";
    case PANIC_DUMP_REASON_RECOVERY_ADV_VERIFY:
        return "RECOVERY_ADV_VERIFY";
    default:
        return "UNKNOWN";
    }
}

/* Short BLE recovery cause names (mirror ap510_ble_recovery_cause_name in
 * src/ble_recovery.c) for the banner's "ble=<cause>:<count>" field (spec §4
 * example shows "ble=CONN_STALE:3"). Returns NULL for non-recovery causes. */
static const char *recovery_cause_name(uint32_t cause) {
    switch (cause) {
    case PANIC_DUMP_REASON_RECOVERY_CONN_STALE:
        return "CONN_STALE";
    case PANIC_DUMP_REASON_RECOVERY_CONN_DROP:
        return "CONN_DROP";
    case PANIC_DUMP_REASON_RECOVERY_ADV_VERIFY:
        return "ADV_VERIFY";
    default:
        return NULL;
    }
}

/* The health counter that pairs with a recovery cause, for "ble=:count". */
static uint32_t recovery_cause_count(const panic_dump_record_t *rec) {
    switch (rec->last_recovery_cause) {
    case PANIC_DUMP_REASON_RECOVERY_CONN_STALE:
        return rec->health.conn_stale_resets;
    case PANIC_DUMP_REASON_RECOVERY_CONN_DROP:
        return rec->health.conn_drops;
    case PANIC_DUMP_REASON_RECOVERY_ADV_VERIFY:
        return rec->health.adv_verify_resets;
    default:
        return 0U;
    }
}

static int append_line(char *dst, uint32_t cap, uint32_t *used, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

static int append_line(char *dst, uint32_t cap, uint32_t *used, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int n;
    if (*used < cap) {
        n = vsnprintf(dst + *used, (size_t)(cap - *used), fmt, args);
    } else {
        /* Buffer exhausted: still owe the would-be length so format_replay
         * returns the true total (snprintf semantics, spec §4). */
        n = vsnprintf(NULL, 0U, fmt, args);
    }
    va_end(args);
    if (n < 0) {
        return 0;
    }
    *used += (uint32_t)n;
    return n;
}

/* CFSR bit names, per the am_util_faultisr.c:369-470 semantics. */
typedef struct {
    uint32_t mask;
    const char *name;
} pd_bit_t;

static const pd_bit_t kCfsrBits[] = {
    {0x00000001U, "IACCVIOL"},  {0x00000002U, "DACCVIOL"},   {0x00000008U, "MUNSTKERR"},
    {0x00000010U, "MSTKERR"},   {0x00000020U, "MLSPERR"},    {0x00000080U, "MMARVALID"},
    {0x00000100U, "IBUSERR"},   {0x00000200U, "PRECISERR"},  {0x00000400U, "IMPRECISERR"},
    {0x00000800U, "UNSTKERR"},  {0x00001000U, "STKERR"},     {0x00002000U, "LSPERR"},
    {0x00008000U, "BFARVALID"}, {0x00010000U, "UNDEFINSTR"}, {0x00020000U, "INVSTATE"},
    {0x00040000U, "INVPC"},     {0x00080000U, "NOCP"},       {0x01000000U, "UNALIGNED"},
    {0x02000000U, "DIVBYZERO"},
};

static const pd_bit_t kHfsrBits[] = {
    {0x00000002U, "VECTTBL"},
    {0x40000000U, "FORCED"},
    {0x80000000U, "DEBUGEVT"},
};

/* Append "name1 name2 ..." for every set bit, or "(none)" when clear. */
static void append_bits(char *dst, uint32_t cap, uint32_t *used, const pd_bit_t *table,
                        size_t count, uint32_t value) {
    bool any = false;
    for (size_t i = 0U; i < count; ++i) {
        if ((value & table[i].mask) != 0U) {
            if (any) {
                (void)append_line(dst, cap, used, " ");
            }
            (void)append_line(dst, cap, used, "%s", table[i].name);
            any = true;
        }
    }
    if (!any) {
        (void)append_line(dst, cap, used, "(none)");
    }
}

int panic_dump_format_replay(const panic_dump_record_t *rec, const uint8_t *tail, uint32_t tail_len,
                             char *dst, uint32_t cap) {
    if ((rec == NULL) || (dst == NULL) || (cap == 0U)) {
        return -1;
    }
    dst[0] = '\0';
    uint32_t used = 0U;

    /* Banner (spec §4), single line, all fields in order. */
    char ble_suffix[48];
    const char *cause_name = recovery_cause_name(rec->last_recovery_cause);
    if (cause_name != NULL) {
        (void)snprintf(ble_suffix, sizeof(ble_suffix), " ble=%s:%u", cause_name,
                       (unsigned)recovery_cause_count(rec));
    } else {
        ble_suffix[0] = '\0';
    }
    (void)append_line(dst, cap, &used,
                      "[PANIC] seq=%u reason=%s pc=0x%08x lr=0x%08x xpsr=0x%08x "
                      "cfsr=0x%08x hfsr=0x%08x rtt=%u/%u uptime=%ums%s",
                      (unsigned)rec->seq, panic_dump_reason_name(rec->reason), (unsigned)rec->pc,
                      (unsigned)rec->lr, (unsigned)rec->xpsr, (unsigned)rec->cfsr,
                      (unsigned)rec->hfsr, (unsigned)rec->rtt_len, (unsigned)rec->rtt_size,
                      (unsigned)rec->uptime_ms, ble_suffix);
    (void)append_line(dst, cap, &used, "\n");

    /* Optional dump lines — registers, fault-status registers, CFSR/HFSR bit
     * decode, assert site, ring-tail hex preview. Every line starts
     * "[PANIC]" so tools/rtt_log.py patterns can match them. */
    (void)append_line(dst, cap, &used, "[PANIC]   r0=0x%08x r1=0x%08x r2=0x%08x r3=0x%08x",
                      (unsigned)rec->r0_r3[0], (unsigned)rec->r0_r3[1], (unsigned)rec->r0_r3[2],
                      (unsigned)rec->r0_r3[3]);
    (void)append_line(dst, cap, &used, "\n");
    (void)append_line(dst, cap, &used,
                      "[PANIC]   r4=0x%08x r5=0x%08x r6=0x%08x r7=0x%08x "
                      "r8=0x%08x r9=0x%08x r10=0x%08x r11=0x%08x",
                      (unsigned)rec->r4_r11[0], (unsigned)rec->r4_r11[1], (unsigned)rec->r4_r11[2],
                      (unsigned)rec->r4_r11[3], (unsigned)rec->r4_r11[4], (unsigned)rec->r4_r11[5],
                      (unsigned)rec->r4_r11[6], (unsigned)rec->r4_r11[7]);
    (void)append_line(dst, cap, &used, "\n");
    (void)append_line(dst, cap, &used, "[PANIC]   psp=0x%08x msp=0x%08x mmfar=0x%08x bfar=0x%08x",
                      (unsigned)rec->psp, (unsigned)rec->msp, (unsigned)rec->mmfar,
                      (unsigned)rec->bfar);
    (void)append_line(dst, cap, &used, "\n");
    (void)append_line(dst, cap, &used, "[PANIC]   cfsr bits: ");
    append_bits(dst, cap, &used, kCfsrBits, sizeof(kCfsrBits) / sizeof(kCfsrBits[0]), rec->cfsr);
    (void)append_line(dst, cap, &used, "\n");
    (void)append_line(dst, cap, &used, "[PANIC]   hfsr bits: ");
    append_bits(dst, cap, &used, kHfsrBits, sizeof(kHfsrBits) / sizeof(kHfsrBits[0]), rec->hfsr);
    (void)append_line(dst, cap, &used, "\n");
    if (rec->assert_site[0] != '\0') {
        (void)append_line(dst, cap, &used, "[PANIC]   assert: %s", rec->assert_site);
        (void)append_line(dst, cap, &used, "\n");
    }
    {
        uint32_t preview = tail_len;
        if (preview > 96U) {
            preview = 96U;
        }
        if (preview == 0U) {
            (void)append_line(dst, cap, &used, "[PANIC]   tail: (empty)");
        } else {
            (void)append_line(dst, cap, &used, "[PANIC]   tail[0..%u]:", (unsigned)(preview - 1U));
            for (uint32_t i = 0U; i < preview; ++i) {
                (void)append_line(dst, cap, &used, " %02x", tail == NULL ? 0U : (unsigned)tail[i]);
            }
        }
        (void)append_line(dst, cap, &used, "\n");
    }
    return (int)used;
}

/* ---- target glue ------------------------------------------------------- */

#if defined(AP510_ENABLE_PANIC_DUMP) && !defined(PANIC_DUMP_HOST_TEST)

/* 40 KiB page in Shared SRAM, 16 B aligned for the eMMC DMA engine
 * (src/emmc_store.c:253 pattern). The ONLY mutable static in this module —
 * everything else (record, state) lives inside this page, so DTCM usage is
 * unchanged (spec §6). Placed in .sram_bss (NSX_MEM_SRAM_BSS pattern) and
 * linked last so it sits at the current end of the section (≈0x20210940,
 * inside the Q1-verified window). */
#define PANIC_DUMP_PAGE_BYTES 40960U
#define PANIC_DUMP_PAGE_STATE_OFFSET (PANIC_DUMP_PAGE_BYTES - 16U)

typedef struct {
    uint32_t magic;   /* "KPNS" */
    uint32_t version; /* 1 */
    uint32_t flags;   /* bit0 pending, bit1 captured */
    uint32_t reserved;
} panic_dump_page_state_t;

#define PANIC_DUMP_PAGE_MAGIC 0x534E504BU /* "KPNS" */
#define PANIC_DUMP_PAGE_FLAG_PENDING 0x01U
#define PANIC_DUMP_PAGE_FLAG_CAPTURED 0x02U

static uint8_t s_panic_page[PANIC_DUMP_PAGE_BYTES]
    __attribute__((section(".sram_bss"), aligned(16)));

/* Replay staging buffer (spec §4): the [PANIC] banner is reformatted from the
 * eMMC readback, which can hold PANIC_DUMP_MAX_RECORD_BYTES of text. Kept at
 * file scope instead of on the stack on purpose: panic_dump_flush_once() runs
 * only from library_task (single-threaded, never fault context), so there is
 * no reentrancy, and a 2 KiB stack frame would breach the per-function budget
 * enforced by tools/check_stack_usage.py (2048 B) — the array was the bulk of
 * a 2856-byte frame that turned the gate red. */
static char s_replay_buf[2048];

static panic_dump_page_state_t *page_state(void) {
    /* Direct cast (no void* bridge): clang-tidy bugprone-casting-through-void
     * rejects the bridge; the page is aligned(16) so the state offset keeps
     * the access aligned. */
    return (panic_dump_page_state_t *)(s_panic_page + PANIC_DUMP_PAGE_STATE_OFFSET);
}

/* The panic page (Shared SRAM) is cacheable on the M55. A capture's writes
 * (record + page state) sit dirty in the D-cache; a reset + the boot's
 * dcache_invalidate would discard them BEFORE library_task's flush reads
 * the pending flag — observed live: commit wrote flags=3, the post-reset
 * flush read 0 at the same address; the record survived only because its
 * volume forced evictions. Clean the page before the reset so the record
 * and the pending flag are in SRAM (same pattern as emmc_store.c). */
static void panic_dump_page_cache_clean(void) {
    am_hal_cachectrl_range_t range = {
        .ui32StartAddr = (uint32_t)(uintptr_t)s_panic_page,
        .ui32Size = PANIC_DUMP_PAGE_BYTES,
    };
    am_hal_cachectrl_dcache_clean(&range);
}

/* The state slot must never collide with the record area (max 33,024 B). */
_Static_assert(PANIC_DUMP_PAGE_STATE_OFFSET >= PANIC_DUMP_MAX_RECORD_BYTES,
               "panic page state overlaps the record area");

/* Weak hook: the BLE host overrides this (src/ble_mini_host.c). */
__attribute__((weak)) bool panic_dump_snapshot_ble_health(panic_dump_health_t *health,
                                                          uint32_t *last_recovery_cause) {
    (void)health;
    (void)last_recovery_cause;
    return false;
}

/* Snapshot the RTT up ring (spec §2.2): WrOff read once, RdOff read once,
 * then the tail is extracted from the ring buffer. Safe in the fault
 * handler (CPU stopped); in the BLE task a concurrent printf can tear the
 * tail, which CRC + record_len bound to a truncated tail — never a
 * corrupted header (header is committed last). */
static uint32_t capture_ring_tail(uint8_t *dst, uint32_t *rd_off, uint32_t *wr_off,
                                  uint32_t *size) {
#if defined(AP510_ENABLE_PANIC_DUMP)
    const char *ring = SEGGER_RTT_GetUpBuffer(0U, rd_off, wr_off, size);
    if (ring == NULL) {
        *rd_off = 0U;
        *wr_off = 0U;
        *size = 0U;
        return 0U;
    }
    return panic_dump_extract_ring_tail((const uint8_t *)ring, *size, *rd_off, *wr_off, dst,
                                        PANIC_DUMP_RING_MAX_BYTES);
#else
    (void)dst;
    (void)rd_off;
    (void)wr_off;
    (void)size;
    return 0U;
#endif
}

static void commit_page_state(uint32_t flags) {
    panic_dump_page_state_t *state = page_state();
    state->magic = PANIC_DUMP_PAGE_MAGIC;
    state->version = 1U;
    /* Volatile stores: the pending flag must be visible only after the page
     * record is fully committed (single core, so this is a compiler
     * barrier, which is all that is needed). */
    *(volatile uint32_t *)&state->flags = flags;
    state->reserved = 0U;
}

static void capture_common(const panic_dump_record_t *rec) {
    /* Ring tail is extracted directly into the page, then the header is
     * built over it (tail already in place -> pass NULL). */
    uint32_t rd = 0U;
    uint32_t wr = 0U;
    uint32_t size = 0U;
    const uint32_t tail_len = capture_ring_tail(s_panic_page + PD_OFF_TAIL, &rd, &wr, &size);

    panic_dump_record_t local = *rec;
    local.rtt_rd_off = rd;
    local.rtt_wr_off = wr;
    local.rtt_len = tail_len;
    local.rtt_size = size;
    (void)panic_dump_record_build(&local, NULL, tail_len, s_panic_page, PANIC_DUMP_PAGE_BYTES);
}

void panic_dump_capture_hard(const panic_dump_context_t *ctx) {
    if (ctx == NULL) {
        return;
    }
    panic_dump_page_state_t *state = page_state();
    if ((state->flags & PANIC_DUMP_PAGE_FLAG_CAPTURED) != 0U) {
        /* Boot-loop guard (Q2): a fault that re-fires before a successful
         * flush must not overwrite the parked record or re-flush every boot.
         * The caller still resets, so a transient fault recovers. */
        return;
    }

    panic_dump_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic = PANIC_DUMP_MAGIC;
    rec.version = PANIC_DUMP_VERSION;
    rec.flags = PANIC_DUMP_FLAG_RESET_AFTER_CAPTURE;
    rec.reason = ctx->reason;
    rec.seq = 0U; /* durable seq assigned at flush time (Q4) */
    rec.pc = ctx->pc;
    rec.lr = ctx->lr;
    rec.xpsr = ctx->xpsr;
    rec.psp = ctx->psp;
    rec.msp = ctx->msp;
    rec.cfsr = ctx->cfsr;
    rec.hfsr = ctx->hfsr;
    rec.mmfar = ctx->mmfar;
    rec.bfar = ctx->bfar;
    memcpy(rec.r0_r3, ctx->r0_r3, sizeof(rec.r0_r3));
    memcpy(rec.r4_r11, ctx->r4_r11, sizeof(rec.r4_r11));
    rec.uptime_ms = ctx->uptime_ms;
    (void)panic_dump_snapshot_ble_health(&rec.health, &rec.last_recovery_cause);
    if ((ctx->assert_site != NULL) && (ctx->assert_site[0] != '\0')) {
        (void)snprintf(rec.assert_site, sizeof(rec.assert_site), "%s", ctx->assert_site);
    }

    capture_common(&rec);
    commit_page_state(PANIC_DUMP_PAGE_FLAG_PENDING | PANIC_DUMP_PAGE_FLAG_CAPTURED);
    panic_dump_page_cache_clean();
}

void panic_dump_capture_soft(const panic_dump_soft_context_t *ctx) {
    if (ctx == NULL) {
        return;
    }
    panic_dump_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic = PANIC_DUMP_MAGIC;
    rec.version = PANIC_DUMP_VERSION;
    rec.flags = PANIC_DUMP_FLAG_SOFT;
    rec.reason = ctx->reason;
    rec.seq = 0U;
    rec.uptime_ms = ctx->uptime_ms;
    rec.health = ctx->health;
    rec.last_recovery_cause = ctx->last_recovery_cause;

    capture_common(&rec);
    /* Soft panics do not reset and do not set the captured latch — the app
     * keeps running, so there is no boot-loop to guard against, and a later
     * hard fault must be free to overwrite this record (newest-wins). */
    commit_page_state(PANIC_DUMP_PAGE_FLAG_PENDING);
    panic_dump_page_cache_clean();
}

/* Rate-limit retry logging + eMMC write attempts (library_task loops at
 * 250 ms; a wedged card must not hammer the slot at 4 Hz). */
#define PANIC_DUMP_FLUSH_RETRY_PERIOD 100U

static void panic_dump_flush_once(void) {
    const uint32_t record_len = read_u32(s_panic_page + PD_OFF_RECORD_LEN);

    if ((record_len < PANIC_DUMP_HEADER_BYTES) || (record_len > PANIC_DUMP_MAX_RECORD_BYTES) ||
        (read_u32(s_panic_page + PD_OFF_MAGIC) != PANIC_DUMP_MAGIC)) {
        /* Defensive: the page is written before pending is set, so this
         * should never happen; clear the flags rather than retry forever. */
        printf("[ERROR] panic: page record invalid (len=%lu); discarding\r\n",
               (unsigned long)record_len);
        commit_page_state(0U);
        return;
    }

    const uint32_t max_blks = emmc_store_block_count();
    if (max_blks < PANIC_DUMP_REGION_BLOCKS + 1U) {
        return;
    }
    const uint32_t slot = max_blks - PANIC_DUMP_REGION_BLOCKS; /* maxBlks-67 */

    /* Durable seq (Q4): read the slot's current seq, write seq+1. A record
     * whose seq died in SRAM with a power loss between capture and flush was
     * never written, so it is never reused. */
    uint8_t header_block[PANIC_DUMP_BLOCK_BYTES] __attribute__((aligned(16)));
    memset(header_block, 0, sizeof(header_block));
    uint32_t base_seq = 0U;
    if (emmc_store_read(slot, 1U, header_block) == EMMC_STORE_OK) {
        if ((read_u32(header_block + PD_OFF_MAGIC) == PANIC_DUMP_MAGIC) &&
            (read_u32(header_block + PD_OFF_VERSION) == PANIC_DUMP_VERSION)) {
            base_seq = read_u32(header_block + PD_OFF_SEQ);
        }
    }

    const uint32_t blocks = (record_len + PANIC_DUMP_BLOCK_BYTES - 1U) / PANIC_DUMP_BLOCK_BYTES;
    if (panic_dump_record_set_seq(s_panic_page, record_len, base_seq + 1U) == 0U) {
        return;
    }
    if (emmc_store_write(slot, blocks, s_panic_page) != EMMC_STORE_OK) {
        printf("[ERROR] panic: slot write failed (block %lu, %lu blocks)\r\n", (unsigned long)slot,
               (unsigned long)blocks);
        return;
    }

    /* Read back the durable copy and replay the banner from it (spec §4:
     * "print the [PANIC] banner ... from the eMMC slot"). The readback is
     * bounded by the slot size and stays below the page state. */
    memset(s_panic_page, 0, PANIC_DUMP_PAGE_BYTES);
    if (emmc_store_read(slot, blocks, s_panic_page) != EMMC_STORE_OK) {
        printf("[ERROR] panic: slot readback failed (block %lu)\r\n", (unsigned long)slot);
        return;
    }

    panic_dump_record_t rec;
    if (!panic_dump_record_parse(s_panic_page, blocks * PANIC_DUMP_BLOCK_BYTES, &rec)) {
        printf("[ERROR] panic: slot readback failed CRC; keeping record for retry\r\n");
        return;
    }

    const int n = panic_dump_format_replay(&rec, s_panic_page + PD_OFF_TAIL, rec.rtt_len,
                                           s_replay_buf, sizeof(s_replay_buf));
    if (n > 0) {
        SEGGER_RTT_Write(0, s_replay_buf, (uint32_t)n);
    }

    /* Consumed/sentinel (spec §4): pending bit + latch cleared, magic kept;
     * the eMMC copy stays as the durable artifact and is never replayed. */
    commit_page_state(0U);
}

void panic_dump_flush(void) {
#if defined(AP510_ENABLE_PANIC_DUMP) && !defined(PANIC_DUMP_HOST_TEST)
    panic_dump_page_state_t *state = page_state();
    if ((state->flags & PANIC_DUMP_PAGE_FLAG_PENDING) == 0U) {
        return;
    }
    if (!emmc_store_ready()) {
        if ((state->reserved % PANIC_DUMP_FLUSH_RETRY_PERIOD) == 0U) {
            printf("[WARN] panic: record pending but eMMC not ready\r\n");
        }
        state->reserved++;
        return;
    }
    if (state->reserved != 0U) {
        /* A previous attempt failed; retry at the rate-limited cadence. */
        state->reserved++;
        if ((state->reserved % PANIC_DUMP_FLUSH_RETRY_PERIOD) != 0U) {
            return;
        }
    }
    panic_dump_flush_once();
    state->reserved = 0U;
#else
    (void)0;
#endif
}

/* HIL force-fault hook (spec §7): overrides the weak console command in
 * src/segger_rtt.c. Reachable with "crash" on the RTT down channel; only
 * compiled when the feature is on, so release images cannot be crashed. */
void rtt_console_cmd_crash(void) {
    AP510_ASSERT(false);
}

/* HIL soft-panic hook (spec §7): overrides the weak console command —
 * captures a soft record (RECOVERY_CONN_STALE reason, live BLE health),
 * which library_task flushes on its next loop iteration WITHOUT a reset,
 * then prints the [PANIC] banner. Exercises the exact capture_soft path a
 * recovery re-arm uses (ble_mini_host.c:185). */
void rtt_console_cmd_softcrash(void) {
    panic_dump_soft_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.reason = PANIC_DUMP_REASON_RECOVERY_CONN_STALE;
    ctx.uptime_ms = rtt_console_uptime_ms();
    (void)panic_dump_snapshot_ble_health(&ctx.health, &ctx.last_recovery_cause);
    panic_dump_capture_soft(&ctx);
}

#endif /* AP510_ENABLE_PANIC_DUMP && !PANIC_DUMP_HOST_TEST */
