/**
 * @file codec.c
 * @brief Noctilio codec decode/encode stubs.
 *
 * One translation unit, one `struct noctilio_codec_ctx` covering both
 * directions (decode cursor + encode count side by side). Merged verbatim
 * from decode.c / encode.c (Phase 4a internal restructure — no behaviour
 * change); the two former definitions had different layouts behind the one
 * public opaque typedef, so any future shared helper would have had to be
 * written twice.
 *
 * Supports: WAV (S16 PCM), Opus (to be implemented).
 *
 * MP3 is NOT handled here and must not be: this context is built around a
 * `FILE *` and a path, and the MP3 decoder is the embedded, device-side one
 * (include/noctilio/noctilio_mp3.h, src/codec/mp3_embedded.c) — caller-
 * supplied instance, caller-supplied read callback, no stdio, no heap. The
 * two are separate translation units that never call each other, which is
 * also why the web build leaves both files out (scripts/build-noctilio-wasm.mjs
 * WEB_EXCLUDED) and therefore gains no decoder it cannot drive: nothing on
 * the web side calls noctilio_mp3_*. A path-based MP3 open keeps returning
 * NOCTILIO_ERR_NOT_IMPLEMENTED and says where to look instead.
 *
 * Proprietary — KIN Apollo510D Lite. All rights reserved.
 */

#include "noctilio/noctilio.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Codec context (single definition for both directions) ────────────── */

struct noctilio_codec_ctx {
    noctilio_codec_type_t type;
    uint32_t sample_rate;
    uint8_t  channels;
    uint32_t position_frames;   /* decode: read cursor */
    uint32_t total_frames;      /* decode: stream length, when known */
    uint32_t frames_written;    /* encode: frames written so far */
    FILE    *fp;                /* file handle */
    void    *codec_data;        /* codec-specific decode/encode state */
    /* WAV decode: byte offset and size of the data chunk (decode_seek
     * MUST add the offset — the old code sought from byte 0 and silently
     * misaligned every post-seek read by the header length), bytes per
     * frame (channels * bits/8), and the parsed bit depth. */
    uint32_t data_offset;
    uint32_t data_size;
    uint32_t bytes_per_frame;
    uint16_t bits_per_sample;
};

/* ── Auto-detect codec from file extension ────────────────────────────── */

static noctilio_codec_type_t detect_codec(const char *path) {
    if (!path)
        return NOCTILIO_CODEC_NONE;

    /* Find last '.' in path */
    const char *ext = NULL;
    for (const char *p = path; *p; p++) {
        if (*p == '.')
            ext = p + 1;
    }
    if (!ext)
        return NOCTILIO_CODEC_NONE;

    /* Suffix table: same case-insensitive matching semantics and same
     * return values as the former goto ladder. Matching compares at most
     * `len` chars and stops at NUL, so a short/empty extension matches by
     * prefix (e.g. "file." yields MP3) and trailing chars are ignored —
     * quirks preserved verbatim for zero behaviour change. */
    static const struct {
        const char *suffix;
        uint8_t len;
        noctilio_codec_type_t type;
    } table[] = {
        {"mp3", 3, NOCTILIO_CODEC_MP3},
        {"flac", 4, NOCTILIO_CODEC_FLAC},
        {"opus", 4, NOCTILIO_CODEC_OPUS},
        {"wav", 3, NOCTILIO_CODEC_WAV},
    };

    for (size_t k = 0; k < sizeof(table) / sizeof(table[0]); k++) {
        bool match = true;
        for (uint8_t i = 0; i < table[k].len; i++) {
            if (ext[i] == '\0')
                break;
            char c = ext[i];
            if (c >= 'A' && c <= 'Z')
                c += 32;
            if (c != table[k].suffix[i]) {
                match = false;
                break;
            }
        }
        if (match)
            return table[k].type;
    }
    return NOCTILIO_CODEC_NONE;
}

/* ── Decode ───────────────────────────────────────────────────────────── */

/* Little-endian field readers for the RIFF parse. */
static uint16_t rd_u16le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_u32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/**
 * Parse a RIFF/WAVE header honestly: walk the chunk list, read the fmt
 * chunk (format tag, channels, sample rate, bits per sample) and locate
 * the data chunk (offset + size). Unknown chunks (fact, LIST, ...) are
 * skipped, including the odd-size pad byte. Returns OK with the stream
 * format filled in, or NOCTILIO_ERR_CODEC for malformed input (bad magic,
 * truncated header, missing fmt/data) and for unsupported WAV variants
 * (non-PCM format tag, bit depths other than 16, channel counts other
 * than 1/2, zero sample rate).
 */
static noctilio_err_t parse_wav_header(FILE *fp, uint16_t *channels_out, uint32_t *sr_out,
                                       uint16_t *bits_out, uint32_t *data_off_out,
                                       uint32_t *data_size_out) {
    uint8_t hdr[12];
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr))
        return NOCTILIO_ERR_CODEC;
    if (memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0)
        return NOCTILIO_ERR_CODEC;

    bool have_fmt = false;
    uint16_t format = 0, channels = 0, bits = 0;
    uint32_t sample_rate = 0;
    uint32_t data_off = 0, data_size = 0;

    for (;;) {
        uint8_t chunk_hdr[8];
        if (fread(chunk_hdr, 1, sizeof(chunk_hdr), fp) != sizeof(chunk_hdr))
            break; /* EOF: stop scanning */
        uint32_t size = rd_u32le(chunk_hdr + 4);

        if (memcmp(chunk_hdr, "fmt ", 4) == 0) {
            /* fmt needs at least the 16-byte PCM core. */
            if (size < 16)
                return NOCTILIO_ERR_CODEC;
            uint8_t fmt[16];
            if (fread(fmt, 1, sizeof(fmt), fp) != sizeof(fmt))
                return NOCTILIO_ERR_CODEC;
            format = rd_u16le(fmt);
            channels = rd_u16le(fmt + 2);
            sample_rate = rd_u32le(fmt + 4);
            bits = rd_u16le(fmt + 14);
            have_fmt = true;
            /* Skip any fmt extension bytes plus the odd-size pad. */
            uint32_t rest = size - 16u;
            if (rest & 1u)
                rest++;
            if (rest > 0 && fseek(fp, (long)rest, SEEK_CUR) != 0)
                return NOCTILIO_ERR_CODEC;
        } else if (memcmp(chunk_hdr, "data", 4) == 0) {
            long off = ftell(fp);
            if (off < 0)
                return NOCTILIO_ERR_CODEC;
            data_off = (uint32_t)off;
            data_size = size;
            break; /* audio starts here; trailing chunks irrelevant */
        } else {
            /* Unknown chunk: skip body plus odd-size pad. */
            uint32_t skip = size + (size & 1u);
            if (fseek(fp, (long)skip, SEEK_CUR) != 0)
                return NOCTILIO_ERR_CODEC;
        }
    }

    if (!have_fmt || data_size == 0)
        return NOCTILIO_ERR_CODEC;
    if (format != 1) /* PCM only: 3 = IEEE float, 6/7 = ALAW/MULAW, ... */
        return NOCTILIO_ERR_CODEC;
    if (bits != 16)
        return NOCTILIO_ERR_CODEC;
    if (channels != 1 && channels != 2)
        return NOCTILIO_ERR_CODEC;
    if (sample_rate == 0)
        return NOCTILIO_ERR_CODEC;

    *channels_out = channels;
    *sr_out = sample_rate;
    *bits_out = bits;
    *data_off_out = data_off;
    *data_size_out = data_size;
    return NOCTILIO_OK;
}

noctilio_err_t noctilio_decode_open(const char *path,
                                    noctilio_codec_type_t type,
                                    noctilio_codec_ctx_t **ctx,
                                    noctilio_meta_t *meta) {
    if (!path || !ctx) return NOCTILIO_ERR_PARAM;

    noctilio_codec_type_t detected = (type != NOCTILIO_CODEC_NONE)
        ? type : detect_codec(path);

    FILE *fp = fopen(path, "rb");
    if (!fp) return NOCTILIO_ERR_IO;

    /* Lossy/container codecs are declared by the enum but have no decoder
     * reachable from a PATH: say so loudly instead of returning fake
     * metadata and garbage samples (audit I10). Unknown extensions (NONE)
     * fall through to the WAV parse, which rejects non-RIFF content.
     *
     * MP3 is the interesting one: the library DOES decode MP3, but only
     * through noctilio_mp3_* (a caller-supplied instance plus a read
     * callback — no path, no FILE *, no heap). Routing it from here would
     * mean giving the embedded decoder a file handle, which the device path
     * must never have, so this stays a refusal and the caller uses the
     * embedded API directly. */
    if (detected == NOCTILIO_CODEC_MP3 || detected == NOCTILIO_CODEC_FLAC ||
        detected == NOCTILIO_CODEC_OPUS) {
        fclose(fp);
        return NOCTILIO_ERR_NOT_IMPLEMENTED;
    }

    noctilio_codec_ctx_t *c = (noctilio_codec_ctx_t *)calloc(1, sizeof(*c));
    if (!c) { fclose(fp); return NOCTILIO_ERR_NOMEM; }

    c->type = NOCTILIO_CODEC_WAV;
    c->fp = fp;

    uint16_t channels = 0, bits = 0;
    uint32_t sample_rate = 0, data_off = 0, data_size = 0;
    if (parse_wav_header(fp, &channels, &sample_rate, &bits, &data_off, &data_size) !=
        NOCTILIO_OK) {
        fclose(fp);
        free(c);
        return NOCTILIO_ERR_CODEC;
    }

    c->sample_rate = sample_rate;
    c->channels = (uint8_t)channels;
    c->bits_per_sample = bits;
    c->data_offset = data_off;
    c->data_size = data_size;
    c->bytes_per_frame = (uint32_t)channels * (uint32_t)(bits / 8u);
    c->total_frames = data_size / c->bytes_per_frame;
    c->position_frames = 0;
    if (fseek(fp, (long)data_off, SEEK_SET) != 0) {
        fclose(fp);
        free(c);
        return NOCTILIO_ERR_IO;
    }

    if (meta) {
        memset(meta, 0, sizeof(*meta));
        meta->sample_rate = sample_rate;
        meta->channels = (uint8_t)channels;
        meta->bit_depth = (uint8_t)bits;
        meta->frames = c->total_frames;
        if (sample_rate > 0)
            meta->duration_ms = (uint32_t)((uint64_t)c->total_frames * 1000u / sample_rate);
    }

    *ctx = c;
    return NOCTILIO_OK;
}

noctilio_err_t noctilio_decode_read(noctilio_codec_ctx_t *ctx,
                                    noctilio_stereo_f32_t *out,
                                    uint32_t max_frames,
                                    uint32_t *decoded) {
    if (!ctx || !out || !decoded) return NOCTILIO_ERR_PARAM;

    *decoded = 0;

    /* S16 PCM WAV decode. Reads are capped at the data chunk end so a
     * trailing chunk (or file EOF) can never leak non-audio bytes into
     * the stream. Mono is upmixed (L = R = sample). */
    if (!ctx->fp) return NOCTILIO_ERR_CODEC;
    if (ctx->type != NOCTILIO_CODEC_WAV) return NOCTILIO_ERR_CODEC;

    uint32_t remaining =
        (ctx->position_frames < ctx->total_frames) ? ctx->total_frames - ctx->position_frames : 0u;
    uint32_t want = (max_frames < remaining) ? max_frames : remaining;

    noctilio_stereo_s16_t s16_buf[256];
    int16_t mono_buf[256];
    uint32_t frames_read = 0;

    while (frames_read < want) {
        uint32_t chunk = want - frames_read;
        if (chunk > 256) chunk = 256;

        if (ctx->channels == 1) {
            size_t n = fread(mono_buf, sizeof(int16_t), chunk, ctx->fp);
            if (n == 0) break; /* EOF */
            for (size_t i = 0; i < n; i++) {
                float s = (float)mono_buf[i] * (1.0f / 32768.0f);
                out[frames_read + (uint32_t)i].left = s;
                out[frames_read + (uint32_t)i].right = s;
            }
            frames_read += (uint32_t)n;
        } else {
            size_t n = fread(s16_buf, sizeof(noctilio_stereo_s16_t), chunk, ctx->fp);
            if (n == 0) break; /* EOF */

            noctilio_s16_to_f32(out + frames_read, s16_buf, (uint32_t)n);
            frames_read += (uint32_t)n;
        }
    }

    ctx->position_frames += frames_read;
    *decoded = frames_read;
    return NOCTILIO_OK;
}

noctilio_err_t noctilio_decode_seek(noctilio_codec_ctx_t *ctx,
                                    uint32_t frame_pos) {
    if (!ctx || !ctx->fp) return NOCTILIO_ERR_STATE;

    /* Seek from the DATA chunk start (I10): the old code sought from byte
     * 0 and misaligned every post-seek read by the header length. */
    uint64_t byte_pos = (uint64_t)ctx->data_offset + (uint64_t)frame_pos * ctx->bytes_per_frame;
    if (fseek(ctx->fp, (long)byte_pos, SEEK_SET) != 0) return NOCTILIO_ERR_IO;

    ctx->position_frames = frame_pos;
    return NOCTILIO_OK;
}

void noctilio_decode_close(noctilio_codec_ctx_t *ctx) {
    if (!ctx) return;
    if (ctx->fp) fclose(ctx->fp);
    if (ctx->codec_data) free(ctx->codec_data);
    free(ctx);
}

/* ── WAV header (16-bit PCM) ──────────────────────────────────────────── */

#pragma pack(push, 1)
typedef struct {
    /* RIFF header */
    char     riff_tag[4];       /* "RIFF" */
    uint32_t file_size;         /* file size - 8 */
    char     wave_tag[4];       /* "WAVE" */

    /* fmt sub-chunk */
    char     fmt_tag[4];        /* "fmt " */
    uint32_t fmt_size;          /* 16 for PCM */
    uint16_t audio_format;      /* 1 = PCM */
    uint16_t num_channels;
    uint32_t sample_rate;
    uint32_t byte_rate;
    uint16_t block_align;
    uint16_t bits_per_sample;

    /* data sub-chunk */
    char     data_tag[4];       /* "data" */
    uint32_t data_size;
} wav_header_t;
#pragma pack(pop)

static void write_wav_header(FILE *fp, uint32_t sample_rate, uint8_t channels,
                             uint32_t total_frames) {
    wav_header_t h;
    memset(&h, 0, sizeof(h));

    h.riff_tag[0] = 'R'; h.riff_tag[1] = 'I'; h.riff_tag[2] = 'F'; h.riff_tag[3] = 'F';
    h.wave_tag[0] = 'W'; h.wave_tag[1] = 'A'; h.wave_tag[2] = 'V'; h.wave_tag[3] = 'E';
    h.fmt_tag[0]  = 'f'; h.fmt_tag[1]  = 'm'; h.fmt_tag[2]  = 't'; h.fmt_tag[3]  = ' ';
    h.data_tag[0] = 'd'; h.data_tag[1] = 'a'; h.data_tag[2] = 't'; h.data_tag[3] = 'a';

    h.fmt_size = 16;
    h.audio_format = 1; /* PCM */
    h.num_channels = channels;
    h.sample_rate = sample_rate;
    h.bits_per_sample = 16;
    h.block_align = (uint16_t)(channels * 2); /* S16 = 2 bytes per channel */
    h.byte_rate = sample_rate * h.block_align;

    uint32_t data_bytes = total_frames * h.block_align;
    h.data_size = data_bytes;
    h.file_size = 36 + data_bytes;

    fwrite(&h, sizeof(h), 1, fp);
}

/* ── Encode ───────────────────────────────────────────────────────────── */

noctilio_err_t noctilio_encode_open(const char *path,
                                    noctilio_codec_type_t type,
                                    uint32_t sample_rate,
                                    noctilio_codec_ctx_t **ctx) {
    if (!path || !ctx) return NOCTILIO_ERR_PARAM;
    /* Opus encode has no encoder: refuse BEFORE creating the file, rather
     * than writing raw S16 PCM into a .opus path with no container and no
     * error (audit BLOCKER). Decode refuses the same type the same way. */
    if (type == NOCTILIO_CODEC_OPUS) return NOCTILIO_ERR_NOT_IMPLEMENTED;
    if (type != NOCTILIO_CODEC_WAV) return NOCTILIO_ERR_PARAM;

    FILE *fp = fopen(path, "wb");
    if (!fp) return NOCTILIO_ERR_IO;

    noctilio_codec_ctx_t *c = (noctilio_codec_ctx_t *)calloc(1, sizeof(*c));
    if (!c) { fclose(fp); return NOCTILIO_ERR_NOMEM; }

    c->type = type;
    c->sample_rate = sample_rate;
    c->channels = 2;
    c->fp = fp;

    /* Write placeholder header — will be updated on close */
    write_wav_header(fp, sample_rate, 2, 0);

    *ctx = c;
    return NOCTILIO_OK;
}

noctilio_err_t noctilio_encode_write(noctilio_codec_ctx_t *ctx,
                                     const noctilio_stereo_f32_t *buf,
                                     uint32_t frames) {
    if (!ctx || !buf) return NOCTILIO_ERR_PARAM;

    noctilio_stereo_s16_t s16_buf[256];
    uint32_t written = 0;

    while (written < frames) {
        uint32_t chunk = frames - written;
        if (chunk > 256) chunk = 256;

        noctilio_f32_to_s16(s16_buf, buf + written, chunk);
        fwrite(s16_buf, sizeof(noctilio_stereo_s16_t), chunk, ctx->fp);
        written += chunk;
    }

    ctx->frames_written += frames;
    return NOCTILIO_OK;
}

void noctilio_encode_close(noctilio_codec_ctx_t *ctx) {
    if (!ctx) return;

    if (ctx->type == NOCTILIO_CODEC_WAV && ctx->fp) {
        /* Rewind and update WAV header with final frame count */
        fseek(ctx->fp, 0, SEEK_SET);
        write_wav_header(ctx->fp, ctx->sample_rate, ctx->channels,
                         ctx->frames_written);
    }

    if (ctx->fp) fclose(ctx->fp);
    if (ctx->codec_data) free(ctx->codec_data);
    free(ctx);
}
