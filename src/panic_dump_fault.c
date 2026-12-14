/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Strong fault-handler overrides for panic-dump capture
 * (docs/PANIC_DUMP_SPEC.md §2, §8 Q2).
 *
 * The vendor startup file (vendor/startup/startup_gcc.c) defines weak
 * infinite-loop spins — HardFault_Handler, with MemManage/BusFault/
 * UsageFault aliased to it and a separate NMI_Handler — in the vector table
 * (startup_gcc.c:539-550, 217-221). This file overrides all of them in
 * AP510_ENABLE_PANIC_DUMP builds; in release builds (knob off) it compiles
 * to nothing and the vendor spins stand, so system behaviour is unchanged.
 *
 * Capture: the exception entry has already stacked {R0-R3, R12, LR, PC,
 * XPSR} on the active stack (MSP for a main-stack fault, PSP for a thread
 * fault — picked from EXC_RETURN bit 2) and has left R4-R11 holding the
 * faulting context. Each naked handler parks R4-R11 on the active stack,
 * then tail-branches into panic_dump_fault_entry() with the frame pointer,
 * the parked registers and the reason code. The entry reads CFSR/HFSR/
 * MMFAR/BFAR (core_cm55.h:547-551), snapshots the live BLE recovery health,
 * and parks everything in the Shared-SRAM panic page, then latches and
 * NVIC_SystemReset() — the page survives SYSRESETREQ (spec §3 fact 5).
 *
 * The handler never touches the eMMC (spec §3 fact 4): the driver is safe
 * to call from a task but not from a fault context, so the flush happens in
 * library_task at boot.
 */
#include "panic_dump.h"

#if AP510_ENABLE_PANIC_DUMP

#include <stdio.h>
#include <string.h>

/* The device header brings in core_cm55.h with __DSP_PRESENT + IRQn_Type
 * defined (matching every other src file, e.g. emmc_store.c) — including
 * core_cm55.h directly here fails the CMSIS guard. */
#include "am_mcu_apollo.h"
#include "segger_rtt.h"

/* The exception frame lives on the active stack: DTCM (main stack at
 * 0x2003D000) or Shared SRAM (the C service stacks and arenas; no scheduler
 * heap exists in this image). Anything
 * else means the SP is corrupt — do not dereference it, reading frame[0..7]
 * would re-fault (am_util_faultisr.c's am_valid_sp() guards the same way). */
static bool frame_valid(const uint32_t *frame) {
    const uint32_t addr = (uint32_t)(uintptr_t)frame;
    return (addr >= 0x20000000U) && (addr <= 0x2023FFE4U);
}

/*
 * Called from the naked handlers below via `b` (tail call, AAPCS): r0 =
 * active exception frame, r1 = parked r4..r11, r2 = reason code. Never
 * returns (NVIC_SystemReset after the page write). Not static and not
 * inlined — the assembler branches to this exact symbol.
 */
void panic_dump_fault_entry(uint32_t *frame, const uint32_t *r4_r11, uint32_t reason) {
    panic_dump_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.reason = (panic_dump_reason_t)reason;
    if (frame_valid(frame)) {
        /* M-profile exception frame: [0]=R0 [1]=R1 [2]=R2 [3]=R3 [4]=R12
         * [5]=LR [6]=PC [7]=XPSR (no FPU frame here). */
        ctx.r0_r3[0] = frame[0];
        ctx.r0_r3[1] = frame[1];
        ctx.r0_r3[2] = frame[2];
        ctx.r0_r3[3] = frame[3];
        ctx.lr = frame[5];
        ctx.pc = frame[6];
        ctx.xpsr = frame[7];
    }
    if (r4_r11 != NULL) {
        for (uint32_t i = 0U; i < 8U; ++i) {
            ctx.r4_r11[i] = r4_r11[i];
        }
    }
    ctx.psp = __get_PSP();
    ctx.msp = __get_MSP();
    ctx.cfsr = SCB->CFSR;
    ctx.hfsr = SCB->HFSR;
    ctx.mmfar = SCB->MMFAR;
    ctx.bfar = SCB->BFAR;
    ctx.uptime_ms = rtt_console_uptime_ms();
    /* BLE health is snapshotted inside panic_dump_capture_hard via the weak
     * panic_dump_snapshot_ble_health hook — no fields on the capture ctx. */

    panic_dump_capture_hard(&ctx);

    /* Spec §8 Q2: reset after capture — the device recovers (a transient
     * fault is not a brick) and the page + pending flag survive the reset;
     * the boot-loop guard lives in the page latch, not here. */
    NVIC_SystemReset();
    for (;;) {
    }
}

/* Shared body for the naked handlers: pick the active stack from EXC_RETURN
 * bit 2 (0 -> MSP, 1 -> PSP), park r4..r11 on it, branch to the entry. */
#define PANIC_DUMP_FAULT_ASM(reason_code)                                                          \
    __asm volatile("mov r2, %0\n"                                                                  \
                   "tst lr, #4\n"                                                                  \
                   "ite eq\n"                                                                      \
                   "mrseq r0, msp\n"                                                               \
                   "mrsne r0, psp\n"                                                               \
                   "sub sp, sp, #32\n"                                                             \
                   "stmia sp, {r4-r11}\n"                                                          \
                   "mov r1, sp\n"                                                                  \
                   "b panic_dump_fault_entry\n" ::"i"(reason_code)                                 \
                   : "r0", "r1", "r2", "memory");

/* Strong overrides of the vendor weak handlers (startup_gcc.c:54-65). */
__attribute__((naked, used)) void HardFault_Handler(void) {
    PANIC_DUMP_FAULT_ASM(PANIC_DUMP_REASON_HARDFAULT)
}

__attribute__((naked, used)) void MemManage_Handler(void) {
    PANIC_DUMP_FAULT_ASM(PANIC_DUMP_REASON_MEMMANAGE)
}

__attribute__((naked, used)) void BusFault_Handler(void) {
    PANIC_DUMP_FAULT_ASM(PANIC_DUMP_REASON_BUSFAULT)
}

__attribute__((naked, used)) void UsageFault_Handler(void) {
    PANIC_DUMP_FAULT_ASM(PANIC_DUMP_REASON_USAGEFAULT)
}

__attribute__((naked, used)) void NMI_Handler(void) {
    PANIC_DUMP_FAULT_ASM(PANIC_DUMP_REASON_NMI)
}

/* AP510_ASSERT entry (spec §2.2): prints "[PANIC] ASSERT <file>:<line>",
 * captures the assert site's pc/lr + the file:line string, and resets —
 * same hard path as a fault, same boot-loop latch. Runs in ordinary task /
 * init context (printf is safe there), never inside a fault handler. */
void panic_dump_assert_fail(const char *expr, const char *file, int line) {
    (void)expr;
    printf("[PANIC] ASSERT %s:%d\r\n", file, line);

    char site[PANIC_DUMP_ASSERT_SITE_BYTES];
    (void)snprintf(site, sizeof(site), "%s:%d", file, line);

    panic_dump_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.reason = PANIC_DUMP_REASON_ASSERT;
    ctx.pc = (uint32_t)(uintptr_t)__builtin_return_address(0);
    ctx.lr = ctx.pc;
    ctx.uptime_ms = rtt_console_uptime_ms();
    ctx.assert_site = site;
    /* BLE health is snapshotted inside panic_dump_capture_hard (weak hook). */

    panic_dump_capture_hard(&ctx);
    NVIC_SystemReset();
    for (;;) {
    }
}

#endif /* AP510_ENABLE_PANIC_DUMP */
