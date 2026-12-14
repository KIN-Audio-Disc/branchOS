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

/* This TU is the single owner of the audio_player_* API in the one image:
 * src/cdc_firmware_adapter.c calls these entry points and defines none of
 * them. The decode loop `audio_player_task()` is bounded to
 * AUDIO_PLAYER_BUFFER_FRAMES per call and is driven once per native (I2S)
 * hand-off through src/system_tasks.c's accessor.
 *
 * With AP510_AUDIO_PLAYER_IMAGE the one image has no FAT volume (its medium
 * is mounted as littlefs), so load() is a named refusal until the audio
 * manifest is bound to this decoder. The dr_mp3 loop and codec output path
 * are still compiled and owned here; no file bytes are fabricated. */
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

#endif
