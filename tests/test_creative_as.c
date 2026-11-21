/* Creative AS device gate: the pinned module runs under WAMR and its ops are
 * replayed through the ONE native gyrfalcon core. No pixel golden is changed;
 * the assertion is that a live World frame changes the core hash and that the
 * 60 Hz caller's odd/repeat ticks are refused by name. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <leafos/leafos_core.h>

#include "as_timing.h"
#include "creative_as_bridge.h"
#include "generated/creative_wasm.inc"

static uint8_t s_arena[LK_CORE_ARENA_BYTES];

int main(void) {
    lk_core *core;
    creative_as_bridge_t bridge;
    uint64_t before;
    uint64_t after;
    gfx_stats stats;
    creative_as_status_t status;
    uint32_t draw_before;
    uint32_t op_before;
    uint32_t quant_before;
    uint32_t clock_hz;
    uint32_t now_cycles;

    assert(strcmp(CREATIVE_WASM_SHA256,
                  "db62cf3c3ea2f304f926c43f4a7d5c6f08f901da559fbdd35f972d03a72c5884") == 0);
    assert(CREATIVE_WASM_BYTES == 45989U);
    assert(g_creative_wasm[0] == 0x00U && g_creative_wasm[1] == 0x61U);

    core = lk_init(s_arena, sizeof(s_arena), &LK_PROFILE_KIN_BASE);
    assert(core != NULL);
    before = lk_frame_hash(core);

    assert(creative_as_bridge_init(&bridge, core));
    assert(bridge.ready);
    assert(creative_as_bridge_presented(&bridge) == 1U);

    /* Host timing is monotonic with a known 1 MHz scale; no device budget is
     * asserted here. The bridge counters start at zero and only advance. */
    clock_hz = ap510_as_timing_freq_hz();
    assert(clock_hz == 1000000U);
    now_cycles = ap510_as_timing_now_cycles();
    assert(now_cycles > 0U);
    assert(ap510_as_timing_now_cycles() >= now_cycles);
    assert(ap510_as_timing_elapsed_us(now_cycles, now_cycles) == 0U);
    draw_before = creative_as_bridge_draw_us(&bridge);
    op_before = creative_as_bridge_op_us(&bridge);
    quant_before = creative_as_bridge_quant_us(&bridge);
    assert(draw_before == 0U && op_before == 0U && quant_before == 0U);

    /* Tick 1 is an odd logical tick: the World is refreshed but nothing is
     * presented and no ops reach the core. */
    status = creative_as_bridge_tick(&bridge, core, 1U);
    assert(status == CREATIVE_AS_NOT_PRESENT);
    assert(creative_as_bridge_ops_len(&bridge) == 0U);
    assert(creative_as_bridge_presented(&bridge) == 1U);
    assert(creative_as_bridge_draw_us(&bridge) >= draw_before);
    assert(creative_as_bridge_op_us(&bridge) >= op_before);
    assert(creative_as_bridge_quant_us(&bridge) >= quant_before);

    /* Tick 2 presents: the AS ops are replayed through lk_sketch_replay. */
    status = creative_as_bridge_tick(&bridge, core, 2U);
    assert(status == CREATIVE_AS_OK);
    assert(creative_as_bridge_ops_len(&bridge) > 0U);
    assert(creative_as_bridge_presented(&bridge) == 2U);
    after = lk_frame_hash(core);
    assert(after != before);
    stats = lk_frame_stats(core);
    assert(stats.gfx_ops > 0);
    assert(stats.dirty_lines > 0);
    assert(creative_as_bridge_draw_us(&bridge) > draw_before);
    assert(creative_as_bridge_op_us(&bridge) > op_before);
    assert(creative_as_bridge_quant_us(&bridge) > quant_before);

    /* A repeated or backwards tick is refused before any WASM call. */
    assert(creative_as_bridge_tick(&bridge, core, 2U) == CREATIVE_AS_REFUSED_REPEAT);
    assert(creative_as_bridge_tick(&bridge, core, 1U) == CREATIVE_AS_REFUSED_REPEAT);
    assert(creative_as_bridge_presented(&bridge) == 2U);

    printf("CREATIVE_AS device=1 op_bytes=%zu hash=%016llx present=30Hz "
           "draw_us=%u op_us=%u quant_us=%u clock_hz=%u\n",
           creative_as_bridge_ops_len(&bridge), (unsigned long long)after,
           (unsigned int)creative_as_bridge_draw_us(&bridge),
           (unsigned int)creative_as_bridge_op_us(&bridge),
           (unsigned int)creative_as_bridge_quant_us(&bridge), (unsigned int)clock_hz);
    return 0;
}
