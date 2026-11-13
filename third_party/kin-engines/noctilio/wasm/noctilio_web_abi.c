/**
 * @file noctilio_web_abi.c
 * @brief Noctilio web ABI implementation — thin wrappers, no DSP.
 *
 * Every function here forwards to the public engine API declared in
 * "noctilio/noctilio.h". No filter, resampler, FFT, vocoder or mixer
 * logic lives in this file; the DSP semantics stay in src/ untouched.
 *
 * Memory model: two fixed static regions (output + scratch) whose byte
 * offsets are handed to JS. No allocator is exposed, so a JS caller can
 * never corrupt the engine heap — the worst a bad offset can do is trap
 * on an out-of-bounds access, which is fail-loud by construction.
 *
 * Proprietary — KIN Apollo510D Lite. All rights reserved.
 */

#include "noctilio_web_abi.h"

#include "noctilio/noctilio.h"

#include <string.h>

/* ── Fixed regions (the module's shareable state) ─────────────────────── */

/** Render sink: F32 interleaved stereo, NOCTILIO_WEB_ABI_MAX_FRAMES. */
static noctilio_stereo_f32_t nw_out[NOCTILIO_WEB_ABI_MAX_FRAMES];

/** Staging area: paths, S16 payloads, meter outputs. */
static unsigned char nw_scratch[NOCTILIO_WEB_ABI_SCRATCH_BYTES];

/** Copy of a caller-supplied path, always NUL-terminated. */
static char nw_path[NOCTILIO_WEB_ABI_MAX_PATH];

/* ── Lifecycle ────────────────────────────────────────────────────────── */

int32_t nw_init(uint32_t sample_rate, uint32_t buffer_frames, uint32_t max_tracks) {
    noctilio_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.sample_rate = sample_rate;
    cfg.buffer_frames = (uint16_t)buffer_frames;
    cfg.max_tracks = (uint8_t)max_tracks;
    /* noctilio_init validates (zero rate / zero frames / bad tracks ->
     * NOCTILIO_ERR_PARAM) and resets meters on success. */
    return (int32_t)noctilio_init(&cfg);
}

void nw_shutdown(void) {
    noctilio_shutdown();
}

int32_t nw_is_initialised(void) {
    return noctilio_is_initialised() ? 1 : 0;
}

/* ── Track transport ──────────────────────────────────────────────────── */

int32_t nw_track_load(uint32_t track_id, uint32_t path_ptr, uint32_t path_len) {
    /* WEB BUILD: no filesystem is linked into noctilio.wasm (import-free
     * by construction — see wasm/noctilio_web_pcm.c), so this forwards to
     * the engine and answers NOCTILIO_ERR_NOT_IMPLEMENTED via the
     * in-memory codec stub. The web transport is nw_track_load_pcm. */
    if (track_id > 1u)
        return (int32_t)NOCTILIO_ERR_PARAM;
    if (path_len == 0u || path_len >= NOCTILIO_WEB_ABI_MAX_PATH)
        return (int32_t)NOCTILIO_ERR_PARAM;
    if (path_ptr == 0u)
        return (int32_t)NOCTILIO_ERR_PARAM;
    /* Copy out of linear memory through the exported memory base: the
     * caller passes a byte offset, so anchor it at address zero. */
    const unsigned char *mem = (const unsigned char *)0;
    memcpy(nw_path, mem + path_ptr, path_len);
    nw_path[path_len] = '\0';
    /* Track state (volume 0 dB, centre, rate 1.0, pitch 0) is assigned
     * by noctilio_track_load itself; see src/core/track.c. */
    return (int32_t)noctilio_track_load((uint8_t)track_id, nw_path);
}

int32_t nw_track_play(uint32_t track_id) {
    if (track_id > 1u)
        return (int32_t)NOCTILIO_ERR_PARAM;
    return (int32_t)noctilio_track_play((uint8_t)track_id);
}

/* ── Render: F32 interleaved stereo ───────────────────────────────────── */

int32_t nw_process(uint32_t frames) {
    if (frames == 0u || frames > NOCTILIO_WEB_ABI_MAX_FRAMES)
        return (int32_t)NOCTILIO_ERR_PARAM;
    /* The engine zero-fills unwritten positions itself, so a short
     * stream renders as audio followed by silence — never stale data. */
    return (int32_t)noctilio_process(nw_out, frames);
}

uint32_t nw_output_ptr(void) {
    return (uint32_t)(uintptr_t)nw_out;
}

uint32_t nw_output_capacity(void) {
    return NOCTILIO_WEB_ABI_MAX_FRAMES;
}

/* ── I/O boundary: S16 conversion only ────────────────────────────────── */

uint32_t nw_scratch_ptr(void) {
    return (uint32_t)(uintptr_t)nw_scratch;
}

uint32_t nw_scratch_bytes(void) {
    return NOCTILIO_WEB_ABI_SCRATCH_BYTES;
}

void nw_s16_to_f32(uint32_t dst_f32_ptr, uint32_t src_s16_ptr, uint32_t frames) {
    if (dst_f32_ptr == 0u || src_s16_ptr == 0u || frames == 0u)
        return;
    /* The engine converter scales by exactly 1/32768 (see
     * src/platform/dsp_kernels.c), so this boundary is bit-exact on
     * every backend and target. */
    noctilio_s16_to_f32((noctilio_stereo_f32_t *)(uintptr_t)dst_f32_ptr,
                        (const noctilio_stereo_s16_t *)(uintptr_t)src_s16_ptr, frames);
}

void nw_f32_to_s16(uint32_t dst_s16_ptr, uint32_t src_f32_ptr, uint32_t frames) {
    if (dst_s16_ptr == 0u || src_f32_ptr == 0u || frames == 0u)
        return;
    /* Clamp to [-1, 32767/32768] then round-half-even — the single
     * encoder rule shared by every SIMD backend. */
    noctilio_f32_to_s16((noctilio_stereo_s16_t *)(uintptr_t)dst_s16_ptr,
                        (const noctilio_stereo_f32_t *)(uintptr_t)src_f32_ptr, frames);
}

/* ── Bus + meter readout ──────────────────────────────────────────────── */

int32_t nw_bus_set_volume(float gain_dB) {
    return (int32_t)noctilio_bus_set_volume(gain_dB);
}

int32_t nw_bus_set_balance(float balance) {
    return (int32_t)noctilio_bus_set_balance(balance);
}

void nw_meter_reset(void) {
    noctilio_bus_meter_reset();
}

int32_t nw_correlation(uint32_t out_f32_ptr) {
    if (out_f32_ptr == 0u)
        return (int32_t)NOCTILIO_ERR_PARAM;
    /* Post-bus running L*R / sqrt(L^2 R^2); NOT_FOUND before the first
     * rendered frame, 0.0 on silence — never a claim, see playback.h. */
    return (int32_t)noctilio_bus_correlation((float *)(uintptr_t)out_f32_ptr);
}

int32_t nw_levels(uint32_t out_f32x4_ptr) {
    float *o;
    if (out_f32x4_ptr == 0u)
        return (int32_t)NOCTILIO_ERR_PARAM;
    o = (float *)(uintptr_t)out_f32x4_ptr;
    /* RMS-dBFS L/R then sample peaks L/R, over the post-bus output. */
    return (int32_t)noctilio_bus_levels(&o[0], &o[1], &o[2], &o[3]);
}
