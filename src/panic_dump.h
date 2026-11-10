/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Panic-dump crash forensics (docs/PANIC_DUMP_SPEC.md).
 *
 * A crash (HardFault / BusFault / UsageFault / MemManage / NMI via
 * src/panic_dump_fault.c, an AP510_ASSERT, or a BLE recovery re-arm via
 * src/ble_mini_host.c) parks a record — a 256 B header plus the RTT up-ring
 * tail — in a dedicated 40 KiB Shared-SRAM page and sets a pending flag.
 * library_task (the storage owner) flushes the page to the reserved eMMC
 * slot [maxBlks-67, maxBlks-1) right after emmc_store_init (hard records)
 * and on its next loop iteration (soft records), then replays the [PANIC]
 * banner + dump lines over RTT and clears the pending flag (consumed /
 * sentinel: the record is replayed exactly once; the eMMC copy stays as the
 * durable artifact).
 *
 * Record format (v1, little-endian) — spec §1.3. All offsets are byte
 * offsets within the 256 B header; the ring tail follows at 0x100:
 *
 *   0x000 magic  "KPAN"          0x040 r0..r3 (16 B)
 *   0x004 version 1              0x050 r4..r11 (32 B)
 *   0x008 flags  bit0 soft       0x070 rtt_rd_off, rtt_wr_off,
 *               bit1 reset             rtt_len, rtt_size
 *   0x00C reason                  0x080 uptime_ms
 *   0x010 seq                    0x084 health (6 x u32)
 *   0x014 crc32 (covers 0x000..   0x09C last_recovery_cause
 *               record_len except 0x0A0 assert site string (96 B)
 *               itself, stored    0x100 ring tail (rtt_len bytes)
 *               last)             Total worst case 0x100 + 0x8000 = 33,024 B
 *   0x018 record_len
 *   0x01C pc, lr, xpsr
 *   0x028 psp, msp
 *   0x030 cfsr, hfsr, mmfar, bfar
 *
 * NOTE on the register-block placement (spec §1.3 row "0x040 16 r0..r3 /
 * r4..r11 (from stacked frame, 16 B + 32 B)"): the row's own arithmetic
 * ("16 B + 32 B" = 48 B) and §2.2's requirement to capture R0-R3 force the
 * register block to span 0x040..0x070 (r0..r3 then r4..r11); the printed
 * 0x060/0x070/0x074/0x08C offsets of the following rows are therefore 0x10
 * short (the rtt block lives at 0x070, uptime at 0x080, health at 0x084,
 * reserved at 0x09C). This is the only self-consistent layout that stores
 * every field the table names; a reviewer diffing byte-for-byte should
 * account for that +0x10 shift. The 256 B header size and the 0x100 tail
 * offset are unaffected.
 */
#ifndef AP510_PANIC_DUMP_H
#define AP510_PANIC_DUMP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Feature knob (spec §5): ON in debug/HIL builds, OFF in release. The CMake
 * option AP510_ENABLE_PANIC_DUMP overrides this default; without it, the
 * C standard NDEBUG macro (defined by CMake's Release flags, absent in
 * Debug) selects the same polarity so a bare compile cannot silently flip
 * the feature.
 */
#if !defined(AP510_ENABLE_PANIC_DUMP)
#if defined(NDEBUG)
#define AP510_ENABLE_PANIC_DUMP 0
#else
#define AP510_ENABLE_PANIC_DUMP 1
#endif
#endif

/* eMMC region (spec §1.1/§1.2): the panic slot is the 66 blocks just below
 * the selftest signature block, [maxBlks-67, maxBlks-1). */
#define PANIC_DUMP_REGION_BLOCKS 66U
#define PANIC_DUMP_BLOCK_BYTES 512U
#define PANIC_DUMP_HEADER_BYTES 256U
#define PANIC_DUMP_RING_MAX_BYTES 32768U /* SEGGER_RTT_BUFFER_SIZE */
#define PANIC_DUMP_MAX_RECORD_BYTES                                                                \
    (PANIC_DUMP_HEADER_BYTES + PANIC_DUMP_RING_MAX_BYTES) /* 33,024 */
#define PANIC_DUMP_SLOT_BYTES (PANIC_DUMP_REGION_BLOCKS * PANIC_DUMP_BLOCK_BYTES)

#define PANIC_DUMP_MAGIC 0x4E41504BU /* "KPAN" — LE byte order: K(0x4B) P(0x50) A(0x41) N(0x4E) */
#define PANIC_DUMP_VERSION 1U

/* flags (spec §1.3): bit0 soft(1)/hard(0), bit1 reset-after-capture. */
#define PANIC_DUMP_FLAG_SOFT 0x01U
#define PANIC_DUMP_FLAG_RESET_AFTER_CAPTURE 0x02U

/* reason codes (spec §1.3). */
typedef enum {
    PANIC_DUMP_REASON_HARDFAULT = 1,
    PANIC_DUMP_REASON_BUSFAULT = 2,
    PANIC_DUMP_REASON_USAGEFAULT = 3,
    PANIC_DUMP_REASON_MEMMANAGE = 4,
    PANIC_DUMP_REASON_NMI = 5,
    PANIC_DUMP_REASON_ASSERT = 6,
    PANIC_DUMP_REASON_RECOVERY_CONN_STALE = 7,
    PANIC_DUMP_REASON_RECOVERY_CONN_DROP = 8,
    PANIC_DUMP_REASON_RECOVERY_ADV_VERIFY = 9,
} panic_dump_reason_t;

/* BLE recovery health snapshot (spec §1.3, 24 B; mirrors the counters in
 * src/ble_recovery.h:78-92 widened to u32). */
typedef struct {
    uint32_t conn_drops;
    uint32_t controller_resets;
    uint32_t conn_stale_resets;
    uint32_t hci_wedges;
    uint32_t conn_drop_streak;
    uint32_t adv_verify_resets;
} panic_dump_health_t;

/* Decoded record — the logical view; the wire format is the byte layout
 * above and is read/written through the panic_dump_record_* helpers, so the
 * struct layout is free to differ from the wire (and is identical on host
 * and target). */
#define PANIC_DUMP_ASSERT_SITE_BYTES 96U
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t flags;
    uint32_t reason;
    uint32_t seq;
    uint32_t crc32;
    uint32_t record_len;
    uint32_t pc;
    uint32_t lr;
    uint32_t xpsr;
    uint32_t psp;
    uint32_t msp;
    uint32_t cfsr;
    uint32_t hfsr;
    uint32_t mmfar;
    uint32_t bfar;
    uint32_t r0_r3[4];
    uint32_t r4_r11[8];
    uint32_t rtt_rd_off;
    uint32_t rtt_wr_off;
    uint32_t rtt_len;
    uint32_t rtt_size;
    uint32_t uptime_ms;
    panic_dump_health_t health;
    uint32_t last_recovery_cause;                   /* ap510_ble_recovery_cause_t value, 0 = none */
    char assert_site[PANIC_DUMP_ASSERT_SITE_BYTES]; /* "<file>:<line>", NUL-terminated */
} panic_dump_record_t;

/* Capture context for the hard path (fault handlers / AP510_ASSERT). */
typedef struct {
    panic_dump_reason_t reason;
    uint32_t pc;
    uint32_t lr;
    uint32_t xpsr;
    uint32_t psp;
    uint32_t msp;
    uint32_t cfsr;
    uint32_t hfsr;
    uint32_t mmfar;
    uint32_t bfar;
    uint32_t r0_r3[4];
    uint32_t r4_r11[8];
    uint32_t uptime_ms;
    const char *assert_site; /* NUL-terminated "<file>:<line>", or NULL */
} panic_dump_context_t;

/* Capture context for the soft path (BLE recovery re-arms). */
typedef struct {
    panic_dump_reason_t reason; /* PANIC_DUMP_REASON_RECOVERY_* */
    uint32_t uptime_ms;
    panic_dump_health_t health;
    uint32_t last_recovery_cause;
} panic_dump_soft_context_t;

/* ---- Pure logic (host-testable; always compiled) ----------------------- */

/* IEEE 802.3 CRC-32 (reflected poly 0xEDB88320, init 0xFFFFFFFF, final
 * xor), the repo-standard CRC used by bond_store_format.c and wasm_engine.c.
 * The update form chains chunks; panic_dump_crc32() wraps init+final. */
uint32_t panic_dump_crc32_update(uint32_t crc, const uint8_t *data, size_t length);
uint32_t panic_dump_crc32(const uint8_t *data, size_t length);

/*
 * Extract the valid unread tail [rd_off, wr_off) of a circular ring under
 * the SEGGER NO_BLOCK_TRIM discipline (src/segger_rtt.c:122-132): one slot
 * is always free, so WrOff == RdOff unambiguously means empty and a full
 * ring never collapses into the ambiguous state. Returns the number of
 * bytes copied (0 for an empty or invalid ring); the copy is truncated at
 * `cap` and wraps at ring_size.
 */
uint32_t panic_dump_extract_ring_tail(const uint8_t *ring, uint32_t ring_size, uint32_t rd_off,
                                      uint32_t wr_off, uint8_t *dst, uint32_t cap);

/*
 * Serialize a record: zero the 256 B header at dst, write every field
 * except crc32, copy `tail_len` bytes of ring tail to dst + 0x100 (when
 * `tail` is non-NULL; pass NULL when the tail is already in place), write
 * magic, then compute and store the CRC last (commit discipline, spec
 * §2.2). Returns record_len (0 on invalid input).
 */
uint32_t panic_dump_record_build(const panic_dump_record_t *rec, const uint8_t *tail,
                                 uint32_t tail_len, uint8_t *dst, uint32_t cap);

/* Validate (magic + version + record_len bounds + CRC) and decode a record.
 * Returns false — never fatal — for any torn/corrupt input, so replay skips
 * a CRC-failed record instead of wedging (spec §1.3). */
bool panic_dump_record_parse(const uint8_t *src, uint32_t src_len, panic_dump_record_t *rec);

/* Stamp a durable seq into a built record and recompute its CRC (spec §8
 * Q4: the seq is assigned at flush time from the slot's current seq + 1).
 * Returns record_len. */
uint32_t panic_dump_record_set_seq(uint8_t *rec, uint32_t record_len, uint32_t seq);

/* Reason code -> name (spec §1.3), e.g. 1 -> "HARDFAULT". */
const char *panic_dump_reason_name(uint32_t reason);

/*
 * Format the boot-replay output — the [PANIC] banner (spec §4) plus the
 * optional dump lines (registers, fault-status registers, CFSR/HFSR bit
 * decode per the am_util_faultisr.c semantics, assert site, ring-tail hex
 * preview) — as one NUL-terminated block of '\n'-terminated lines, every
 * line starting "[PANIC]". Returns the number of bytes written (excluding
 * the NUL), or the would-be length when `cap` is too small (snprintf
 * semantics).
 */
int panic_dump_format_replay(const panic_dump_record_t *rec, const uint8_t *tail, uint32_t tail_len,
                             char *dst, uint32_t cap);

/* ---- Target glue (firmware builds with the feature on) ---------------- */

#if AP510_ENABLE_PANIC_DUMP && !defined(PANIC_DUMP_HOST_TEST)

/*
 * Hard capture (fault handlers / AP510_ASSERT): park ctx + the RTT up-ring
 * tail in the SRAM page and set the pending flag + the "captured once per
 * power session" latch (Q2). When the latch is already set — a boot-looping
 * fault before a successful flush — the page is left untouched and nothing
 * is re-captured or re-flushed; the caller still resets.
 */
void panic_dump_capture_hard(const panic_dump_context_t *ctx);

/* Soft capture (BLE recovery re-arms): park ctx + ring tail and set only
 * the pending flag — no latch, no reset; library_task flushes on its next
 * loop iteration. Newest-wins: a later hard capture overwrites the page. */
void panic_dump_capture_soft(const panic_dump_soft_context_t *ctx);

/*
 * Drain the page to the reserved eMMC slot and, on success, replay the
 * [PANIC] banner + dump lines over RTT and clear the pending flag + latch.
 * No-op when nothing is pending or when compiled out. The durable seq is
 * read from the slot and written as seq+1 (Q4). Retries (rate-limited) are
 * driven by library_task's loop; failures leave the record parked.
 */
void panic_dump_flush(void);

/*
 * Weak hook: the BLE host (src/ble_mini_host.c) overrides this to snapshot
 * its live recovery counters + last cause into the record's health block,
 * so a hard-fault record also carries the BLE health that was current at
 * the crash (spec §4 "ble=..."). Returns false when no BLE host is up.
 */
bool panic_dump_snapshot_ble_health(panic_dump_health_t *health, uint32_t *last_recovery_cause);

/* AP510_ASSERT entry point (defined in src/panic_dump_fault.c): prints
 * "[PANIC] ASSERT <file>:<line>", captures, and NVIC_SystemReset(). */
void panic_dump_assert_fail(const char *expr, const char *file, int line);

#endif /* AP510_ENABLE_PANIC_DUMP && !PANIC_DUMP_HOST_TEST */

#if !AP510_ENABLE_PANIC_DUMP
/* Compile-out stubs for the app-facing API so the unguarded call sites in
 * src/app_runtime.c / src/ble_mini_host.c build in release images (Q5:
 * release links no capture code; AP510_ASSERT is already a NOP above). */
static inline void panic_dump_flush(void) {
}
static inline void panic_dump_capture_hard(const panic_dump_context_t *ctx) {
    (void)ctx;
}
static inline void panic_dump_capture_soft(const panic_dump_soft_context_t *ctx) {
    (void)ctx;
}
static inline bool panic_dump_snapshot_ble_health(panic_dump_health_t *health,
                                                  uint32_t *last_recovery_cause) {
    (void)health;
    (void)last_recovery_cause;
    return false;
}
#endif

/*
 * AP510_ASSERT (spec §2.2, Q5): prints "[PANIC] ASSERT <file>:<line>" and
 * falls into the hard capture path (capture + latch + reset). A NOP in
 * builds without AP510_ENABLE_PANIC_DUMP — release images assert nothing
 * and link no capture code.
 */
#if AP510_ENABLE_PANIC_DUMP
#define AP510_ASSERT(cond)                                                                         \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            panic_dump_assert_fail(#cond, __FILE__, __LINE__);                                     \
        }                                                                                          \
    } while (0)
#else
#define AP510_ASSERT(cond) ((void)0)
#endif

#endif /* AP510_PANIC_DUMP_H */
