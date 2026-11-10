/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Raster-merge digest driver (ENGINE side).
 *
 * Rasterises the merge corpus of docs/GYRFALCON_MERGE.md item 2 with the
 * ENGINE implementation (src/gyrfalcon_raster.c) on a 32x32 canvas and
 * prints one line per case:
 *
 *   <id> <name> count=<set pixels> hash=<FNV-1a 32-bit over canonical bytes>
 *
 * The canonical byte for pixel (x, y) is 1 when the RGB565 pixel is nonzero
 * (drawn WHITE 0xFFFF on BLACK 0x0000 with GFX_BLEND_SRC) and 0 otherwise.
 * The WEBSITE twin (built in /tmp, NOT committed: WEBSITE is read-only
 * reference for this task) renders the same corpus with leafos-gfx
 * (LK_ON onto a cleared 1-bpp canvas) and prints the same line format, so
 * the two outputs diff byte-for-byte.
 *
 * Corpus coverage (per the dispatch): zero and negative dimensions, 1x1,
 * width-1 lines at every octant, discs at r=0..8 including r=2, shapes
 * clipped at all four edges, plus the input-cap and INT32 overflow
 * boundaries (post-fix both sides clip/reject to zero pixels here).
 *
 * Build (from the template root):
 *   cc -std=c11 -Wall -Wextra -Werror -I src \
 *      tools/raster_digest/digest_engine.c \
 *      src/gyrfalcon_core.c src/gyrfalcon_raster.c \
 *      -o /tmp/digest_engine
 *   /tmp/digest_engine > /tmp/digest_engine.txt
 */
#include <stdint.h>
#include <stdio.h>

#include "gyrfalcon_raster.h"

#define DW 32
#define DH 32

static uint16_t g_fb[DW * DH];

static gfx_painter_t make_painter(void) {
    gfx_painter_t p;

    for (size_t i = 0; i < (size_t)(DW * DH); ++i) {
        g_fb[i] = 0x0000U;
    }
    p.fb.pixels = g_fb;
    p.fb.stride = DW;
    p.fb.width = DW;
    p.fb.height = DH;
    p.clip.x = 0;
    p.clip.y = 0;
    p.clip.w = DW;
    p.clip.h = DH;
    p.blend = GFX_BLEND_SRC;
    return p;
}

/* FNV-1a 32-bit over the canonical 1/0 bytes, row-major. */
static void emit(const char *id, const char *name) {
    uint32_t h = 2166136261U;
    unsigned count = 0U;

    for (int y = 0; y < DH; ++y) {
        for (int x = 0; x < DW; ++x) {
            uint8_t b = g_fb[(size_t)y * DW + (size_t)x] != 0U ? 1U : 0U;
            count += b;
            h ^= b;
            h *= 16777619U;
        }
    }
    printf("%s %s count=%u hash=%08x\n", id, name, count, h);
}

#define RECT(id, name, x, y, w, h)                                                                 \
    do {                                                                                           \
        gfx_painter_t p = make_painter();                                                          \
        gfx_raster_fill_rect(&p, (x), (y), (w), (h), 0xFFFFU);                                      \
        emit((id), (name));                                                                        \
    } while (0)

#define LINE(id, name, x0, y0, x1, y1)                                                             \
    do {                                                                                           \
        gfx_painter_t p = make_painter();                                                          \
        gfx_raster_line(&p, (x0), (y0), (x1), (y1), 1, 0xFFFFU);                                    \
        emit((id), (name));                                                                        \
    } while (0)

#define DISC(id, name, cx, cy, r)                                                                  \
    do {                                                                                           \
        gfx_painter_t p = make_painter();                                                          \
        gfx_raster_fill_circle(&p, (cx), (cy), (r), 0xFFFFU);                                       \
        emit((id), (name));                                                                        \
    } while (0)

int main(void) {
    /* Zero / negative / degenerate rects. */
    RECT("R01", "rect_zero_w", 8, 8, 0, 4);
    RECT("R02", "rect_zero_h", 8, 8, 4, 0);
    RECT("R03", "rect_zero_both", 8, 8, 0, 0);
    RECT("R04", "rect_neg_w", 8, 8, -3, 4);
    RECT("R05", "rect_neg_h", 8, 8, 4, -3);
    RECT("R06", "rect_neg_both", 12, 12, -4, -4);
    /* 1x1 and basic. */
    RECT("R07", "rect_1x1", 10, 10, 1, 1);
    RECT("R08", "rect_basic", 2, 2, 4, 4);
    /* Clipped at all four edges + full-bleed. */
    RECT("R09", "rect_clip_left", -3, 8, 8, 6);
    RECT("R10", "rect_clip_right", 28, 8, 8, 6);
    RECT("R11", "rect_clip_top", 8, -3, 6, 8);
    RECT("R12", "rect_clip_bottom", 8, 28, 6, 8);
    RECT("R13", "rect_clip_all", -2, -2, 36, 36);
    /* Input cap and overflow boundaries (post-fix: zero pixels). */
    RECT("R14", "rect_cap", 0, 0, 5000, 4);
    RECT("R15", "rect_overflow_x1", 2147483644, 8, 10, 4);
    RECT("R16", "rect_min_origin", (-2147483647 - 1), 0, 4, 4);

    /* Width-1 lines: E, NE-shallow, NE-diag, N, NW-diag, W, SW-diag, S,
     * SE-diag (all eight octants), zero-length, four-edge clips,
     * reversed diagonal, steep cross. */
    LINE("L01", "line_E", 16, 16, 28, 16);
    LINE("L02", "line_NE_shallow", 16, 16, 28, 10);
    LINE("L03", "line_NE_diag", 16, 16, 26, 6);
    LINE("L04", "line_N", 16, 16, 16, 4);
    LINE("L05", "line_NW_diag", 16, 16, 4, 4);
    LINE("L06", "line_W", 16, 16, 4, 16);
    LINE("L07", "line_SW_diag", 16, 16, 4, 28);
    LINE("L08", "line_S", 16, 16, 16, 28);
    LINE("L09", "line_SE_diag", 16, 16, 28, 28);
    LINE("L10", "line_zero", 10, 10, 10, 10);
    LINE("L11", "line_clip_left", -8, 8, 12, 8);
    LINE("L12", "line_clip_right", 20, 24, 40, 24);
    LINE("L13", "line_clip_top", 8, -8, 8, 12);
    LINE("L14", "line_clip_bottom", 24, 20, 24, 40);
    LINE("L15", "line_diag_reversed", 29, 29, 2, 2);
    LINE("L16", "line_steep_cross", 2, 30, 29, 2);

    /* Discs r=0..8 at the centre, four-edge clips, negative r, cap r. */
    DISC("D00", "disc_r0", 16, 16, 0);
    DISC("D01", "disc_r1", 16, 16, 1);
    DISC("D02", "disc_r2", 16, 16, 2);
    DISC("D03", "disc_r3", 16, 16, 3);
    DISC("D04", "disc_r4", 16, 16, 4);
    DISC("D05", "disc_r5", 16, 16, 5);
    DISC("D06", "disc_r6", 16, 16, 6);
    DISC("D07", "disc_r7", 16, 16, 7);
    DISC("D08", "disc_r8", 16, 16, 8);
    DISC("D09", "disc_clip_left", -2, 16, 5);
    DISC("D10", "disc_clip_right", 34, 16, 5);
    DISC("D11", "disc_clip_top", 16, -2, 5);
    DISC("D12", "disc_clip_bottom", 16, 34, 5);
    DISC("D13", "disc_neg_r", 16, 16, -3);
    DISC("D14", "disc_cap_r", 16, 16, 5000);
    return 0;
}
