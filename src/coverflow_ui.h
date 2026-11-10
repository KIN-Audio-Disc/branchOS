/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN coverflow UI.
 *
 * The main music-player screen on the 240x240 round LCD: a cover-flow strip
 * of album art, a now-playing view, and the state machine that moves between
 * them. Display-task only — this is the module render_frame() calls instead
 * of the fallback scene once a track list exists.
 *
 * Input flows in here: the ring encoder position, press edges and press level
 * are read from kin_input once per frame, fed to player_state_handle_input(),
 * and the state machine's tick drives what this renderer draws. The mirror
 * sees exactly these primitives, so what the phone shows is what the device
 * draws.
 *
 * Layout: the strip reserves five positions but draws three — the selected
 * tile at 120x120 centred, one 80x80 tile each side (dimmed by distance).
 * The two positions beyond the adjacent tiles are hidden, per the spec: at
 * 240 px there is no room for five side-by-side covers of usable size, and a
 * hidden tile adds nothing the eye can read.
 *
 * Freestanding C11, no allocation. Not host-tested directly (it is display
 * glue); its state machine and art cache are tested via player_state and
 * cover_art.
 */
#ifndef AP510_COVERFLOW_UI_H
#define AP510_COVERFLOW_UI_H

#include <stdint.h>

#include "track_list.h"

/* Initialise the renderer. Resets the player state machine and seeds its
 * scroll position from the encoder, so the device and the mirror agree from
 * the first frame. */
void coverflow_ui_init(void);

/*
 * Draw one frame. Called from render_frame() on the display task once the
 * track list is non-empty. `frame_number` drives the loading spinner phase.
 */
void coverflow_ui_render(uint32_t frame_number);

/*
 * Point the renderer at a track list. Defaults to g_track_list; the display
 * task passes that explicitly at boot. The renderer only reads it.
 */
void coverflow_ui_set_track_list(const track_list_t *list);

#endif
