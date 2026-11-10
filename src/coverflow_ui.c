/* SPDX-License-Identifier: BSD-3-Clause */
#include "coverflow_ui.h"

#include <stdio.h>
#include <string.h>

#include "audio_player.h"
#include "cover_art.h"
#include "display_service.h"
#include "kin_font.h"
#include "kin_input.h"
#include "player_state.h"

/* ── Strip geometry ─────────────────────────────────────────────────────── */

/* Three tiles drawn: selected (offset 0) at 120x120, one 80x80 tile each
 * side. Centres sit at ±96 so the adjacent tiles tuck 4 px behind the
 * selected one, which reads as a fan rather than three floating squares. */
#define COVERFLOW_TILE_SELECTED 120
#define COVERFLOW_TILE_ADJACENT 80
#define COVERFLOW_TILE_CENTRE_OFFSET 96
#define COVERFLOW_STRIP_CENTRE_Y 116

/* Cover-art resource ids: browse slots own base+0..2 (left, selected, right),
 * the now-playing screen owns base+3. Fixed per role, so art for a track that
 * scrolls between roles is regenerated into the new slot — cheap for the
 * placeholder and always consistent. */
#define COVERFLOW_RID_LEFT (COVER_ART_RESOURCE_BASE + 0U)
#define COVERFLOW_RID_MID (COVER_ART_RESOURCE_BASE + 1U)
#define COVERFLOW_RID_RIGHT (COVER_ART_RESOURCE_BASE + 2U)
#define COVERFLOW_RID_PLAYING (COVER_ART_RESOURCE_BASE + 3U)

#define COVERFLOW_BROWSE_SLOTS 3U
#define COVERFLOW_SLOTS 4U

/* Text metrics: the 5x7 face scales by whole integers, so a request for
 * 14 px renders 14 px tall glyphs with 12 px advance; 7 px renders 7 px with
 * a 6 px advance. Titles clamp to 200 px of panel width. */
#define COVERFLOW_TITLE_SIZE 14U
#define COVERFLOW_ARTIST_SIZE 7U
#define COVERFLOW_TEXT_MAX_PX 200U

/* Palette: background, tile backing, dimmed text, accent, and the faint
 * footer. 0xRRGGBBAA, NemaGFX byte order, matching the rest of the repo. */
#define COVERFLOW_BG 0x10141CFFU
#define COVERFLOW_TILE_BACK 0x1B2027FFU
#define COVERFLOW_TEXT_DIM 0x8A93A2FFU
#define COVERFLOW_ACCENT 0x36D6FFFFU
#define COVERFLOW_TEXT_BRIGHT 0xF5F7FAFFU

static const track_list_t *s_track_list;
static uint32_t s_generation;
static int32_t s_last_encoder_position;

/* List index each slot currently holds art for; UINT32_MAX = none. */
static uint32_t s_slot_track[COVERFLOW_SLOTS];

static uint32_t wrap_index(int32_t value, uint32_t count) {
    if (count == 0U) {
        return 0U;
    }
    int32_t span = (int32_t)count;
    int32_t wrapped = value % span;
    if (wrapped < 0) {
        wrapped += span;
    }
    return (uint32_t)wrapped;
}

/* ── Art loading ────────────────────────────────────────────────────────── */

/* Make sure `slot` holds the art for list index `index`; returns the entry
 * (or NULL when the index is out of range). */
static const track_entry_t *coverflow_ensure_art(uint32_t slot, uint32_t index,
                                                 uint16_t resource_id) {
    const track_entry_t *entry;
    uint16_t rid = resource_id;

    if (s_track_list == NULL) {
        return NULL;
    }
    if (index >= s_track_list->count) {
        return NULL;
    }
    entry = &s_track_list->tracks[index];

    if (s_slot_track[slot] != index) {
        if (!cover_art_load(entry->catalog_index, rid)) {
            rid = 0U; /* no art; the tile backing shows through */
        }
        s_slot_track[slot] = index;
    }
    if (rid == 0U) {
        return entry; /* caller must draw the backing-only tile */
    }
    return entry;
}

static void coverflow_invalidate_art(void) {
    uint32_t i;
    for (i = 0; i < COVERFLOW_SLOTS; ++i) {
        s_slot_track[i] = UINT32_MAX;
    }
    cover_art_reset();
}

/* ── Text helpers ───────────────────────────────────────────────────────── */

/*
 * Draw a UTF-8 run centred on `cx`, truncated with "..." to fit
 * COVERFLOW_TEXT_MAX_PX. The baked face has a constant advance per byte, so
 * fitting is arithmetic, not a measurement loop.
 */
static void draw_text_centred(int32_t cx, int32_t y, uint8_t size_px, uint32_t rgba,
                              const char *text) {
    const uint32_t scale = kin_font_scale(size_px);
    const uint32_t advance = KIN_FONT_GLYPH_ADVANCE * scale;
    const size_t len = strlen(text);
    size_t shown = len;
    char buffer[ID3_TEXT_BYTES + 3U];

    if (advance != 0U && len * advance > COVERFLOW_TEXT_MAX_PX) {
        size_t keep = COVERFLOW_TEXT_MAX_PX / advance;
        if (keep > 3U) {
            keep -= 3U; /* room for the ellipsis */
        }
        if (keep > sizeof(buffer) - 4U) {
            keep = sizeof(buffer) - 4U;
        }
        memcpy(buffer, text, keep);
        buffer[keep] = '.';
        buffer[keep + 1U] = '.';
        buffer[keep + 2U] = '.';
        buffer[keep + 3U] = '\0';
        text = buffer;
        shown = keep + 3U;
    }

    {
        const uint32_t width = kin_font_text_width(size_px, text, shown);
        display_service_text(cx - (int32_t)(width / 2U), y, 0U, size_px, rgba, text, shown);
    }
}

/* ── Tile drawing ───────────────────────────────────────────────────────── */

/* One strip tile: dark backing square, then the art blitted over it. The
 * selected tile is drawn last (its 4 px of overlap wins) and at full alpha;
 * adjacent tiles are dimmed by distance. */
static void draw_tile(int32_t x, int32_t y, int32_t size, uint16_t resource_id, uint8_t alpha) {
    display_service_fill_rect(x, y, size, size, COVERFLOW_TILE_BACK);

    if (resource_id != 0U && cover_art_lookup(resource_id) != NULL) {
        display_service_blit(x, y, size, size, resource_id, alpha);
    }
}

static void draw_coverflow_strip(void) {
    const uint32_t count = (s_track_list != NULL) ? s_track_list->count : 0U;
    const uint32_t selected = g_player.selected_track;
    int32_t centre_x = (int32_t)DISPLAY_WIDTH / 2;

    if (count == 0U) {
        return;
    }

    /* Adjacent tiles first so the selected tile (drawn last) overlaps them. */
    {
        static const int32_t kOffsets[2] = {-1, 1};
        static const uint16_t kRids[2] = {COVERFLOW_RID_LEFT, COVERFLOW_RID_RIGHT};
        int i;

        for (i = 0; i < 2; ++i) {
            const uint32_t index = wrap_index((int32_t)selected + kOffsets[i], count);
            const track_entry_t *entry = coverflow_ensure_art((uint32_t)i, index, kRids[i]);
            const int32_t size = COVERFLOW_TILE_ADJACENT;
            const int32_t x = centre_x + kOffsets[i] * COVERFLOW_TILE_CENTRE_OFFSET - size / 2;
            const int32_t y = COVERFLOW_STRIP_CENTRE_Y - size / 2;

            (void)entry;
            draw_tile(x, y, size, (cover_art_lookup(kRids[i]) != NULL) ? kRids[i] : 0U, 140U);
        }
    }

    /* Selected tile, full alpha, with title and artist underneath. */
    {
        const track_entry_t *entry = coverflow_ensure_art(2U, selected, COVERFLOW_RID_MID);
        const int32_t size = COVERFLOW_TILE_SELECTED;
        const int32_t x = centre_x - size / 2;
        const int32_t y = COVERFLOW_STRIP_CENTRE_Y - size / 2;
        const uint16_t rid = (cover_art_lookup(COVERFLOW_RID_MID) != NULL) ? COVERFLOW_RID_MID : 0U;

        draw_tile(x, y, size, rid, 255U);

        /* Selection underline, fixed under the centre tile. */
        display_service_fill_rect(centre_x - COVERFLOW_TILE_ADJACENT / 2,
                                  COVERFLOW_STRIP_CENTRE_Y + COVERFLOW_TILE_SELECTED / 2,
                                  COVERFLOW_TILE_ADJACENT, 3, COVERFLOW_ACCENT);

        if (entry != NULL) {
            draw_text_centred(centre_x, COVERFLOW_STRIP_CENTRE_Y + 62, COVERFLOW_TITLE_SIZE,
                              COVERFLOW_TEXT_BRIGHT, entry->title);
            draw_text_centred(centre_x, COVERFLOW_STRIP_CENTRE_Y + 80, COVERFLOW_ARTIST_SIZE,
                              COVERFLOW_TEXT_DIM, entry->artist);
        }
    }

    /* Footer: position in the library. */
    {
        char footer[24];
        (void)snprintf(footer, sizeof(footer), "%u / %u", (unsigned int)(selected + 1U),
                       (unsigned int)count);
        draw_text_centred(centre_x, 218, COVERFLOW_ARTIST_SIZE, COVERFLOW_TEXT_DIM, footer);
    }
}

/* ── Loading spinner ────────────────────────────────────────────────────── */

/* Four dots orbiting the selected tile, phase = frame number. Integer sine
 * lookup (16 positions) is plenty for a 120 px orbit. */
static void draw_spinner(uint32_t frame_number) {
    static const int32_t kSin16[16] = {0, 98,  181,  236,  256,  236,  181,  98,
                                       0, -98, -181, -236, -256, -236, -181, -98};
    const int32_t radius = 46;
    const int32_t centre_x = (int32_t)DISPLAY_WIDTH / 2;
    const int32_t centre_y = COVERFLOW_STRIP_CENTRE_Y;
    int32_t i;

    for (i = 0; i < 4; ++i) {
        const int32_t index = ((int32_t)frame_number + i * 4) % 16;
        const int32_t x = centre_x + (kSin16[index] * radius) / 256;
        const int32_t y = centre_y + (kSin16[(index + 4) % 16] * radius) / 256;

        display_service_circle(x, y, 5, COVERFLOW_ACCENT);
    }
}

/* ── Now playing ────────────────────────────────────────────────────────── */

static void draw_now_playing(uint32_t frame_number) {
    const player_audio_ops_t *ops = player_state_audio_ops();
    const track_entry_t *entry;
    uint32_t position_ms = 0U;
    uint32_t duration_ms = 0U;
    int32_t centre_x = (int32_t)DISPLAY_WIDTH / 2;

    (void)frame_number;

    if (s_track_list == NULL || g_player.current_track >= s_track_list->count) {
        return;
    }
    entry = coverflow_ensure_art(3U, g_player.current_track, COVERFLOW_RID_PLAYING);
    if (entry == NULL) {
        return;
    }

    /* Art, 120x120, upper third. */
    display_service_fill_rect(60, 16, COVERFLOW_TILE_SELECTED, COVERFLOW_TILE_SELECTED,
                              COVERFLOW_TILE_BACK);
    if (cover_art_lookup(COVERFLOW_RID_PLAYING) != NULL) {
        display_service_blit(60, 16, COVERFLOW_TILE_SELECTED, COVERFLOW_TILE_SELECTED,
                             COVERFLOW_RID_PLAYING, 255U);
    }

    draw_text_centred(centre_x, 148, COVERFLOW_TITLE_SIZE, COVERFLOW_TEXT_BRIGHT, entry->title);
    draw_text_centred(centre_x, 166, COVERFLOW_ARTIST_SIZE, COVERFLOW_TEXT_DIM, entry->artist);

    /* Progress bar + elapsed/total. */
    duration_ms = entry->duration_ms;
    if (ops != NULL && ops->position_ms != NULL) {
        position_ms = ops->position_ms();
    }
    {
        const int32_t bar_width = 176;
        const int32_t bar_x = centre_x - bar_width / 2;
        uint32_t filled = 0U;

        display_service_fill_rect(bar_x, 192, bar_width, 3, COVERFLOW_TILE_BACK);
        if (duration_ms > 0U) {
            if (position_ms >= duration_ms) {
                filled = (uint32_t)bar_width;
            } else {
                filled = (uint32_t)(((uint64_t)position_ms * (uint64_t)bar_width) /
                                    (uint64_t)duration_ms);
            }
        }
        if (filled > 0U) {
            display_service_fill_rect(bar_x, 192, (int32_t)filled, 3, COVERFLOW_ACCENT);
        }
    }

    {
        char time_text[24];
        (void)snprintf(
            time_text, sizeof(time_text), "%u:%02u / %u:%02u", (unsigned int)(position_ms / 60000U),
            (unsigned int)((position_ms / 1000U) % 60U), (unsigned int)(duration_ms / 60000U),
            (unsigned int)((duration_ms / 1000U) % 60U));
        draw_text_centred(centre_x, 204, COVERFLOW_ARTIST_SIZE, COVERFLOW_TEXT_DIM, time_text);
    }

    if (ops != NULL && ops->state != NULL && ops->state() == (int32_t)AUDIO_PLAYER_PAUSED) {
        draw_text_centred(centre_x, 218, COVERFLOW_ARTIST_SIZE, 0xFFD166FFU, "paused");
    }
}

/* ── Public API ─────────────────────────────────────────────────────────── */

void coverflow_ui_set_track_list(const track_list_t *list) {
    s_track_list = (list != NULL) ? list : &g_track_list;
}

void coverflow_ui_init(void) {
    uint32_t i;

    s_track_list = &g_track_list;
    s_generation = g_track_list.generation;
    s_last_encoder_position = kin_input_encoder_position();
    for (i = 0; i < COVERFLOW_SLOTS; ++i) {
        s_slot_track[i] = UINT32_MAX;
    }
    cover_art_reset();
    player_state_seed_scroll(s_last_encoder_position);
}

void coverflow_ui_render(uint32_t frame_number) {
    const track_list_t *list = (s_track_list != NULL) ? s_track_list : &g_track_list;
    const uint32_t gen_a = list->generation;
    int32_t position;

    /* Seqlock: odd generation, or a generation that moved between the check
     * above and the reads below, means the library task is mid-rebuild. Draw
     * nothing this frame (the background was already cleared) and re-sync on
     * the next one — never read a half-written entry. */
    if ((gen_a & 1U) != 0U) {
        return;
    }
    if (gen_a != s_generation) {
        const uint32_t gen_b = list->generation;

        if (gen_b != gen_a) {
            return; /* rebuild finished mid-check; next frame re-syncs */
        }
        s_generation = gen_a;
        coverflow_invalidate_art();

        /* The library changed under us: re-clamp the selection and drop a
         * now-playing track that no longer exists. */
        if (s_track_list->count == 0U) {
            g_player.state = PLAYER_STATE_BROWSE;
            if (player_state_audio_ops() != NULL && player_state_audio_ops()->stop != NULL) {
                player_state_audio_ops()->stop();
            }
        } else if (g_player.state == PLAYER_STATE_PLAYING &&
                   g_player.current_track >= s_track_list->count) {
            g_player.state = PLAYER_STATE_BROWSE;
        }
    }

    /* Consume this frame's input snapshot and advance the state machine. */
    position = kin_input_encoder_position();
    player_state_handle_input(position - s_last_encoder_position, kin_input_take_press_event(),
                              kin_input_pressed());
    s_last_encoder_position = position;
    player_state_tick(frame_number);

    switch (g_player.state) {
    case PLAYER_STATE_BROWSE:
        draw_coverflow_strip();
        break;
    case PLAYER_STATE_LOADING:
        draw_coverflow_strip();
        draw_spinner(frame_number);
        break;
    case PLAYER_STATE_PLAYING:
        draw_now_playing(frame_number);
        break;
    case PLAYER_STATE_BACK:
        draw_coverflow_strip();
        break;
    }
}
