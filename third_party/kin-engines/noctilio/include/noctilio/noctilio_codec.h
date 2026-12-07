/**
 * @file noctilio_codec.h
 * @brief Noctilio decode/encode API. Codec context definitions stay private
 * in the .c files; consumers only ever hold the opaque pointer.
 *
 * Proprietary — KIN Apollo510D Lite. All rights reserved.
 *
 * Include via the umbrella: #include "noctilio/noctilio.h"
 */

#ifndef NOCTILIO_CODEC_H
#define NOCTILIO_CODEC_H

#include "noctilio/noctilio_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ═══════════════════════════════════════════════════════════════════════
 *  CODEC STUBS  (decode/encode — actual implementations filled in later)
 * ═══════════════════════════════════════════════════════════════════════ */

/**
 * Opaque codec context.
 */
typedef struct noctilio_codec_ctx noctilio_codec_ctx_t;

/**
 * Open a codec for decoding.
 * @param path      File path
 * @param type      Codec type (auto-detect if NONE)
 * @param ctx       Output: allocated codec context
 * @param meta      Output: stream metadata
 */
noctilio_err_t noctilio_decode_open(const char *path, noctilio_codec_type_t type,
                                    noctilio_codec_ctx_t **ctx, noctilio_meta_t *meta);

/**
 * Decode the next chunk of interleaved stereo F32.
 * @param ctx       Codec context
 * @param out       Output buffer (caller-allocated)
 * @param max_frames  Capacity of out buffer in stereo frames
 * @param decoded   Output: actual frames decoded (0 = EOF)
 */
noctilio_err_t noctilio_decode_read(noctilio_codec_ctx_t *ctx, noctilio_stereo_f32_t *out,
                                    uint32_t max_frames, uint32_t *decoded);

/**
 * Seek to a frame position.
 * A NULL context (no open stream) returns NOCTILIO_ERR_STATE.
 */
noctilio_err_t noctilio_decode_seek(noctilio_codec_ctx_t *ctx, uint32_t frame_pos);

/**
 * Close and free a codec context.
 */
void noctilio_decode_close(noctilio_codec_ctx_t *ctx);

/**
 * Open an encoder.
 * @param path      Output file path
 * @param type      NOCTILIO_CODEC_WAV only. NOCTILIO_CODEC_OPUS is refused
 *                  with NOCTILIO_ERR_NOT_IMPLEMENTED (no Opus encoder
 *                  exists yet); nothing is created and @p ctx is untouched.
 * @param sample_rate  Sample rate
 * @param ctx       Output: allocated encoder context
 * @return NOCTILIO_OK; NOCTILIO_ERR_PARAM for NULL path/ctx or an unknown
 *         type; NOCTILIO_ERR_NOT_IMPLEMENTED for NOCTILIO_CODEC_OPUS;
 *         NOCTILIO_ERR_IO if the file cannot be created; NOCTILIO_ERR_NOMEM
 *         if the context cannot be allocated.
 */
noctilio_err_t noctilio_encode_open(const char *path, noctilio_codec_type_t type,
                                    uint32_t sample_rate, noctilio_codec_ctx_t **ctx);

/**
 * Encode and write interleaved stereo F32.
 */
noctilio_err_t noctilio_encode_write(noctilio_codec_ctx_t *ctx, const noctilio_stereo_f32_t *buf,
                                     uint32_t frames);

/**
 * Close encoder (flushes and finalizes file).
 */
void noctilio_encode_close(noctilio_codec_ctx_t *ctx);

#ifdef __cplusplus
}
#endif

#endif /* NOCTILIO_CODEC_H */
