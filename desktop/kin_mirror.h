/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KIN Sync — KDP v2 Mirror tab (raylib).
 *
 * The second KDP v2 endpoint (docs/KDP_V2.md, docs/GYRFALCON.md): replays
 * v2 chunk streams from tests/fixtures/kdp_v2/ (or a dropped file) through
 * the freestanding client runtime (kdp_v2_client_t) and draws the presented
 * 240x240 RGB565 canvas at 1.6x with the round mask applied (inscribed
 * circle, the compositor rule of docs/GYRFALCON.md §3 layer 3 — alpha is
 * zeroed outside the circle so the masked corners show the tab background).
 *
 * The tab owns:
 *   * fixture discovery ($KDP_FIXTURES_DIR or tests/fixtures/kdp_v2)
 *   * 30 Hz playback pacing matching the wire's frame cadence
 *   * a virtual input surface (encoder wheel + button) driving the client's
 *     uplink encoder, plus a readout of the device's INPUT_STATE echo
 *   * the live BLE bridge source (kin_live), diagnostics-only until the
 *     bridge is updated for the v2 6-byte header
 *
 * The renderer itself is in kdp_v2_client.c (freestanding, Gyrfalcon
 * semantics); this file only uploads pixels and draws UI.
 */
#ifndef KIN_MIRROR_H
#define KIN_MIRROR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "raylib.h"

#include "kdp_v2_client.h"
#include "kin_live.h"

#ifdef __cplusplus
extern "C" {
#endif

#define KIN_MIRROR_FIXTURES_MAX 128
#define KIN_MIRROR_FIXTURE_NAME_MAX 512

/* All tab state, meant to be one static allocation in the app. */
typedef struct {
    kdp_v2_client_t client;
    kin_live_t live;

    /* Fixture list. */
    char fixtures_dir[1024];
    char fixtures[KIN_MIRROR_FIXTURES_MAX][KIN_MIRROR_FIXTURE_NAME_MAX];
    int fixture_count;
    int fixture_sel;
    int fixture_scroll;

    /* Loaded fixture bytes (container: u16 LE length + chunk records). */
    bool loaded;
    bool playing;
    unsigned char *data;
    size_t data_len;
    size_t data_off;
    char error[256];

    /* 30 Hz playback pacing (wire cadence). */
    double last_step_time;
    bool pace_initialised;

    /* Canvas texture (round-masked RGBA). */
    Texture2D tex;
    bool tex_valid;
    bool tex_needs_update;

    /* Live bridge source. */
    bool live_started;
    int live_fed_total;

    /* Virtual input state. */
    int encoder_pos;
    bool btn_down;
    double btn_down_time;
    char uplink_log[768]; /* last ENC_STATE / BTN_EVENT / RESYNC payload hex */
} kin_mirror_tab_t;

/* Reset the tab and load fixture list. Call once before first use. */
void kin_mirror_tab_init(kin_mirror_tab_t *tab);

/* Per-frame update: input handling, live drain, playback pacing. Call every
 * frame while the Mirror tab is active. */
void kin_mirror_tab_update(kin_mirror_tab_t *tab);

/* Draw the whole tab. Call inside BeginDrawing/EndDrawing. */
void kin_mirror_tab_draw(kin_mirror_tab_t *tab);

/* Release textures / the live bridge / fixture memory. */
void kin_mirror_tab_cleanup(kin_mirror_tab_t *tab);

#ifdef __cplusplus
}
#endif

#endif /* KIN_MIRROR_H */
