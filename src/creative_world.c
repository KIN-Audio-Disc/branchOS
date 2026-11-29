/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * creative_world.c — the native half of the AS World ABI.
 *
 * OFFSETS ARE THE CONTRACT, and they are the offsets in the pinned
 * third_party/leafos/as/world.ts, not a local redesign:
 *
 *   0 u16 magic   2 u8 version  3 u8 screen   4 u8 menuPolar
 *   5 u8 menuLayer 6 u8 playing 7 u8 ringOn   8 u8 inputType
 *   9 u8 inputCode 10 u16 selection 12 u16 sectorCount 14 u32 tick
 *  18 u8 battery  19 u8 packStatus 20 u16 packCount 22 u16 coverId
 *  24 u32 mediaPosition 28 u32 mediaDuration 32 u8 reason 33 u8 hint
 *  34 u16 frameCount 36 rgba fg 40 rgba bg 44 rgba accent 48 u8 layerMask[4]
 *  52 u16 labelLen 54 u16 reserved 56 u8 label[8]
 *
 * What cannot be known is written as zero, by name:
 *   - battery: lk_battery() reports 0 until an LK_EV_POWER sample arrives; its
 *     out-pointers are then untouched, so a zeroed local is the honest value.
 *   - coverId: the native core owns a cover BINDING (a borrowed RGB222
 *     pointer), not a resource-store id. No accessor names an id, so none is
 *     invented; the AS image verb stays dormant until a resource is bound by
 *     a real host.
 *   - inputType/inputCode: the core exposes no "last input" reader. Writing a
 *     guessed code here would make the sketch act on an event that never
 *     happened.
 */
#include "creative_world.h"

#include <stddef.h>
#include <stdint.h>

#include <leafos/leafos_core.h>
#include <leafos/leafos_pack.h>

enum {
    OFFSET_MAGIC = 0,
    OFFSET_VERSION = 2,
    OFFSET_SCREEN = 3,
    OFFSET_MENU_POLAR = 4,
    OFFSET_MENU_LAYER = 5,
    OFFSET_PLAYING = 6,
    OFFSET_RING = 7,
    OFFSET_INPUT_TYPE = 8,
    OFFSET_INPUT_CODE = 9,
    OFFSET_SELECTION = 10,
    OFFSET_SECTORS = 12,
    OFFSET_TICK = 14,
    OFFSET_BATTERY = 18,
    OFFSET_PACK_STATUS = 19,
    OFFSET_PACK_COUNT = 20,
    OFFSET_COVER = 22,
    OFFSET_MEDIA_POS = 24,
    OFFSET_MEDIA_DUR = 28,
    OFFSET_REASON = 32,
    OFFSET_HINT = 33,
    OFFSET_FRAME_COUNT = 34,
    OFFSET_FG = 36,
    OFFSET_BG = 40,
    OFFSET_ACCENT = 44,
    OFFSET_LAYERS = 48,
    OFFSET_LABEL_LEN = 52,
    OFFSET_LABEL = 56
};

static void put_u16(uint8_t *out, size_t at, uint16_t value) {
    out[at] = (uint8_t)(value & 0xffU);
    out[at + 1U] = (uint8_t)((value >> 8) & 0xffU);
}

static void put_u32(uint8_t *out, size_t at, uint32_t value) {
    out[at] = (uint8_t)(value & 0xffU);
    out[at + 1U] = (uint8_t)((value >> 8) & 0xffU);
    out[at + 2U] = (uint8_t)((value >> 16) & 0xffU);
    out[at + 3U] = (uint8_t)((value >> 24) & 0xffU);
}

static uint8_t byte_clamp(int32_t value) {
    if (value <= 0) {
        return 0U;
    }
    return value > 255 ? 255U : (uint8_t)value;
}

void creative_world_write(uint8_t *out, const struct lk_core *core, uint32_t logical_tick) {
    int pct = 0;
    int charging = 0;
    int32_t current = -1;
    int32_t duration;
    uint32_t label_len = 0U;
    size_t i;

    if (out == NULL || core == NULL) {
        return;
    }
    for (i = 0U; i < CREATIVE_WORLD_BYTES; ++i) {
        out[i] = 0U;
    }

    put_u16(out, OFFSET_MAGIC, (uint16_t)CREATIVE_WORLD_MAGIC);
    out[OFFSET_VERSION] = (uint8_t)CREATIVE_WORLD_VERSION;
    out[OFFSET_SCREEN] = byte_clamp(lk_screen(core));
    out[OFFSET_MENU_POLAR] = byte_clamp(lk_menu_polar(core));
    out[OFFSET_MENU_LAYER] = byte_clamp(lk_layer_visible_get(core, 2));
    out[OFFSET_PLAYING] = byte_clamp(lk_playing(core));
    /* The same live ring flag the core uses; both AS fields read it, but only
     * one native fact exists. */
    out[OFFSET_RING] = byte_clamp(lk_menu_polar(core));
    /* inputType / inputCode stay zero: see the header. */
    put_u16(out, OFFSET_SELECTION, byte_clamp(lk_selection(core)));
    put_u16(out, OFFSET_SECTORS, byte_clamp(lk_home_sector_count()));
    put_u32(out, OFFSET_TICK, logical_tick);

    if (lk_battery(core, &pct, &charging) != 0) {
        out[OFFSET_BATTERY] = byte_clamp(pct);
    }

    if (lk_pack_mounted(core) != 0) {
        out[OFFSET_PACK_STATUS] = 1U;
        put_u16(out, OFFSET_PACK_COUNT, byte_clamp(lk_pack_release_count(core)));
        current = lk_pack_current(core);
        if (current >= 0 &&
            lk_pack_release_title(core, current, out + OFFSET_LABEL, CREATIVE_WORLD_LABEL_CAP,
                                  &label_len) == LK_PACK_OK) {
            put_u16(out, OFFSET_LABEL_LEN,
                    (uint16_t)(label_len < CREATIVE_WORLD_LABEL_CAP ? label_len
                                                                    : CREATIVE_WORLD_LABEL_CAP));
        }
        /* coverId stays zero: no native resource id exists (see above). */
    }

    put_u32(out, OFFSET_MEDIA_POS, (uint32_t)lk_media_position(core));
    duration = lk_media_duration(core);
    if (duration > 0) {
        put_u32(out, OFFSET_MEDIA_DUR, (uint32_t)duration);
    }
    out[OFFSET_REASON] = byte_clamp(lk_reason(core));
    out[OFFSET_HINT] = lk_hint_ticks(core) > 0 ? 1U : 0U;
    /* One presented frame per two 60 Hz logical ticks (AS runtime gate). */
    put_u16(out, OFFSET_FRAME_COUNT, (uint16_t)(logical_tick >> 1));

    put_u32(out, OFFSET_FG, lk_tokens_get(core, 0));
    put_u32(out, OFFSET_BG, lk_tokens_get(core, 1));
    put_u32(out, OFFSET_ACCENT, lk_tokens_get(core, 2));
    for (i = 0U; i < 4U; ++i) {
        out[OFFSET_LAYERS + i] = lk_layer_visible_get(core, (int32_t)i) > 0 ? 1U : 0U;
    }
}
