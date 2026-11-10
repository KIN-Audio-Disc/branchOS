/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * KDP v2 headless replay tool (desktop/kin_replay.c).
 *
 * Plays a raw v2 byte stream from tests/fixtures/kdp_v2/ through the
 * freestanding decoder + client runtime (kdp_v2_decoder.c, kdp_v2_client.c)
 * into the client's 240x240 RGB565 framebuffer and dumps it as a P6 PPM for
 * pixel comparison — this is how parity with the device's Gyrfalcon software
 * rasteriser is verified without hardware.
 *
 * Input formats (auto-detected):
 *   * container  — records of [u16 LE chunk length][chunk bytes (6-byte v2
 *     header + payload)], the repo's stream-container convention;
 *   * raw chunks — concatenated [6-byte header + payload] with a FIXED
 *     payload capacity for non-final chunks (--chunk-payload N; the final
 *     chunk of a frame runs to the next header / EOF).
 *
 * Output (parity-runner contract, tools/kdp_parity.py):
 *   * default — one P6 PPM of the LAST renderable frame's canvas on stdout
 *     (diagnostics go to stderr), so `python3 tools/kdp_parity.py
 *     --render-a ./desktop/kdp_replay ...` works out of the box;
 *   * --out <path>  write the final presented canvas to a file instead;
 *   * --every <dir> also write every presented frame as <dir>/frame_<n>.ppm;
 *   * --round       zero pixels outside the inscribed circle (the
 *                    compositor's mask) before writing;
 *   * --frames N    stop after N presented frames;
 *   * --verbose     print per-frame op counts to stderr.
 *
 * Input formats (auto-detected):
 *   * container  — records of [u16 LE chunk length][chunk bytes (6-byte v2
 *     header + payload)], the repo's stream-container convention;
 *   * raw chunks — concatenated [6-byte header + payload] with a FIXED
 *     payload capacity for non-final chunks (--chunk-payload N; the final
 *     chunk of a frame runs to the next header / EOF).
 *
 * Deterministic: fixed order, no timing, no sleeps, no randomness. Exit 0
 * on a clean run, 1 on input/parse errors, 2 on usage errors.
 *
 * Build: linked only against kdp_v2_decoder.c + kdp_v2_client.c — no raylib.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kdp_v2_client.h"
#include "kdp_v2_decoder.h"

typedef struct {
    const char *input;
    const char *out;   /* NULL => final PPM to stdout (parity-runner contract) */
    const char *every_dir;
    int frames_limit;
    long chunk_payload; /* > 0: raw fixed-capacity mode */
    bool round;
    bool verbose;
} options_t;

static void usage(const char *argv0) {
    fprintf(stderr,
            "usage: %s <file.kdp> [--out out.ppm] [--every DIR] [--frames N]\n"
            "                [--chunk-payload N] [--round] [--verbose]\n"
            "                [--no-presync-gate]\n",
            argv0);
}

/* ------------------------------------------------------------------ */
/* PPM writer                                                          */
/* ------------------------------------------------------------------ */

/* RGB565 -> RGB888 via bit replication, the fixture corpus convention
 * (tests/fixtures/kdp_v2/README.md "Golden generation method"). */
static void rgb565_to_rgb888(uint8_t out[3], uint16_t p) {
    unsigned int r5 = (p >> 11) & 0x1F;
    unsigned int g6 = (p >> 5) & 0x3F;
    unsigned int b5 = p & 0x1F;
    out[0] = (uint8_t)((r5 << 3) | (r5 >> 2));
    out[1] = (uint8_t)((g6 << 2) | (g6 >> 4));
    out[2] = (uint8_t)((b5 << 3) | (b5 >> 2));
}

/* Write one P6 PPM. When `path` is NULL the PPM goes to stdout (the parity
 * runner contract: tools/kdp_parity.py reserves stdout for the image and
 * reads diagnostics from stderr). Returns 0 on success. */
static int write_ppm(const char *path, const uint16_t *canvas, bool round_mask) {
    FILE *f = path != NULL ? fopen(path, "wb") : stdout;
    if (f == NULL) {
        fprintf(stderr, "cannot open %s\n", path);
        return -1;
    }
    fprintf(f, "P6\n%u %u\n255\n", KDP_V2_CANVAS_WIDTH, KDP_V2_CANVAS_HEIGHT);
    for (int y = 0; y < (int)KDP_V2_CANVAS_HEIGHT; y++) {
        for (int x = 0; x < (int)KDP_V2_CANVAS_WIDTH; x++) {
            size_t i = (size_t)y * KDP_V2_CANVAS_WIDTH + (size_t)x;
            uint8_t rgb[3];
            if (round_mask) {
                int dx = x - 120;
                int dy = y - 120;
                if (dx * dx + dy * dy > 120 * 120) {
                    rgb[0] = 0;
                    rgb[1] = 0;
                    rgb[2] = 0;
                } else {
                    rgb565_to_rgb888(rgb, canvas[i]);
                }
            } else {
                rgb565_to_rgb888(rgb, canvas[i]);
            }
            fwrite(rgb, 1, 3, f);
        }
    }
    if (f != stdout) {
        fclose(f);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Stream reading                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t off;
    long chunk_payload; /* raw mode fixed capacity, 0 = container */
} stream_t;

/* Read the next chunk (6-byte header + payload). Returns 0 at EOF,
 * -1 on parse error, 1 with out pointers set. */
static int next_chunk(stream_t *s, const uint8_t **chunk, size_t *chunk_len) {
    if (s->off >= s->len) {
        return 0;
    }
    if (s->chunk_payload > 0) {
        /* Raw fixed-capacity mode: header then payload. */
        if (s->off + KDP_V2_CHUNK_HEADER_SIZE > s->len) {
            return -1;
        }
        const uint8_t *hdr = s->data + s->off;
        kdp_v2_chunk_header_t h;
        if (!kdp_v2_parse_chunk_header(hdr, s->len - s->off, &h)) {
            return -1;
        }
        size_t payload;
        if (h.chunk_index + 1U < h.chunk_count) {
            payload = (size_t)s->chunk_payload;
        } else {
            /* Final chunk: payload runs to the next header or EOF. */
            payload = s->len - s->off - KDP_V2_CHUNK_HEADER_SIZE;
        }
        if (s->off + KDP_V2_CHUNK_HEADER_SIZE + payload > s->len) {
            return -1;
        }
        *chunk = hdr;
        *chunk_len = KDP_V2_CHUNK_HEADER_SIZE + payload;
        s->off += *chunk_len;
        return 1;
    }
    /* Container mode: [u16 LE length][chunk]. */
    if (s->off + 2U > s->len) {
        return -1;
    }
    uint16_t rec_len = (uint16_t)(s->data[s->off] | ((unsigned int)s->data[s->off + 1] << 8));
    if (rec_len < KDP_V2_CHUNK_HEADER_SIZE || s->off + 2U + rec_len > s->len) {
        return -1;
    }
    kdp_v2_chunk_header_t h;
    if (!kdp_v2_parse_chunk_header(s->data + s->off + 2U, rec_len, &h)) {
        return -1;
    }
    *chunk = s->data + s->off + 2U;
    *chunk_len = rec_len;
    s->off += 2U + rec_len;
    return 1;
}

/* ------------------------------------------------------------------ */

static int run(const options_t *opt) {
    FILE *f = fopen(opt->input, "rb");
    if (f == NULL) {
        fprintf(stderr, "cannot open %s\n", opt->input);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0 || (unsigned long)sz > 256UL * 1024UL * 1024UL) {
        fclose(f);
        fprintf(stderr, "input too large: %s\n", opt->input);
        return 1;
    }
    uint8_t *data = (uint8_t *)malloc((size_t)sz);
    if (data == NULL && sz > 0) {
        fclose(f);
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    size_t got = fread(data, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(data);
        fprintf(stderr, "short read on %s\n", opt->input);
        return 1;
    }

    stream_t s;
    s.data = data;
    s.len = got;
    s.off = 0;
    s.chunk_payload = opt->chunk_payload;

    kdp_v2_client_t client;
    kdp_v2_client_init(&client);
    /* A replay tool renders every frame that completes; the pre-sync gate
     * is a live-link behaviour. (--no-presync-gate is accepted and is the
     * default here.) */
    kdp_v2_client_force_sync(&client);

    const uint8_t *chunk = NULL;
    size_t chunk_len = 0;
    uint64_t chunks = 0;
    uint64_t presented = 0;
    uint64_t checkpoints = 0;
    int r;
    int rc = 0;
    while ((r = next_chunk(&s, &chunk, &chunk_len)) > 0) {
        chunks++;
        kdp_v2_event_t ev = kdp_v2_client_feed_chunk(&client, chunk, chunk_len);
        if (ev == KDP_V2_EVENT_FRAME_RENDERED || ev == KDP_V2_EVENT_CHECKPOINT_RENDERED) {
            if (ev == KDP_V2_EVENT_CHECKPOINT_RENDERED) {
                checkpoints++;
            }
            presented++;
            if (opt->every_dir != NULL) {
                char path[1024];
                snprintf(path, sizeof(path), "%s/frame_%llu.ppm", opt->every_dir,
                         (unsigned long long)presented);
                if (write_ppm(path, kdp_v2_client_canvas(&client), opt->round) != 0) {
                    rc = 1;
                    break;
                }
            }
            if (opt->verbose) {
                fprintf(stderr, "  frame %llu rendered: %llu ops\n",
                        (unsigned long long)presented,
                        (unsigned long long)kdp_v2_client_stats(&client)->ops_decoded);
            }
            if (opt->frames_limit > 0 && (int)presented >= opt->frames_limit) {
                break;
            }
        }
    }
    if (r < 0) {
        fprintf(stderr, "%s: parse error at offset %zu (bad container record or chunk)\n",
                opt->input, s.off);
        rc = 1;
    }

    /* Final canvas: stdout by default (parity-runner contract), else --out. */
    if (rc == 0) {
        if (write_ppm(opt->out, kdp_v2_client_canvas(&client), opt->round) != 0) {
            rc = 1;
        } else if (opt->out != NULL) {
            fprintf(stderr, "%s: wrote %s\n", opt->input, opt->out);
        }
    }

    const kdp_v2_stats_t *st = kdp_v2_client_stats(&client);
    fprintf(stderr, "%s: chunks=%llu presented=%llu checkpoints=%llu incomplete=%llu crc=%llu "
                    "resync=%llu ops=%llu%s\n",
            opt->input, (unsigned long long)chunks, (unsigned long long)presented,
            (unsigned long long)checkpoints, (unsigned long long)st->frames_incomplete,
            (unsigned long long)st->frames_crc_mismatch,
            (unsigned long long)st->resync_requests, (unsigned long long)st->ops_decoded,
            kdp_v2_client_synced(&client) ? " synced" : " NOT-synced");
    free(data);
    return rc;
}

int main(int argc, char **argv) {
    options_t opt;
    memset(&opt, 0, sizeof(opt));
    opt.chunk_payload = 0;

    if (argc < 2) {
        usage(argv[0]);
        return 2;
    }
    opt.input = argv[1];
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            opt.out = argv[++i];
        } else if (strcmp(argv[i], "--every") == 0 && i + 1 < argc) {
            opt.every_dir = argv[++i];
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            opt.frames_limit = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--chunk-payload") == 0 && i + 1 < argc) {
            opt.chunk_payload = atol(argv[++i]);
        } else if (strcmp(argv[i], "--round") == 0) {
            opt.round = true;
        } else if (strcmp(argv[i], "--verbose") == 0) {
            opt.verbose = true;
        } else if (strcmp(argv[i], "--no-presync-gate") == 0) {
            /* Accepted for compatibility; the replay tool always renders
             * every completing frame (the gate is a live-link behaviour). */
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    /* With no --out, the final PPM goes to stdout (parity-runner contract). */
    return run(&opt);
}
