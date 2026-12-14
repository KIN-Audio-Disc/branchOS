/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * cdc_firmware_adapter.c — the firmware backends of src/cdc_protocol.c.
 *
 * The CDC LINE PROTOCOL and its TinyUSB CDC transport are unchanged: this file
 * only supplies the symbols cdc_protocol.c declares at its own boundary
 * (tests/host/stubs/cdc_mixtape_stubs.c is the host analogue). Every reply byte
 * still comes from src/cdc_protocol.c and docs/CDC_PROTOCOL.md.
 *
 * Integration stage 1 binds only backends that exist in this image:
 *
 *   - STORAGE answers from the one eMMC partition geometry (usb_medium.c), the
 *     same derivation the LUN and the boot mount use. There is no second FAT
 *     driver competing for the card.
 *   - STATUS/Pause/Stop/Volume keep the transport-side player state. There is
 *     no MP3 decoder or I2S/codec binding in this stage (the four image-symbol
 *     gaps stay recorded), so a PLAY command cannot start audio; it is answered
 *     with the protocol's own OK and the state stays STOPPED.
 *   - MIXTAPE-* reports the protocol's ERR_IO / "not found" statuses: no
 *     mixtape persistence vtable has a board binding yet. No fake store and
 *     no invented reply is added.
 *
 * No allocation, no task, no timer and no vendored source is touched.
 */
#include "cdc_firmware_adapter.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "audio_player.h"
#include "cdc_protocol.h"
#include "mixtape.h"
#include "usb_medium.h"

#define VOLUME_Q8_MIN (-60 * 256)
#define VOLUME_Q8_MAX (6 * 256)

static audio_player_state_t s_play_state;
static int32_t s_volume_q8;

void cdc_firmware_adapter_init(void) {
    s_play_state = AUDIO_PLAYER_STOPPED;
    s_volume_q8 = 0;
    cdc_protocol_init();
}

/* ---- audio_player.h surface (transport-side state only) ---------------- */

void audio_player_init(void) {
    s_play_state = AUDIO_PLAYER_STOPPED;
    s_volume_q8 = 0;
}

bool audio_player_load(const char *path) {
    (void)path;
    return false; /* no decoder/manifest binding in this image */
}

bool audio_player_play(void) {
    return false; /* no I2S/codec output path: image-symbol gaps stay absent */
}

void audio_player_stop(void) {
    s_play_state = AUDIO_PLAYER_STOPPED;
}

void audio_player_pause(void) {
    s_play_state = AUDIO_PLAYER_PAUSED;
}

void audio_player_resume(void) {
    s_play_state = AUDIO_PLAYER_STOPPED; /* nothing was decoded to resume */
}

bool audio_player_seek(uint32_t position_ms) {
    (void)position_ms;
    return false;
}

audio_player_state_t audio_player_state(void) {
    return s_play_state;
}

bool audio_player_info(audio_player_info_t *info) {
    if (info == NULL) {
        return false;
    }
    memset(info, 0, sizeof(*info));
    info->sample_rate = AUDIO_PLAYER_SAMPLE_RATE;
    info->channels = AUDIO_PLAYER_CHANNELS;
    return true;
}

void audio_player_set_volume(int32_t db_q8) {
    if (db_q8 < VOLUME_Q8_MIN) {
        s_volume_q8 = VOLUME_Q8_MIN;
    } else if (db_q8 > VOLUME_Q8_MAX) {
        s_volume_q8 = VOLUME_Q8_MAX;
    } else {
        s_volume_q8 = db_q8;
    }
}

uint32_t audio_player_position_ms(void) {
    return 0U;
}

/* ---- fs_storage.h surface: the one partition, not a second FAT driver --- */

bool fs_storage_ready(void) {
    usb_medium_geometry_t geom = {0};
    return usb_medium_geometry(&geom) == KIN_EMMC_OK && geom.block_count != 0U;
}

uint64_t fs_storage_total_bytes(void) {
    usb_medium_geometry_t geom = {0};
    if (usb_medium_geometry(&geom) != KIN_EMMC_OK || geom.block_count == 0U) {
        return 0U;
    }
    return (uint64_t)geom.block_count * (uint64_t)geom.block_bytes;
}

uint64_t fs_storage_free_bytes(void) {
    /* The partition is one provisioned image; there is no FAT allocator here
     * to ask, so zero is the honest answer rather than a guess. */
    return 0U;
}

/* ---- app_runtime_* and mixtape_* surfaces: no store bound yet ---------- */

void app_runtime_play_mixtape(uint32_t mixtape_id) {
    printf("[CDC] MIXTAPE-PLAY id=%lu refused: no playback backend in this image\r\n",
           (unsigned long)mixtape_id);
    s_play_state = AUDIO_PLAYER_STOPPED;
}

void app_runtime_stop_mixtape(void) {
    s_play_state = AUDIO_PLAYER_STOPPED;
}

uint32_t mixtape_count(void) {
    return 0U;
}

uint32_t mixtape_id_at(uint32_t index) {
    (void)index;
    return 0U;
}

const mixtape_header_t *mixtape_get(uint32_t id) {
    (void)id;
    return NULL;
}

const mixtape_entry_t *mixtape_entry_get(uint32_t id, uint32_t index) {
    (void)id;
    (void)index;
    return NULL;
}

ap510_mixtape_status_t mixtape_create(const char *name, uint32_t side_duration_ms,
                                      uint32_t *id_out) {
    (void)name;
    (void)side_duration_ms;
    (void)id_out;
    return AP510_MIXTAPE_ERR_IO;
}

ap510_mixtape_status_t mixtape_delete(uint32_t id) {
    (void)id;
    return AP510_MIXTAPE_ERR_IO;
}

ap510_mixtape_status_t mixtape_rename(uint32_t id, const char *name) {
    (void)id;
    (void)name;
    return AP510_MIXTAPE_ERR_IO;
}

ap510_mixtape_status_t mixtape_set_note(uint32_t id, const char *text, uint16_t len) {
    (void)id;
    (void)text;
    (void)len;
    return AP510_MIXTAPE_ERR_IO;
}

ap510_mixtape_status_t mixtape_store_commit(void) {
    return AP510_MIXTAPE_ERR_IO;
}

/* ---- mixtape_sequencer.c surfaces used by MIXTAPE-ENTRY-* -------------- */

ap510_mixtape_status_t mixtape_entry_add(uint32_t id, uint32_t track_id, uint32_t start_ms,
                                         uint32_t end_ms, uint32_t flags, uint32_t *index_out) {
    (void)id;
    (void)track_id;
    (void)start_ms;
    (void)end_ms;
    (void)flags;
    (void)index_out;
    return AP510_MIXTAPE_ERR_IO;
}

ap510_mixtape_status_t mixtape_entry_remove(uint32_t id, uint32_t index) {
    (void)id;
    (void)index;
    return AP510_MIXTAPE_ERR_IO;
}

ap510_mixtape_status_t mixtape_entry_move(uint32_t id, uint32_t from, uint32_t to) {
    (void)id;
    (void)from;
    (void)to;
    return AP510_MIXTAPE_ERR_IO;
}

ap510_mixtape_status_t mixtape_entry_trim(uint32_t id, uint32_t index, uint32_t start_ms,
                                          uint32_t end_ms) {
    (void)id;
    (void)index;
    (void)start_ms;
    (void)end_ms;
    return AP510_MIXTAPE_ERR_IO;
}
