/* SPDX-License-Identifier: BSD-3-Clause */
#include "audio_player.h"

#include <stdio.h>
#include <string.h>

#include "arm_math.h"
#include "audio_service.h"
#include "dsp_engine.h"
#include "lib_mp3.h"
#include "power_probe.h"

/* The one scheduled image mounts littlefs (src/storage_emmc.c, src/main.c);
 * no FAT volume is provisioned on it. AP510_AUDIO_PLAYER_IMAGE therefore keeps
 * the FatFs client out of the image and serves lib-mp3 from the boot-bound
 * /audio.index store instead of inventing a second filesystem view. The dual
 * host build links BOTH backends into one test executable (one CTest row)
 * without changing either backend's source or the non-image build.
 * The lib-mp3 decode/dispatch loop itself is compiled in all three builds.
 *
 * ADR 0005: the MP3 engine is the owned lib-mp3 C ABI (`lib_mp3_*`), not a
 * vendored single-file decoder. The streaming ABI has no seek entry point:
 * seeking reopens the same byte source and decodes/discards to the target. */
#if defined(AP510_AUDIO_PLAYER_IMAGE) || defined(AP510_AUDIO_PLAYER_HOST_DUAL)
#define AUDIO_PLAYER_HAS_ASSET_BACKEND 1
#include "asset_store.h"
#endif
#if !defined(AP510_AUDIO_PLAYER_IMAGE) || defined(AP510_AUDIO_PLAYER_HOST_DUAL)
#define AUDIO_PLAYER_HAS_FATFS_BACKEND 1
#include "ff.h"
#endif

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
/* The decoder instance is the caller-owned 16 KiB blob lib-mp3 documents; it
 * replaces dr_mp3's internally-allocated 64 KiB buffer with static storage. */
static lib_mp3_instance_t s_mp3;
static lib_mp3_info_t s_mp3_info;
static bool s_mp3_init;
static uint32_t s_stream_size;
static audio_player_status_t s_status = AUDIO_PLAYER_OK;
static audio_player_state_t s_state;
static int32_t s_target_vol_q8;
static int32_t s_current_vol_q8;
static uint32_t s_position_ms;
static uint32_t s_decoded_frames;

/* lib-mp3 emits interleaved S16 STEREO frames (mono is upmixed L = R) into
 * this bounded block; s_f32 is the post-gain analytical copy. */
static lib_mp3_stereo_s16_t s_pcm[AUDIO_PLAYER_BUFFER_FRAMES];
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
/* lib-mp3's byte source over FatFs: read up to `capacity` bytes, a short
 * return is allowed and 0 means end of stream. A read refusal leaves the file
 * position where it was and reports AUDIO_PLAYER_ERR_READ. */
static uint32_t fat_mp3_read(void *user, uint8_t *dst, uint32_t capacity) {
    UINT n = 0u;

    (void)user;
    if (!s_file_open || dst == NULL || capacity == 0u) {
        return 0u;
    }
    if (f_read(&s_file, dst, (UINT)capacity, &n) != FR_OK) {
        s_status = AUDIO_PLAYER_ERR_READ;
        return 0u;
    }
    return (uint32_t)n;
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

/* lib-mp3's byte source over the store's exact-read reader. The reader's
 * public littlefs offset is the read position authority; the store buffer
 * stays one device page, so lib-mp3's 4 KiB stage is never a whole MP3. */
static uint32_t asset_mp3_read(void *user, uint8_t *dst, uint32_t capacity) {
    uint32_t left;

    (void)user;
    if (!s_asset_open || s_store == NULL || dst == NULL || capacity == 0u) {
        return 0u;
    }
    left = s_reader.stream.size - s_reader.stream.pos;
    if (left == 0u) {
        return 0u;
    }
    if (capacity > left) {
        capacity = left;
    }
    if (kin_asset_read(s_store, &s_reader, dst, capacity) != KIN_ASSET_OK) {
        s_status = AUDIO_PLAYER_ERR_READ;
        return 0u;
    }
    return capacity;
}

void audio_player_bind_asset_store(const struct kin_asset_store *store) {
    s_store = (const kin_asset_store_t *)store;
#if !defined(AP510_AUDIO_PLAYER_IMAGE) || defined(AP510_AUDIO_PLAYER_HOST_DUAL)
    s_use_asset = (store != NULL);
#endif
}
#endif /* AUDIO_PLAYER_HAS_ASSET_BACKEND */

/* Open the lib-mp3 decoder on the currently selected byte source. The read
 * callback is fixed per backend; `lib_mp3_open` consumes and holds the first
 * frame so `s_mp3_info` (rate, channels, layer) is known before playback. */
static bool open_decoder(void) {
    lib_mp3_info_t info;
    lib_mp3_status_t status;

    info.sample_rate = 0u;
    info.bitrate_kbps = 0u;
    info.frames = 0u;
    info.frame_samples = 0u;
    info.channels = 0u;
    info.layer = 0u;

#if defined(AUDIO_PLAYER_HAS_ASSET_BACKEND)
    if (s_use_asset) {
        status = lib_mp3_open(&s_mp3, asset_mp3_read, NULL, &info);
        if (status != LIB_MP3_OK) {
            s_status = AUDIO_PLAYER_ERR_READ;
            return false;
        }
        s_mp3_info = info;
        s_mp3_init = true;
        return true;
    }
#endif
#if defined(AUDIO_PLAYER_HAS_FATFS_BACKEND)
    status = lib_mp3_open(&s_mp3, fat_mp3_read, NULL, &info);
    if (status != LIB_MP3_OK) {
        s_status = AUDIO_PLAYER_ERR_READ;
        return false;
    }
    s_mp3_info = info;
    s_mp3_init = true;
    return true;
#else
    s_status = AUDIO_PLAYER_ERR_ARG;
    return false;
#endif
}

/* Rewind the active byte source to offset 0 so a fresh lib-mp3 instance can
 * stream from the start (`play` and the seek reopen path). */
static bool rewind_backend(void) {
#if defined(AUDIO_PLAYER_HAS_ASSET_BACKEND)
    if (s_use_asset) {
        if (!s_asset_open || s_store == NULL || s_store->fs == NULL) {
            s_status = AUDIO_PLAYER_ERR_READ;
            return false;
        }
        if (kin_lfs_stream_seek(s_store->fs, &s_reader.stream, 0u) != KIN_LFS_OK) {
            s_status = AUDIO_PLAYER_ERR_READ;
            return false;
        }
        return true;
    }
#endif
#if defined(AUDIO_PLAYER_HAS_FATFS_BACKEND)
    if (!s_file_open) {
        s_status = AUDIO_PLAYER_ERR_READ;
        return false;
    }
    if (f_lseek(&s_file, 0u) != FR_OK) {
        s_status = AUDIO_PLAYER_ERR_READ;
        return false;
    }
    return true;
#else
    s_status = AUDIO_PLAYER_ERR_ARG;
    return false;
#endif
}

static void close_decoder(void) {
    if (s_mp3_init) {
        lib_mp3_close(&s_mp3);
        s_mp3_init = false;
    }
}

#if defined(AUDIO_PLAYER_HAS_ASSET_BACKEND)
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
    s_stream_size = s_asset.size;
    if (!open_decoder()) {
        printf("[ERROR] player: audio load refused: %s (lib_mp3_open: %s)\r\n",
               audio_player_status_name(s_status), path);
        kin_asset_read_end(s_store, &s_reader);
        s_asset_open = false;
        s_stream_size = 0u;
        return false;
    }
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
    /* Tear down any live instance first. audio_player_load() only closes the
     * decoder and the active source handle when its flags are set, so
     * resetting those flags here without releasing the resources would leave
     * an open reader on every re-init. At boot both flags are false and the
     * calls are no-ops. The borrowed store binding survives init: boot binds
     * before cdc_firmware_adapter_init() calls this. */
    close_decoder();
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
    s_stream_size = 0;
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
    s_stream_size = (uint32_t)f_size(&s_file);

    if (!open_decoder()) {
        printf("[ERROR] player: audio load refused: %s (lib_mp3_open: %s)\r\n",
               audio_player_status_name(s_status), path);
        f_close(&s_file);
        s_file_open = false;
        s_stream_size = 0u;
        return false;
    }
    s_status = AUDIO_PLAYER_OK;
    return true;
}
#endif /* AUDIO_PLAYER_HAS_FATFS_BACKEND */

bool audio_player_load(const char *path) {
    audio_player_stop();
    close_decoder();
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
    s_stream_size = 0u;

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
    /* lib-mp3 is a forward-only stream: playing from the top reopens the
     * decoder on the same byte source rewound to offset 0. */
    if (!rewind_backend())
        return false;
    close_decoder();
    if (!open_decoder())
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
    uint64_t target;
    uint32_t decoded_total = 0u;

    if (!s_mp3_init)
        return false;
    /* lib-mp3 has no seek entry point. Rewind the source, reopen the decoder,
     * and decode/discard up to the target frame count into the bounded s_pcm
     * block; the stream itself bounds the work (EOF stops it). */
    if (!rewind_backend())
        return false;
    close_decoder();
    if (!open_decoder())
        return false;

    target = (uint64_t)pos_ms * s_mp3_info.sample_rate / 1000u;
    while ((uint64_t)decoded_total < target) {
        const uint64_t remaining = target - (uint64_t)decoded_total;
        const uint32_t want = (remaining < (uint64_t)AUDIO_PLAYER_BUFFER_FRAMES)
                                  ? (uint32_t)remaining
                                  : (uint32_t)AUDIO_PLAYER_BUFFER_FRAMES;
        uint32_t got = 0u;
        const lib_mp3_status_t status = lib_mp3_read(&s_mp3, s_pcm, want, &got);

        decoded_total += got;
        if (got == 0u || status != LIB_MP3_OK) {
            break;
        }
    }

    s_decoded_frames = decoded_total;
    s_position_ms = pos_ms;
    return true;
}

audio_player_state_t audio_player_state(void) {
    return s_state;
}

bool audio_player_info(audio_player_info_t *info) {
    lib_mp3_info_t current;

    if (!info || !s_mp3_init)
        return false;
    if (lib_mp3_get_info(&s_mp3, &current) != LIB_MP3_OK)
        return false;
    s_mp3_info = current;
    info->sample_rate = current.sample_rate;
    info->channels = current.channels;
    /* lib-mp3's streaming ABI reports frames handed out, not a total; derive
     * the duration from the byte length and the stream's nominal bitrate. */
    if (current.bitrate_kbps == 0u || s_stream_size == 0u) {
        info->duration_ms = 0u;
    } else {
        const uint64_t duration = ((uint64_t)s_stream_size * 8u) / (uint64_t)current.bitrate_kbps;
        info->duration_ms = (duration > 0xFFFFFFFFu) ? 0xFFFFFFFFu : (uint32_t)duration;
    }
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
 * frame. `out` receives the same `frames` as interleaved STEREO frames
 * (2 * frames int16_t samples):
 *
 *   - channels == 1 (mono):  upmixed so L == R == mono sample, keeping the
 *                            frame count and sample layout consistent.
 *   - channels == 2 (stereo): copied through unchanged.
 *
 * Returns the number of stereo frames written to `out` (always equals
 * `frames`). `out` must have room for at least **2 * frames** samples.
 * Deterministic, no allocation.
 *
 * lib-mp3's streaming ABI already emits interleaved stereo (mono upmixed
 * L = R), so audio_player_task() consumes s_pcm directly; this helper stays
 * the stable public normalizer and is covered by its own pure host test.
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

    uint32_t decoded = 0u;
    const uint32_t pwr_start = POWER_PROBE_NOW();
    const lib_mp3_status_t status =
        lib_mp3_read(&s_mp3, s_pcm, AUDIO_PLAYER_BUFFER_FRAMES, &decoded);
    POWER_PROBE_MARK(AP510_PWR_DECODE_BURST, POWER_PROBE_DELTA(pwr_start), decoded,
                     AP510_POWER_UNIT_FRAMES);
    if (decoded == 0u) {
        if (status == LIB_MP3_OK) {
            printf("[INFO] player: end of track\r\n");
        } else {
            s_status = AUDIO_PLAYER_ERR_READ;
            printf("[ERROR] player: decode refused: %s (lib_mp3_read status %u)\r\n",
                   audio_player_status_name(s_status), (unsigned)status);
        }
        audio_player_stop();
        return;
    }

    const uint32_t frame_count = decoded;
    const uint32_t out_samples = frame_count * AUDIO_PLAYER_CHANNELS;

    /* lib-mp3 always emits interleaved S16 stereo: mono source is upmixed
     * (L = R) inside the decoder, so the codec backend contract is met
     * without a second normalization pass. */
    for (uint32_t i = 0u; i < frame_count; i++) {
        s_f32[2u * i] = (float32_t)s_pcm[i].left * (1.0f / 32768.0f);
        s_f32[2u * i + 1u] = (float32_t)s_pcm[i].right * (1.0f / 32768.0f);
    }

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
    dsp_engine_gain_stereo_f32(s_f32, (uint32_t)frame_count, gain);

    /* The very block that feeds the mix/conversion path is observed here,
     * after gain. Pushing cannot alter output bytes: meter_push reads only.
     * A bounded buffer is 256 frames, exactly DSP_ENGINE_METER_MAX_FRAMES. */
    (void)dsp_engine_meter_push(&s_meter, s_f32, (uint32_t)frame_count);

    /* F32 → int16 saturate, then push to codec FIFO. */
    int16_t s_out[AUDIO_PLAYER_BUFFER_FRAMES * AUDIO_PLAYER_CHANNELS];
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
            (void)be->write(be->context, s_out, frame_count);
        }
    }

    s_decoded_frames += frame_count;
    if (s_mp3_info.sample_rate != 0u) {
        s_position_ms = (uint32_t)((uint64_t)s_decoded_frames * 1000u / s_mp3_info.sample_rate);
    }
}
