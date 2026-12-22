/* SPDX-License-Identifier: BSD-3-Clause */
#include "audio_player.h"

#include <stdio.h>
#include <string.h>

#include "arm_math.h"
#include "audio_service.h"
#include "dsp_engine.h"
#include "power_probe.h"

/* The one scheduled image mounts littlefs (src/storage_emmc.c, src/main.c);
 * no FAT volume is provisioned on it. AP510_AUDIO_PLAYER_IMAGE therefore keeps
 * the FatFs client out of the image and serves dr_mp3 from the boot-bound
 * /audio.index store instead of inventing a second filesystem view. The dual
 * host build links BOTH backends into one test executable (one CTest row)
 * without changing either backend's source or the non-image build.
 * The dr_mp3 decode/dispatch loop itself is compiled in all three builds. */
#if defined(AP510_AUDIO_PLAYER_IMAGE) || defined(AP510_AUDIO_PLAYER_HOST_DUAL)
#define AUDIO_PLAYER_HAS_ASSET_BACKEND 1
#include "asset_store.h"
#endif
#if !defined(AP510_AUDIO_PLAYER_IMAGE) || defined(AP510_AUDIO_PLAYER_HOST_DUAL)
#define AUDIO_PLAYER_HAS_FATFS_BACKEND 1
#include "ff.h"
#endif

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "dr_mp3.h"

#define VOLUME_Q8_MAX (6 * 256)
#define VOLUME_Q8_MIN (-60 * 256)
#define VOLUME_RAMP_FRAMES 32

#if defined(AUDIO_PLAYER_HAS_FATFS_BACKEND)
static FIL s_file;
static bool s_file_open;
#endif
#if defined(AUDIO_PLAYER_HAS_ASSET_BACKEND)
/* The store is boot-owned; this is only the borrowed pointer and the one
 * reader `system_tasks_audio_decode()` feeds every I2S hand-off. */
static const kin_asset_store_t *s_store;
static kin_asset_t s_asset;
static kin_asset_reader_t s_reader;
static bool s_asset_open;
#if defined(AP510_AUDIO_PLAYER_IMAGE) && !defined(AP510_AUDIO_PLAYER_HOST_DUAL)
static bool s_use_asset = true;
#else
static bool s_use_asset;
#endif
#endif
static drmp3 s_mp3;
static bool s_mp3_init;
static audio_player_status_t s_status = AUDIO_PLAYER_OK;
static audio_player_state_t s_state;
static int32_t s_target_vol_q8;
static int32_t s_current_vol_q8;
static uint32_t s_position_ms;
static uint32_t s_decoded_frames;

static int16_t s_s16[AUDIO_PLAYER_BUFFER_FRAMES * AUDIO_PLAYER_CHANNELS];
static float32_t s_f32[AUDIO_PLAYER_BUFFER_FRAMES * AUDIO_PLAYER_CHANNELS];
/* Meter is observational: it reads the post-gain f32 block and never writes
 * s_f32, s_out or the codec FIFO. State is fixed-size and caller-owned by
 * this TU; the facade getters are exposed through audio_player_meter_readout. */
static dsp_engine_meter_t s_meter;

/* Codec backend — opaque pointer cast to aic3204_backend_t in the output path. */
static const void *s_codec;

const char *audio_player_status_name(audio_player_status_t status) {
    switch (status) {
    case AUDIO_PLAYER_OK:
        return "AUDIO_PLAYER_OK";
    case AUDIO_PLAYER_ERR_ARG:
        return "AUDIO_PLAYER_ERR_ARG";
    case AUDIO_PLAYER_ERR_PATH:
        return "AUDIO_PLAYER_ERR_PATH";
    case AUDIO_PLAYER_ERR_UNKNOWN:
        return "AUDIO_PLAYER_ERR_UNKNOWN";
    case AUDIO_PLAYER_ERR_NOENT:
        return "AUDIO_PLAYER_ERR_NOENT";
    case AUDIO_PLAYER_ERR_SIZE:
        return "AUDIO_PLAYER_ERR_SIZE";
    case AUDIO_PLAYER_ERR_INDEX:
        return "AUDIO_PLAYER_ERR_INDEX";
    case AUDIO_PLAYER_ERR_READ:
        return "AUDIO_PLAYER_ERR_READ";
    }
    return "AUDIO_PLAYER_ERR_ARG";
}

audio_player_status_t audio_player_last_status(void) {
    return s_status;
}

#if defined(AUDIO_PLAYER_HAS_FATFS_BACKEND)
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
#endif /* AUDIO_PLAYER_HAS_FATFS_BACKEND */

#if defined(AUDIO_PLAYER_HAS_ASSET_BACKEND)
/* `audio/<64 lowercase hex>.<ext>` is the provisioner's key; AUDIO.md §4 says
 * the id is the first four digest bytes, big-endian. The extension set is
 * ADR 0007 §2's codec map (mp3, wav, flac, aac, opus, ogg, m4a); the manifest,
 * not a guess about the file order, decides which asset that id names, and the
 * whole path is compared again after the lookup so an id collision or a
 * different extension cannot play another asset. No hashing on the device. */
static bool asset_ext_allowed(const char *ext) {
    static const char *const exts[] = {"mp3", "wav", "flac", "aac", "opus", "ogg", "m4a"};
    uint32_t i;
    for (i = 0u; i < (uint32_t)(sizeof(exts) / sizeof(exts[0])); i++) {
        if (strcmp(ext, exts[i]) == 0) {
            return true;
        }
    }
    return false;
}

static bool asset_id_from_path(const char *path, uint32_t *out_id) {
    static const char hex[] = "0123456789abcdef";
    uint32_t id = 0u;
    uint32_t i;
    uint32_t digit;
    uint32_t len;

    if (path == NULL || out_id == NULL ||
        strncmp(path, KIN_ASSET_DIR_PREFIX, sizeof(KIN_ASSET_DIR_PREFIX) - 1u) != 0) {
        return false;
    }
    len = (uint32_t)strlen(path);
    if (len < sizeof(KIN_ASSET_DIR_PREFIX) - 1u + 64u + 1u + 1u || len >= KIN_ASSET_PATH_MAX) {
        return false; /* too short, or past the 76-byte path bound */
    }
    for (i = 0u; i < 64u; i++) {
        const char c = path[sizeof(KIN_ASSET_DIR_PREFIX) - 1u + i];
        digit = 0u;
        while (hex[digit] != '\0' && hex[digit] != c) {
            digit++;
        }
        if (digit == 16u) {
            return false; /* not 64 lowercase hex digits */
        }
        if (i < 8u) {
            id = (id << 4) | digit;
        }
    }
    if (path[sizeof(KIN_ASSET_DIR_PREFIX) - 1u + 64u] != '.') {
        return false;
    }
    if (!asset_ext_allowed(path + sizeof(KIN_ASSET_DIR_PREFIX) - 1u + 64u + 1u)) {
        return false;
    }
    *out_id = id;
    return true;
}

static audio_player_status_t asset_status_from(int status) {
    switch (status) {
    case KIN_ASSET_OK:
        return AUDIO_PLAYER_OK;
    case KIN_ASSET_ERR_UNKNOWN:
    case KIN_ASSET_ERR_ID_ZERO:
        return AUDIO_PLAYER_ERR_UNKNOWN;
    case KIN_ASSET_ERR_NOENT:
        return AUDIO_PLAYER_ERR_NOENT;
    case KIN_ASSET_ERR_SIZE:
        return AUDIO_PLAYER_ERR_SIZE;
    case KIN_ASSET_ERR_NO_INDEX:
    case KIN_ASSET_ERR_INDEX:
        return AUDIO_PLAYER_ERR_INDEX;
    default:
        return AUDIO_PLAYER_ERR_READ;
    }
}

/* dr_mp3's three callbacks over the store's exact-read reader. The reader's
 * public littlefs offset is the tell/seek authority; the store buffer stays
 * one device page, so dr_mp3's own input buffer is never a whole MP3. */
static size_t asset_on_read(void *ctx, void *buf, size_t sz) {
    uint32_t want;
    uint32_t left;

    (void)ctx;
    if (!s_asset_open || s_store == NULL || buf == NULL) {
        return 0;
    }
    left = s_reader.stream.size - s_reader.stream.pos;
    if (left == 0u || sz == 0u) {
        return 0;
    }
    want = (sz < (size_t)left) ? (uint32_t)sz : left;
    if (kin_asset_read(s_store, &s_reader, (uint8_t *)buf, want) != KIN_ASSET_OK) {
        s_status = AUDIO_PLAYER_ERR_READ;
        return 0;
    }
    return (size_t)want;
}

static drmp3_bool32 asset_on_seek(void *ctx, int offset, drmp3_seek_origin origin) {
    int64_t base;
    int64_t target;

    (void)ctx;
    if (!s_asset_open || s_store == NULL || s_store->fs == NULL) {
        return 0;
    }
    base = (origin == DRMP3_SEEK_SET) ? 0 : (int64_t)s_reader.stream.pos;
    if (origin == DRMP3_SEEK_END) {
        base = (int64_t)s_asset.size;
    }
    target = base + (int64_t)offset;
    if (target < 0 || target > (int64_t)s_asset.size) {
        return 0;
    }
    if (kin_lfs_stream_seek(s_store->fs, &s_reader.stream, (uint32_t)target) != KIN_LFS_OK) {
        s_status = AUDIO_PLAYER_ERR_READ;
        return 0;
    }
    return 1;
}

static drmp3_bool32 asset_on_tell(void *ctx, drmp3_int64 *cursor) {
    (void)ctx;
    if (!s_asset_open || cursor == NULL) {
        return 0;
    }
    *cursor = (drmp3_int64)s_reader.stream.pos;
    return 1;
}

void audio_player_bind_asset_store(const struct kin_asset_store *store) {
    s_store = (const kin_asset_store_t *)store;
#if !defined(AP510_AUDIO_PLAYER_IMAGE) || defined(AP510_AUDIO_PLAYER_HOST_DUAL)
    s_use_asset = (store != NULL);
#endif
}

static bool load_asset(const char *path) {
    uint32_t id;
    int rc;

    if (s_store == NULL) {
        s_status = AUDIO_PLAYER_ERR_ARG;
        printf("[ERROR] player: audio load refused: %s (no boot-bound asset store)\r\n",
               audio_player_status_name(s_status));
        return false;
    }
    if (!asset_id_from_path(path, &id)) {
        s_status = AUDIO_PLAYER_ERR_PATH;
        printf("[ERROR] player: audio load refused: %s (%s)\r\n",
               audio_player_status_name(s_status), (path != NULL) ? path : "NULL");
        return false;
    }
    rc = kin_asset_lookup(s_store, id, &s_asset);
    if (rc != KIN_ASSET_OK) {
        s_status = asset_status_from(rc);
        printf("[ERROR] player: audio load refused: %s (%s: %s)\r\n",
               audio_player_status_name(s_status), kin_asset_status_name(rc), path);
        return false;
    }
    if (strcmp(s_asset.path, path) != 0) {
        s_status = AUDIO_PLAYER_ERR_PATH;
        printf("[ERROR] player: audio load refused: %s (manifest names \"%s\")\r\n",
               audio_player_status_name(s_status), s_asset.path);
        return false;
    }
    rc = kin_asset_read_begin(s_store, &s_asset, &s_reader);
    if (rc != KIN_ASSET_OK) {
        s_status = asset_status_from(rc);
        printf("[ERROR] player: audio load refused: %s (%s: %s)\r\n",
               audio_player_status_name(s_status), kin_asset_status_name(rc), path);
        return false;
    }
    s_asset_open = true;
    if (!drmp3_init(&s_mp3, asset_on_read, asset_on_seek, asset_on_tell, NULL, NULL, NULL)) {
        s_status = AUDIO_PLAYER_ERR_READ;
        printf("[ERROR] player: audio load refused: %s (drmp3: %s)\r\n",
               audio_player_status_name(s_status), path);
        kin_asset_read_end(s_store, &s_reader);
        s_asset_open = false;
        return false;
    }
    s_mp3_init = true;
    s_status = AUDIO_PLAYER_OK;
    return true;
}
#endif /* AUDIO_PLAYER_HAS_ASSET_BACKEND */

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
     * the dr_mp3 instance and closes the handle when its flags are set, so
     * resetting those flags here without releasing the resources would
     * orphan the dr_mp3's internally-allocated 64 KiB data buffer and an open
     * reader on every re-init. At boot both flags are false and the calls are
     * no-ops. The borrowed store binding survives init: boot binds before
     * cdc_firmware_adapter_init() calls this. */
    if (s_mp3_init) {
        drmp3_uninit(&s_mp3);
        s_mp3_init = false;
    }
#if defined(AUDIO_PLAYER_HAS_ASSET_BACKEND)
    if (s_asset_open) {
        kin_asset_read_end(s_store, &s_reader);
        s_asset_open = false;
    }
#endif
#if defined(AUDIO_PLAYER_HAS_FATFS_BACKEND)
    if (s_file_open) {
        f_close(&s_file);
        s_file_open = false;
    }
#endif
    s_status = AUDIO_PLAYER_OK;
    s_state = AUDIO_PLAYER_STOPPED;
    s_current_vol_q8 = 0;
    s_target_vol_q8 = 0;
    s_position_ms = 0;
    s_decoded_frames = 0;
    s_codec = NULL;
    dsp_engine_meter_reset(&s_meter);
}

void audio_player_meter_readout(audio_player_meter_readout_t *out) {
    if (out == NULL) {
        return;
    }
    out->rms_dbfs = dsp_engine_meter_rms_dbfs(&s_meter);
    out->peak_l = dsp_engine_meter_peak_l(&s_meter);
    out->peak_r = dsp_engine_meter_peak_r(&s_meter);
    out->correlation = dsp_engine_meter_correlation(&s_meter);
    out->frames = s_meter.frames;
}

void audio_player_bind_codec(const void *backend) {
    s_codec = backend;
}

#if defined(AUDIO_PLAYER_HAS_FATFS_BACKEND)
static bool load_fat(const char *path) {
    if (f_open(&s_file, path, FA_READ) != FR_OK) {
        s_status = AUDIO_PLAYER_ERR_NOENT;
        printf("[ERROR] player: audio load refused: %s (cannot open %s)\r\n",
               audio_player_status_name(s_status), path);
        return false;
    }
    s_file_open = true;

    if (!drmp3_init(&s_mp3, on_read, on_seek, on_tell, NULL, NULL, NULL)) {
        s_status = AUDIO_PLAYER_ERR_READ;
        printf("[ERROR] player: audio load refused: %s (drmp3 init: %s)\r\n",
               audio_player_status_name(s_status), path);
        f_close(&s_file);
        s_file_open = false;
        return false;
    }
    s_mp3_init = true;
    s_status = AUDIO_PLAYER_OK;
    return true;
}
#endif /* AUDIO_PLAYER_HAS_FATFS_BACKEND */

bool audio_player_load(const char *path) {
    audio_player_stop();
    if (s_mp3_init) {
        drmp3_uninit(&s_mp3);
        s_mp3_init = false;
    }
#if defined(AUDIO_PLAYER_HAS_ASSET_BACKEND)
    if (s_asset_open) {
        kin_asset_read_end(s_store, &s_reader);
        s_asset_open = false;
    }
#endif
#if defined(AUDIO_PLAYER_HAS_FATFS_BACKEND)
    if (s_file_open) {
        f_close(&s_file);
        s_file_open = false;
    }
#endif
    s_status = AUDIO_PLAYER_OK;

#if defined(AUDIO_PLAYER_HAS_ASSET_BACKEND)
    if (s_use_asset) {
        return load_asset(path);
    }
#endif
#if defined(AUDIO_PLAYER_HAS_FATFS_BACKEND)
    return load_fat(path);
#else
    s_status = AUDIO_PLAYER_ERR_ARG;
    printf("[ERROR] player: audio load refused: %s (no backend bound)\r\n",
           audio_player_status_name(s_status));
    return false;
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
    /* The engine facade owns the gain primitive; the backend is a build-time
     * choice. It takes FRAMES, not samples: s_f32 is interleaved stereo. */
    dsp_engine_gain_stereo_f32(s_f32, (uint32_t)out_frames, gain);

    /* The very block that feeds the mix/conversion path is observed here,
     * after gain. Pushing cannot alter output bytes: meter_push reads only.
     * A bounded buffer is 256 frames, exactly DSP_ENGINE_METER_MAX_FRAMES. */
    (void)dsp_engine_meter_push(&s_meter, s_f32, (uint32_t)out_frames);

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
