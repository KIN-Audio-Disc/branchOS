#ifndef AP510_AUDIO_PLAYER_H
#define AP510_AUDIO_PLAYER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AUDIO_PLAYER_SAMPLE_RATE 48000
#define AUDIO_PLAYER_CHANNELS 2
#define AUDIO_PLAYER_BUFFER_FRAMES 256

typedef enum {
    AUDIO_PLAYER_STOPPED,
    AUDIO_PLAYER_PLAYING,
    AUDIO_PLAYER_PAUSED,
} audio_player_state_t;

typedef struct {
    uint32_t duration_ms;
    uint32_t sample_rate;
    uint8_t channels;
} audio_player_info_t;

/* Observational readback of the meter fed by the decode/gain path. A future
 * UI or diagnostic can read these without touching the audio buffers. */
typedef struct {
    float rms_dbfs;
    float peak_l;
    float peak_r;
    float correlation;
    uint32_t frames;
} audio_player_meter_readout_t;

void audio_player_meter_readout(audio_player_meter_readout_t *out);

/* This TU is the single owner of the audio_player_* API in the one image:
 * src/cdc_firmware_adapter.c calls these entry points and defines none of
 * them. The decode loop `audio_player_task()` is bounded to
 * AUDIO_PLAYER_BUFFER_FRAMES per call and is driven once per native (I2S)
 * hand-off through src/system_tasks.c's accessor.
 *
 * With AP510_AUDIO_PLAYER_IMAGE the one image has no FAT volume (its medium
 * is mounted as littlefs): load() resolves the path through the boot-bound
 * /audio.index and streams the asset with the store's one-page buffer. The
 * non-image build keeps its FatFs client unchanged; a host test builds both
 * backends in one TU with AP510_AUDIO_PLAYER_HOST_DUAL so one CTest row proves
 * both. No file bytes are fabricated. */

typedef enum {
    AUDIO_PLAYER_OK = 0,
    AUDIO_PLAYER_ERR_ARG,     /* NULL path, or no store where one is required */
    AUDIO_PLAYER_ERR_PATH,    /* not `audio/<64 hex>.<ext>` (ADR 0007 §2 ext set), or a different
                                 manifest path */
    AUDIO_PLAYER_ERR_UNKNOWN, /* the manifest does not name the parsed id */
    AUDIO_PLAYER_ERR_NOENT,   /* the manifest names a file the image lacks */
    AUDIO_PLAYER_ERR_SIZE,    /* the file is not the size the manifest declared */
    AUDIO_PLAYER_ERR_INDEX,   /* the manifest itself is absent or not the pinned format */
    AUDIO_PLAYER_ERR_READ     /* a stream or lib-mp3 read refused the bytes */
} audio_player_status_t;

/* Named status of the last load() attempt, printed by that attempt too. */
const char *audio_player_status_name(audio_player_status_t status);
audio_player_status_t audio_player_last_status(void);
void audio_player_init(void);
bool audio_player_load(const char *path);
bool audio_player_play(void);
void audio_player_stop(void);
void audio_player_pause(void);
void audio_player_resume(void);
bool audio_player_seek(uint32_t position_ms);
audio_player_state_t audio_player_state(void);
bool audio_player_info(audio_player_info_t *info);
void audio_player_set_volume(int32_t db_q8);
uint32_t audio_player_position_ms(void);
void audio_player_task(void);

/*
 * Normalize a decoded PCM block to interleaved stereo for the codec backend.
 * `in` holds `frames` interleaved frames of `channels` channels (1 = mono,
 * 2 = stereo). `out` receives the same `frames` as interleaved STEREO frames
 * (2 * frames int16_t samples): mono is upmixed so L == R, stereo is copied
 * unchanged. Returns the number of stereo frames written (always `frames`).
 * `out` must hold at least 2 * frames samples. Pure, deterministic, no
 * allocation.
 */
size_t audio_player_prepare_stereo(const int16_t *in, size_t frames, uint8_t channels,
                                   int16_t *out);

/*
 * Bind the codec backend for the decode→write output path.
 * `backend` is an opaque pointer to an aic3204_backend_t; the player
 * casts it internally. Pass NULL to unbind. Must be called before
 * audio_player_play().
 */
void audio_player_bind_codec(const void *backend);

/*
 * Bind the boot-validated asset store to this decoder. In the image this is
 * called from system_tasks_start() before the CDC owner initialises the
 * player; `NULL` leaves a named refusal instead of falling back to a guessed
 * path. In the dual host build it selects the littlefs backend; leaving it
 * unbound keeps the original FatFs tests on their unchanged path.
 * `store` is borrowed and must outlive every load/read.
 */
#if defined(AP510_AUDIO_PLAYER_IMAGE) || defined(AP510_AUDIO_PLAYER_HOST_DUAL)
struct kin_asset_store; /* borrowed; defined by asset_store.h */
void audio_player_bind_asset_store(const struct kin_asset_store *store);
#endif

#endif
