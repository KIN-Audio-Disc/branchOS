#ifndef AP510_AUDIO_PLAYER_H
#define AP510_AUDIO_PLAYER_H

#include <stdbool.h>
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
 * Bind the codec backend for the decode→write output path.
 * `backend` is an opaque pointer to an aic3204_backend_t; the player
 * casts it internally. Pass NULL to unbind. Must be called before
 * audio_player_play().
 */
void audio_player_bind_codec(const void *backend);

#endif
