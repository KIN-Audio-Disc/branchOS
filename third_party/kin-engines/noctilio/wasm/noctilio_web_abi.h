/**
 * @file noctilio_web_abi.h
 * @brief Noctilio web ABI — the pinned Stage-A surface for noctilio.wasm.
 *
 * A thin, wasm-friendly wrapper over the existing C DSP
 * ("noctilio/noctilio.h"). It adds NO new signal processing: every entry
 * point below forwards to a public engine/DSP function documented in the
 * umbrella header. The DSP semantics live in src/ and are untouched by
 * this layer.
 *
 * WASM CONTRACT (read before calling from JS):
 *  - All pointers are byte offsets into the module's single exported
 *    linear memory ("memory"). Pass them as uint32_t.
 *  - All audio inside the module is F32 interleaved stereo
 *    (noctilio_stereo_f32_t: L R L R ...). S16 conversion happens ONLY
 *    at the I/O boundary, via nw_s16_to_f32 / nw_f32_to_s16.
 *  - nw_process renders into a fixed internal buffer; fetch its offset
 *    with nw_output_ptr() (capacity: nw_output_capacity() frames).
 *  - A general-purpose scratch region (nw_scratch_ptr/cs) is provided for
 *    staging paths, S16 payloads and meter outputs.
 *  - Every fallible entry returns a noctilio_err_t as int32_t
 *    (NOCTILIO_OK == 0). See "noctilio/noctilio_types.h".
 *
 * Proprietary — KIN Apollo510D Lite. All rights reserved.
 */

#ifndef NOCTILIO_WEB_ABI_H
#define NOCTILIO_WEB_ABI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── Fixed buffer geometry ──────────────────────────────────────────── */

/** Render buffer capacity, in stereo frames (32 KiB of F32 stereo). */
#define NOCTILIO_WEB_ABI_MAX_FRAMES 4096u

/** Scratch region size, in bytes (shared staging area). */
#define NOCTILIO_WEB_ABI_SCRATCH_BYTES (256u * 1024u)

/** Longest accepted filesystem path, including the NUL. */
#define NOCTILIO_WEB_ABI_MAX_PATH 1024u

/* ── Lifecycle (wraps noctilio_init / noctilio_shutdown) ────────────── */

/**
 * Initialise the engine: sample_rate in Hz, buffer_frames per chunk,
 * max_tracks 1..2. Returns NOCTILIO_OK / PARAM / NOMEM.
 */
int32_t nw_init(uint32_t sample_rate, uint32_t buffer_frames, uint32_t max_tracks);

/** Shut the engine down and release all resources. */
void nw_shutdown(void);

/** Nonzero while the engine is initialised. */
int32_t nw_is_initialised(void);

/* ── Track transport (wraps noctilio_track_load / noctilio_track_play) ─ */

/**
 * Load a track from a filesystem path. The path is path_len bytes at
 * linear-memory offset path_ptr (need NOT be NUL-terminated by the
 * caller); it is copied and terminated internally. Rejects lengths of 0
 * or >= NOCTILIO_WEB_ABI_MAX_PATH with NOCTILIO_ERR_PARAM.
 *
 * WEB BUILD: the web module links no filesystem (import-free), so the
 * path transport always answers NOCTILIO_ERR_NOT_IMPLEMENTED. Stage PCM
 * with nw_track_load_pcm instead — that is the web transport.
 */
int32_t nw_track_load(uint32_t track_id, uint32_t path_ptr, uint32_t path_len);

/**
 * Load a track from F32 PCM already in linear memory: frames stereo
 * (channels == 2) or mono (channels == 1) frames at byte offset pcm_ptr,
 * recorded at sample_rate Hz. The samples are copied onto the module
 * heap, so the staging area may be reused as soon as this returns.
 * Installs the same track defaults as the file path (0 dB, centre,
 * rate 1.0, pitch 0, cursor at zero) and resets the tape/vocoder phase.
 * Returns NOCTILIO_ERR_STATE when not initialised, NOCTILIO_ERR_PARAM
 * for a bad id, null/empty PCM, a channel count other than 1/2, or a
 * zero sample rate, NOCTILIO_ERR_NOMEM when the heap copy fails.
 */
int32_t nw_track_load_pcm(uint32_t track_id, uint32_t pcm_ptr, uint32_t frames,
                           uint32_t sample_rate, uint32_t channels);

/** Start playback on a loaded track. Returns the engine error code. */
int32_t nw_track_play(uint32_t track_id);

/* ── Render (wraps noctilio_process, output is F32 interleaved stereo) ── */

/**
 * Render `frames` stereo frames into the internal output buffer.
 * Returns NOCTILIO_ERR_PARAM for frames == 0 or frames >
 * NOCTILIO_WEB_ABI_MAX_FRAMES, NOCTILIO_ERR_STATE when the engine is
 * not initialised, else NOCTILIO_OK. Read the samples back from
 * nw_output_ptr() (frames * 2 little-endian float32 values).
 */
int32_t nw_process(uint32_t frames);

/** Byte offset of the internal F32 interleaved-stereo output buffer. */
uint32_t nw_output_ptr(void);

/** Capacity of the output buffer, in stereo frames. */
uint32_t nw_output_capacity(void);

/* ── I/O boundary: the ONLY place S16 exists ───────────────────────────
 *
 * Internal processing (nw_process, the bus, the meters) is F32-only,
 * matching the engine rule that S16 conversion happens solely at I/O
 * boundaries (see noctilio_types.h: "S16 conversion happens only at I/O
 * boundaries"). These two wrappers expose the engine's own converters
 * (noctilio_s16_to_f32 / noctilio_f32_to_s16) for staging buffers in and
 * encoded bytes out; the pointers may address the scratch region.
 */

/** Byte offset of the shared scratch region. */
uint32_t nw_scratch_ptr(void);

/** Size of the shared scratch region, in bytes. */
uint32_t nw_scratch_bytes(void);

/** Convert `frames` S16 stereo frames to F32 interleaved stereo. */
void nw_s16_to_f32(uint32_t dst_f32_ptr, uint32_t src_s16_ptr, uint32_t frames);

/** Convert `frames` F32 stereo frames to S16 (clamp + round-half-even). */
void nw_f32_to_s16(uint32_t dst_s16_ptr, uint32_t src_f32_ptr, uint32_t frames);

/* ── Bus + meter readout ─────────────────────────────────────────────── */

/** Master gain in dB (-60 .. +6). Returns the engine error code. */
int32_t nw_bus_set_volume(float gain_dB);

/** Master balance (-1 .. +1). Returns the engine error code. */
int32_t nw_bus_set_balance(float balance);

/** Zero the correlation/level accumulators (also done by nw_init). */
void nw_meter_reset(void);

/**
 * Read the running stereo correlation (-1 .. +1) into the float at
 * linear-memory offset out_f32_ptr. Returns NOCTILIO_ERR_NOT_FOUND when
 * no frames accumulated since reset.
 */
int32_t nw_correlation(uint32_t out_f32_ptr);

/**
 * Read RMS-dBFS (L, R) and sample peaks (L, R) into the four floats at
 * linear-memory offset out_f32x4_ptr. Returns NOCTILIO_ERR_NOT_FOUND
 * when no frames accumulated since reset.
 */
int32_t nw_levels(uint32_t out_f32x4_ptr);

#ifdef __cplusplus
}
#endif

#endif /* NOCTILIO_WEB_ABI_H */
