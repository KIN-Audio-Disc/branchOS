/* Your fast, hot-reloadable UI layer. No IRQs, DMA, or raw pointers here. */
#include <stdint.h>

#include "player_api.h"

/*
 * A tiny KIN "logo": a disc with a pink core and ring on a dark field,
 * generated deterministically at setup(). Registered as a two-LOD RGB565
 * resource, so a connected client streams the 16x16 thumbnail (LOD 0) first
 * and then escalates to the 32x32 full LOD (KDP.md §4).
 *
 * The sketch does NOT draw it: the pinned guest ABI publishes no picture door
 * (KDP_OP_IMAGE 0xCA is a wire-only row, ops.json abi.ops lists clear,
 * fill_rect, log_i32 and res_declare), so a sketch-side blit would be an
 * import the owner's pin never declared. The resource still streams, which is
 * what this sketch demonstrates.
 */
#define LOGO_RESOURCE_ID 1
#define LOGO_LOD0_SIZE 16
#define LOGO_LOD1_SIZE 32

static uint16_t g_logo_lod0[LOGO_LOD0_SIZE * LOGO_LOD0_SIZE];
static uint16_t g_logo_lod1[LOGO_LOD1_SIZE * LOGO_LOD1_SIZE];
static player_resource_lod_t g_logo_lods[2];

static int32_t x;
static int32_t velocity;

static uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((uint16_t)(r & 0xF8U) << 8) | ((uint16_t)(g & 0xFCU) << 3) |
                      (uint16_t)(b >> 3));
}

static void fill_logo(uint16_t *out, int32_t size) {
    const int32_t c = (size - 1) / 2;
    const int32_t r = size / 3;
    const int32_t ring = r - 2;
    const int32_t core = r / 2;
    const uint16_t bg = rgb565(0x10, 0x14, 0x1C);
    const uint16_t fill = rgb565(0x36, 0xD6, 0xFF);
    const uint16_t accent = rgb565(0xFF, 0x4F, 0x8B);
    int32_t y;

    for (y = 0; y < size; ++y) {
        int32_t px;
        for (px = 0; px < size; ++px) {
            const int32_t dx = px - c;
            const int32_t dy = y - c;
            const int32_t d2 = dx * dx + dy * dy;
            uint16_t colour = bg;
            if (d2 <= r * r) {
                colour = fill;
                if (d2 > ring * ring || d2 <= core * core) {
                    colour = accent;
                }
            }
            out[y * size + px] = colour;
        }
    }
}

__attribute__((export_name("setup"))) void setup(void) {
    x = 12;
    velocity = 3;

    fill_logo(g_logo_lod0, LOGO_LOD0_SIZE);
    fill_logo(g_logo_lod1, LOGO_LOD1_SIZE);

    /* LOD 0 first; both LODs are 16-bit RGB565 in this module's linear
     * memory. The host copies them out, so the table only lives for the call. */
    g_logo_lods[0].width = LOGO_LOD0_SIZE;
    g_logo_lods[0].height = LOGO_LOD0_SIZE;
    g_logo_lods[0].offset = (uint32_t)(uintptr_t)g_logo_lod0;
    g_logo_lods[0].length = (int32_t)sizeof(g_logo_lod0);
    g_logo_lods[1].width = LOGO_LOD1_SIZE;
    g_logo_lods[1].height = LOGO_LOD1_SIZE;
    g_logo_lods[1].offset = (uint32_t)(uintptr_t)g_logo_lod1;
    g_logo_lods[1].length = (int32_t)sizeof(g_logo_lod1);
    player_resource_register(LOGO_RESOURCE_ID, 0, 0, 2, g_logo_lods);
}

__attribute__((export_name("draw"))) void draw(uint32_t elapsed_ms) {
    (void)elapsed_ms;
    player_clear(0x10141CFFU);
    player_fill_rect(x, 88, 64, 64, 0x36D6FFFFU);
    player_fill_rect(96, 196, 48, 8, 0xFF4F8BFFU);

    x += velocity;
    if (x <= 0 || x >= 176) {
        velocity = -velocity;
    }
}
