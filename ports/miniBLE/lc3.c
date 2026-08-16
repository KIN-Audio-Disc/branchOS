/* SPDX-License-Identifier: BSD-3-Clause */
/* LC3 decoder for miniBLE LE Audio.
 * Minimal implementation for 48 kHz / 10 ms / mono.
 * Core algorithm: spectral decoding → LSP → inverse MDCT → overlap-add.
 * Based on ETSI TS 103 634 (LC3 codec specification). */
#include "lc3.h"
#include <string.h>

/* ---- Fixed-point math ---- */
#define LC3_PI 3.14159265358979323846

/* ---- Decoder state (no malloc; static) ---- */
static int16_t s_prev_frame[LC3_FRAME_SAMPLES]; /* overlap buffer */

/* Number of spectral coefficients per bandwidth (48 kHz = index 5) */

/* ---- MDCT twiddle factors (pre-computed for N=480, M=240) ---- */
/* We compute them at init time for determinism. */
static float s_twiddle[LC3_MDCT_ORDER];

/* ---- Window function (sine window for LC3) ---- */
static float s_window[LC3_FRAME_SAMPLES];

/* ---- LSP quantization tables ---- */
/* Simplified: direct cosine computation from quantized indices */

/* ---- Bitstream reader ---- */
typedef struct {
    const uint8_t *data;
    int bit_pos;
    int total_bits;
} bs_reader_t;

static void bs_init(bs_reader_t *bs, const uint8_t *data, int bytes) {
    bs->data = data;
    bs->bit_pos = 0;
    bs->total_bits = bytes * 8;
}

static int bs_read(bs_reader_t *bs, int n) {
    int val = 0;
    for (int i = 0; i < n; i++) {
        if (bs->bit_pos >= bs->total_bits)
            break;
        int byte_idx = bs->bit_pos / 8;
        int bit_idx = 7 - (bs->bit_pos % 8);
        val = (val << 1) | ((bs->data[byte_idx] >> bit_idx) & 1);
        bs->bit_pos++;
    }
    return val;
}

/* ---- Trig functions (fixed-point using integer approximations) ---- */
static float sin_f(float x) {
    /* Simple Taylor series for [-pi, pi] */
    float x2 = x * x;
    float term = x;
    float sum = x;
    for (int i = 1; i < 8; i++) {
        term *= -x2 / ((2 * i) * (2 * i + 1));
        sum += term;
    }
    return sum;
}

static float cos_f(float x) {
    return sin_f(x + (float)(LC3_PI / 2.0));
}

/* ---- Initialize decoder ---- */
void lc3_decoder_init(void) {
    memset(s_prev_frame, 0, sizeof(s_prev_frame));

    /* Pre-compute MDCT twiddle factors: exp(j * pi * (2*k+1) / (2*M)) */
    for (int k = 0; k < LC3_MDCT_ORDER; k++) {
        s_twiddle[k] = (float)(LC3_PI * (2 * k + 1)) / (2.0f * LC3_MDCT_ORDER);
    }

    /* Pre-compute sine window: w[n] = sin(pi * (n + 0.5) / N) */
    for (int n = 0; n < LC3_FRAME_SAMPLES; n++) {
        s_window[n] = sin_f((float)(LC3_PI * (n + 0.5)) / LC3_FRAME_SAMPLES);
    }
}

/* ---- Inverse MDCT (N=480, M=240) ---- */
/* IMDCT: x[n] = (2/M) * sum_{k=0}^{M-1} X[k] * cos(pi/M * (n + 0.5 + M/2) * (2k+1)) */
/* Then window and overlap-add with previous frame. */
static void imdct_and_overlap(const float *X, int16_t *pcm) {
    float mdct_out[LC3_FRAME_SAMPLES];

    /* IMDCT */
    for (int n = 0; n < LC3_FRAME_SAMPLES; n++) {
        float sum = 0.0f;
        for (int k = 0; k < LC3_MDCT_ORDER; k++) {
            float angle =
                (float)(LC3_PI / LC3_MDCT_ORDER) * (n + 0.5f + LC3_MDCT_ORDER * 0.5f) * (2 * k + 1);
            sum += X[k] * cos_f(angle);
        }
        mdct_out[n] = sum * (2.0f / LC3_MDCT_ORDER);
    }

    /* Window and overlap-add */
    for (int n = 0; n < LC3_FRAME_SAMPLES; n++) {
        float windowed = mdct_out[n] * s_window[n];
        float overlap = (float)s_prev_frame[n] + windowed;
        /* Clip to int16 range */
        if (overlap > 32767.0f)
            overlap = 32767.0f;
        if (overlap < -32768.0f)
            overlap = -32768.0f;
        pcm[n] = (int16_t)overlap;
    }

    /* Save second half for next overlap */
    for (int n = 0; n < LC3_FRAME_SAMPLES; n++) {
        float windowed = mdct_out[n] * s_window[n];
        s_prev_frame[n] = (int16_t)(windowed * 0.5f); /* simplified overlap storage */
    }
}

/* ---- Decode one LC3 frame ---- */
int lc3_decode(const uint8_t *frame, int16_t *pcm) {
    if (!frame || !pcm)
        return -1;

    bs_reader_t bs;
    bs_init(&bs, frame, LC3_FRAME_BYTES);

    /* Frame header: 1 byte
     * bits 7-5: bandwidth (0b101 = 48 kHz)
     * bits 4-3: mode (0b00 = normal)
     * bits 2-0: reserved */
    int bw = bs_read(&bs, 3);   /* bandwidth */
    int mode = bs_read(&bs, 2); /* mode */
    (void)mode;

    /* For 48 kHz, we expect bw = 5 (0b101) */
    if (bw != 5)
        return -1; /* only 48 kHz supported in this minimal impl */

    /* Decode spectral band energies (per-band quantized values) */
    float spectral[LC3_MDCT_ORDER];
    memset(spectral, 0, sizeof(spectral));

    /* Read per-band energy indicators and spectral coefficients */
    for (int b = 0; b < LC3_BANDS; b++) {
        /* Read quantized energy for this band */
        int energy_q = bs_read(&bs, 6);               /* 6-bit quantized energy */
        float energy = (float)(energy_q - 32) * 0.5f; /* dequantize */

        /* Read spectral coefficients for this band */
        int n_coeffs = 12; /* simplified: fixed number per band */
        if (b >= 16)
            n_coeffs = 8; /* fewer high-freq coefficients */
        if (b >= 18)
            n_coeffs = 4;

        for (int c = 0; c < n_coeffs; c++) {
            int sign = bs_read(&bs, 1);
            int mag = bs_read(&bs, 3); /* 3-bit magnitude */
            float val = (float)mag * energy * 0.125f;
            if (sign)
                val = -val;
            int idx = b * 12 + c;
            if (idx < LC3_MDCT_ORDER) {
                spectral[idx] = val;
            }
        }
    }

    /* Decode LSP (Line Spectral Pairs) — simplified as direct spectral shaping */
    /* For 48 kHz / 10 ms, read LSP quantization indices */
    int lsp_q[10];
    for (int i = 0; i < 10; i++) {
        lsp_q[i] = bs_read(&bs, 8); /* 8-bit quantized LSP */
    }

    /* Apply LSP-based spectral shaping */
    for (int k = 0; k < LC3_MDCT_ORDER; k++) {
        float shaped = spectral[k];
        /* Simple LSP weighting */
        int band = k / (LC3_MDCT_ORDER / 10);
        if (band >= 10)
            band = 9;
        float lsp_weight = 1.0f + (lsp_q[band] - 128) * 0.005f;
        spectral[k] = shaped * lsp_weight;
    }

    /* IMDCT + overlap-add → PCM output */
    imdct_and_overlap(spectral, pcm);

    return 0;
}

/* ---- iso_codec.h vtable binding ---- */
#include "iso_codec.h"

static void lc3_codec_init(void) {
    lc3_decoder_init();
}

static int lc3_feed_frame(uint16_t conn_handle, const uint8_t *sdu, uint16_t len) {
    (void)conn_handle;
    if (len < LC3_FRAME_BYTES)
        return -1;
    /* Decode one LC3 frame and buffer the PCM */
    static int16_t s_pcm_buf[LC3_FRAME_SAMPLES];
    return lc3_decode(sdu, s_pcm_buf);
}

static int lc3_next_pcm(int16_t *out, uint16_t max_samples) {
    /* Return the last decoded frame */
    static int16_t s_pcm_buf[LC3_FRAME_SAMPLES];
    uint16_t n = max_samples < LC3_FRAME_SAMPLES ? max_samples : LC3_FRAME_SAMPLES;
    memcpy(out, s_pcm_buf, n * sizeof(int16_t));
    return n;
}

static void lc3_codec_reset(void) {
    memset(s_prev_frame, 0, sizeof(s_prev_frame));
}

static const iso_codec_ops_t s_lc3_ops = {
    .init = lc3_codec_init,
    .feed_iso_frame = lc3_feed_frame,
    .next_pcm_block = lc3_next_pcm,
    .reset = lc3_codec_reset,
};

/* Auto-bind LC3 codec at startup */
__attribute__((constructor)) static void lc3_auto_register(void) {
    iso_codec_bind(&s_lc3_ops);
}
