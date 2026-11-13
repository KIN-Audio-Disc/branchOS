/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * leafos_port.c — leafOS's first frame on the device.
 *
 * WHAT THIS IS. The whole host contract leafOS asks a platform for, in the
 * smallest form that can be measured: one caller-owned arena, one init, one
 * tick, one frame. Nothing here paints a panel, maps a wheel or reads a track —
 * those are the port, and this is the measurement that decides whether the port
 * is affordable before anyone writes it.
 *
 * WHY IT EXISTS. `LK_CORE_ARENA_BYTES` is 307,712 B and it is ONE static block
 * (the core, the work plane, the framebuffer, the medallion snapshot, the pack,
 * the user image and the sketch producer all live inside it — see
 * include/leafos/leafos_core.h, "THE TAIL NOW CARRIES FOUR REGIONS"). Shared
 * SRAM had 323,296 B free before this file existed, so the headroom claim is
 * 15,584 B and it is the whole feasibility argument for step 5. A header sum is
 * not a linker verdict: this file makes the allocator and the linker say the
 * same number, and `make size` then reports both.
 *
 * NOT IN THE SHIPPING IMAGE. Behind AP510_ENABLE_LEAFOS, default OFF, and it
 * calls nothing that already runs. Remove the option and the image is byte-for-
 * byte what it was.
 *
 * TWO USERS OF THIS ARENA, ONE DEFINITION. As a measurement (AP510_ENABLE_LEAFOS
 * alone) this file is the only caller and main() runs leafos_port_init(). As a
 * UI source (AP510_UI_SOURCE=leafos) src/ui_source_leafos.c lk_init's the same
 * arena and ticks it every frame, and main() skips leafos_port_init() so the
 * arena is carved once. Both are the same 307,712 B block; `make size` reports
 * it either way.
 */
#include "leafos_port.h"

#include <stdio.h>

#include <leafos/leafos_core.h>

/*
 * The one arena. 8-aligned because the regions carved out of it carry uint64_t
 * state (lk_core's tick counter) and a misaligned carve is a HardFault rather
 * than a warning.
 *
 * .sram_bss, not plain .bss. The linker script sends .bss to MCU_TCM, which is
 * 245,760 B, so a 307,712 B uninitialized static there does not overflow quietly
 * — the link dies with "cannot move location counter backwards". The script
 * documents the right place for it (modules/nsx-ambiq-sdk/.../linker_script_sbl.ld:
 * "Uninitialized data in Shared SRAM: place with __attribute__((section(".sram_bss")))"),
 * and Shared SRAM is where the 323,296 B of headroom is.
 */
/*
 * EXTERNAL LINKAGE, not static: src/ui_source_leafos.c is the second user.
 * When AP510_UI_SOURCE=leafos the UI source lk_init's this same arena and ticks
 * it, and this file's init is compiled out of the boot path (src/main.c) rather
 * than allocating a second one — the arena is the single 307,712 B cost of the
 * layer and it may exist exactly once. leafos_port.h is not part of this change,
 * so the symbol is declared where it is used instead of in that header.
 */
uint8_t g_leafos_arena[LK_CORE_ARENA_BYTES] __attribute__((aligned(8), section(".sram_bss")));
static lk_core *g_core;

int leafos_port_init(void) {
    g_core = lk_init(g_leafos_arena, sizeof g_leafos_arena, &LK_PROFILE_KIN_BASE);
    if (g_core == NULL) {
        /* lk_init returns NULL when the arena is short — it is a refusal, not a
         * crash, which is exactly why the size is asserted here as well. */
        printf("[ERROR] leafOS: lk_init refused a %u B arena\r\n",
               (unsigned int)sizeof g_leafos_arena);
        return -1;
    }

    /* One tick with no events: the frame a host gets before any input exists.
     * It is deterministic and hashable, so this line is comparable against the
     * emulator's frame 0 in the same profile. */
    lk_tick(g_core, NULL, 0);

    printf("[INFO] leafOS: arena %u B, frame %u hash %016llx overflow %d\r\n",
           (unsigned int)sizeof g_leafos_arena, (unsigned int)lk_tick_index(g_core),
           (unsigned long long)lk_frame_hash(g_core), lk_overflow(g_core));
    return 0;
}
