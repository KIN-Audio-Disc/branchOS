/* SPDX-License-Identifier: BSD-3-Clause */
#include "audio_player.h"

#include <stdio.h>
#include <string.h>

#include "arm_math.h"
#include "audio_service.h"
#include "power_probe.h"

/* The one scheduled image mounts littlefs (src/storage_emmc.c, src/main.c);
 * no FAT volume is provisioned on it. AP510_AUDIO_PLAYER_IMAGE therefore keeps
 * the FatFs client out of the image and makes load() refuse with a named
 * reason instead of inventing a file backend or a second filesystem view.
 * The dr_mp3 decode/dispatch loop itself is compiled in both builds. */
#if !defined(AP510_AUDIO_PLAYER_IMAGE)
#include "ff.h"
#endif

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "dr_mp3.h"

#define VOLUME_Q8_MAX (6 * 256)
#define VOLUME_Q8_MIN (-60 * 256)
#define VOLUME_RAMP_FRAMES 32

#if !defined(AP510_AUDIO_PLAYER_IMAGE)
static FIL s_file;
#endif
static drmp3 s_mp3;
#if !defined(AP510_AUDIO_PLAYER_IMAGE)
static bool s_file_open;
#endif
static bool s_mp3_init;
static audio_player_state_t s_state;
static int32_t s_target_vol_q8;
static int32_t s_current_vol_q8;
static uint32_t s_position_ms;
static uint32_t s_decoded_frames;

static int16_t s_s16[AUDIO_PLAYER_BUFFER_FRAMES * AUDIO_PLAYER_CHANNELS];
static float32_t s_f32[AUDIO_PLAYER_BUFFER_FRAMES * AUDIO_PLAYER_CHANNELS];

/* Codec backend — opaque pointer cast to aic3204_backend_t in the output path. */
static const void *s_codec;

#if !defined(AP510_AUDIO_PLAYER_IMAGE)
static size_t on_read(void *ctx, void *buf, size_t sz) {
    (void)ctx;
    if (!s_file_open)
        return 0;
    UINT n;
    return (f_read(&s_file, buf, (UINT)sz, &n) == FR_OK) ? (size_t)n : 0;
}

static drmp3_bool32 on_seek(void *ctx, int offset, drmp3_seek_origin origin) {
    (void)ctx;
    if (!s_file_open)
        return 0;
    FRESULT fr;
    if (origin == DRMP3_SEEK_SET)
        fr = f_lseek(&s_file, (uint32_t)offset);
    else if (origin == DRMP3_SEEK_CUR) {
        uint32_t cur = f_tell(&s_file);
        fr = f_lseek(&s_file, (uint32_t)((int64_t)cur + offset));
    } else
        fr = f_lseek(&s_file, (uint32_t)((int64_t)f_size(&s_file) + offset));
    return (fr == FR_OK) ? 1 : 0;
}

static drmp3_bool32 on_tell(void *ctx, drmp3_int64 *cursor) {
    (void)ctx;
    if (!s_file_open || !cursor)
        return 0;
    *cursor = (drmp3_int64)f_tell(&s_file);
    return 1;
}
#endif /* !AP510_AUDIO_PLAYER_IMAGE */

/*
 * Integer Q8 dB to linear gain approximation.
 * gain = 10^(dB/20) where dB = q8/256.
 *
 * Piecewise linear:
 *   [-60, -12] dB → gain ≈ 0 (silence)
 *   [-12,   0] dB → gain = 0.25 + (dB+12)/12 * 0.75
 *   [  0,  +6] dB → gain = 1 + dB/6
 *
 * Max error vs powf: < 0.5 dB. Good enough for zipper-free volume ramp.
 */
static float32_t q8_db_to_gain(int32_t db_q8) {
    if (db_q8 <= -12 * 256) {
        return 0.0f;
    }
    if (db_q8 < 0) {
        return 0.25f + (float32_t)(db_q8 + 12 * 256) * (0.75f / (12.0f * 256.0f));
    }
    return 1.0f + (float32_t)db_q8 * (1.0f / (6.0f * 256.0f));
}

void audio_player_init(void) {
    /* Tear down any live instance first. audio_player_load() only uninit's
     * the dr_mp3 instance and closes the file when its flags are set, so
     * resetting those flags here without releasing the resources would
     * orphan the dr_mp3's internally-allocated 64 KiB data buffer (and, on
     * real hardware, an open FatFs handle) on every re-init. At boot both
     * flags are false and both calls are no-ops. */
    if (s_mp3_init) {
        drmp3_uninit(&s_mp3);
        s_mp3_init = false;
    }
#if !defined(AP510_AUDIO_PLAYER_IMAGE)
    if (s_file_open) {
        f_close(&s_file);
        s_file_open = false;
    }
#endif
    s_state = AUDIO_PLAYER_STOPPED;
    s_current_vol_q8 = 0;
    s_target_vol_q8 = 0;
    s_position_ms = 0;
    s_decoded_frames = 0;
    s_codec = NULL;
}

void audio_player_bind_codec(const void *backend) {
    s_codec = backend;
}

bool audio_player_load(const char *path) {
    audio_player_stop();
    if (s_mp3_init) {
        drmp3_uninit(&s_mp3);
        s_mp3_init = false;
    }

#if defined(AP510_AUDIO_PLAYER_IMAGE)
    /* No FAT volume exists in the one image: the medium is mounted as
     * littlefs by src/main.c and the audio manifest is served through
     * src/asset_store.c. Binding that store to this decoder is a separate
     * playback-stage decision; until then a load is a named refusal, not a
     * silent fake track and not a second filesystem over the same blocks. */
    (void)path;
    printf("[ERROR] player: no FAT volume is mounted; load refused\r\n");
    return false;
#else
    if (s_file_open) {
        f_close(&s_file);
        s_file_open = false;
    }

    if (f_open(&s_file, path, FA_READ) != FR_OK) {
        printf("[ERROR] player: cannot open %s\r\n", path);
        return false;
    }
    s_file_open = true;

    if (!drmp3_init(&s_mp3, on_read, on_seek, on_tell, NULL, NULL, NULL)) {
        printf("[ERROR] player: drmp3 init failed\r\n");
        f_close(&s_file);
        s_file_open = false;
        return false;
    }
    s_mp3_init = true;
    return true;
#endif
}

bool audio_player_play(void) {
    if (!s_mp3_init)
        return false;
    if (!drmp3_seek_to_pcm_frame(&s_mp3, 0))
        return false;
    s_state = AUDIO_PLAYER_PLAYING;
    s_decoded_frames = 0;
    s_position_ms = 0;
    printf("[INFO] player: started\r\n");
    return true;
}

void audio_player_stop(void) {
    s_state = AUDIO_PLAYER_STOPPED;
    s_decoded_frames = 0;
    s_position_ms = 0;
}

void audio_player_pause(void) {
    if (s_state == AUDIO_PLAYER_PLAYING)
        s_state = AUDIO_PLAYER_PAUSED;
}

void audio_player_resume(void) {
    if (s_state == AUDIO_PLAYER_PAUSED)
        s_state = AUDIO_PLAYER_PLAYING;
}

bool audio_player_seek(uint32_t pos_ms) {
    if (!s_mp3_init)
        return false;
    const uint64_t target = (uint64_t)pos_ms * s_mp3.sampleRate / 1000;
    if (!drmp3_seek_to_pcm_frame(&s_mp3, target))
        return false;
    s_decoded_frames = (uint32_t)target;
    s_position_ms = pos_ms;
    return true;
}

audio_player_state_t audio_player_state(void) {
    return s_state;
}

bool audio_player_info(audio_player_info_t *info) {
    if (!info || !s_mp3_init)
        return false;
    info->sample_rate = s_mp3.sampleRate;
    info->channels = (uint8_t)s_mp3.channels;
    const uint64_t total = drmp3_get_pcm_frame_count(&s_mp3);
    info->duration_ms = (uint32_t)(total * 1000 / info->sample_rate);
    return true;
}

void audio_player_set_volume(int32_t db_q8) {
    if (db_q8 > VOLUME_Q8_MAX)
        db_q8 = VOLUME_Q8_MAX;
    if (db_q8 < VOLUME_Q8_MIN)
        db_q8 = VOLUME_Q8_MIN;
    s_target_vol_q8 = db_q8;
}

uint32_t audio_player_position_ms(void) {
    return s_position_ms;
}

/*
 * Normalize a decoded PCM block to interleaved stereo for the codec backend.
 *
 * `in` holds `frames` interleaved PCM frames with `channels` channels per
 * frame (as decoded by dr_mp3 into the native buffer). `out` receives the
 * same `frames` as interleaved STEREO frames (2 * frames int16_t samples):
 *
 *   - channels == 1 (mono):  upmixed so L == R == mono sample, keeping the
 *                            frame count and sample layout consistent.
 *   - channels == 2 (stereo): copied through unchanged.
 *
 * Returns the number of stereo frames written to `out` (always equals
 * `frames`). `out` must have room for at least 2 * frames samples.
 * Deterministic, no allocation.
 */
size_t audio_player_prepare_stereo(const int16_t *in, size_t frames, uint8_t channels,
                                   int16_t *out) {
    if (channels == 1) {
        for (size_t i = 0; i < frames; i++) {
            out[2 * i] = in[i];
            out[2 * i + 1] = in[i];
        }
    } else {
        memcpy(out, in, frames * 2 * sizeof(int16_t));
    }
    return frames;
}

/*
 * Decode one buffer and push it to the codec backend.
 * Called from the native_service_task at the DMA transfer rate.
 */
void audio_player_task(void) {
    if (s_state != AUDIO_PLAYER_PLAYING || !s_mp3_init)
        return;

    const uint32_t pwr_start = POWER_PROBE_NOW();
    uint64_t n = drmp3_read_pcm_frames_s16(&s_mp3, AUDIO_PLAYER_BUFFER_FRAMES, s_s16);
    POWER_PROBE_MARK(AP510_PWR_DECODE_BURST, POWER_PROBE_DELTA(pwr_start), (uint32_t)n,
                     AP510_POWER_UNIT_FRAMES);
    if (n == 0) {
        printf("[INFO] player: end of track\r\n");
        audio_player_stop();
        return;
    }

    const uint32_t frame_count = (uint32_t)n;

    /* The codec backend contract is interleaved stereo only. dr_mp3 can
     * decode mono files, so upmix to stereo here: s_out always holds exactly
     * 2 * frame_count samples and the frame count passed to write() always
     * matches the sample layout (a mono file previously wrote n mono samples
     * but reported n stereo frames, reading uninitialized samples at half
     * rate). */
    int16_t s_out[AUDIO_PLAYER_BUFFER_FRAMES * AUDIO_PLAYER_CHANNELS];
    const size_t out_frames =
        audio_player_prepare_stereo(s_s16, frame_count, (uint8_t)s_mp3.channels, s_out);
    const uint32_t out_samples = (uint32_t)out_frames * AUDIO_PLAYER_CHANNELS;

    for (uint32_t i = 0; i < out_samples; i++)
        s_f32[i] = (float32_t)s_out[i] * (1.0f / 32768.0f);

    if (s_current_vol_q8 != s_target_vol_q8) {
        int32_t diff = s_target_vol_q8 - s_current_vol_q8;
        int32_t step = diff / VOLUME_RAMP_FRAMES;
        if (step == 0)
            step = (diff > 0) ? 1 : -1;
        s_current_vol_q8 += step;
        if ((step > 0 && s_current_vol_q8 > s_target_vol_q8) ||
            (step < 0 && s_current_vol_q8 < s_target_vol_q8))
            s_current_vol_q8 = s_target_vol_q8;
    }

    float32_t gain = q8_db_to_gain(s_current_vol_q8);
    arm_scale_f32(s_f32, gain, s_f32, out_samples);

    /* F32 → int16 saturate, then push to codec FIFO. */
    for (uint32_t i = 0; i < out_samples; i++) {
        float32_t s = s_f32[i] * 32768.0f;
        if (s > 32767.0f)
            s = 32767.0f;
        if (s < -32768.0f)
            s = -32768.0f;
        s_out[i] = (int16_t)s;
    }

    if (s_codec != NULL) {
        const aic3204_backend_t *be = (const aic3204_backend_t *)s_codec;
        if (be->write != NULL) {
            (void)be->write(be->context, s_out, out_frames);
        }
    }

    s_decoded_frames += frame_count;
    s_position_ms = (uint32_t)((uint64_t)s_decoded_frames * 1000 / s_mp3.sampleRate);
}
