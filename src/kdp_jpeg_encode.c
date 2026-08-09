/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Minimal baseline JPEG encoder for KIN cover art.
 *
 * Encodes RGB565 pixels into SOF0 baseline JPEG. 4:2:0 subsampling,
 * Huffman coding, integer-only, no malloc.
 */
#include "kdp_jpeg_encode.h"
#include <string.h>

/* ---- Standard JPEG tables ---- */

/* Luminance quantization table (quality 50 base). */
static const uint8_t std_luma_qt[64] = {
    16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,
    14, 13, 16, 24, 40,  57,  69,  56,  14, 17, 22, 29, 51,  87,  80,  62,
    18, 22, 37, 56, 68,  109, 103, 77,  24, 35, 55, 64, 81,  104, 113, 92,
    49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};

/* Chrominance quantization table (quality 50 base). */
static const uint8_t std_chroma_qt[64] = {
    17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99,
    99, 99, 47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99};

/* Standard luminance DC Huffman counts/symbols. */
static const uint8_t std_luma_dc_counts[16] = {0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t std_luma_dc_syms[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};

/* Standard luminance AC Huffman counts/symbols. */
static const uint8_t std_luma_ac_counts[16] = {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 125};
static const uint8_t std_luma_ac_syms[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61,
    0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52,
    0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25,
    0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45,
    0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64,
    0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83,
    0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
    0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6,
    0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3,
    0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8,
    0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};

/* Standard chrominance DC Huffman. */
static const uint8_t std_chroma_dc_counts[16] = {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0};
static const uint8_t std_chroma_dc_syms[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};

/* Standard chrominance AC Huffman. */
static const uint8_t std_chroma_ac_counts[16] = {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 119};
static const uint8_t std_chroma_ac_syms[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61,
    0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33,
    0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18,
    0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44,
    0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63,
    0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a,
    0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
    0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4,
    0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca,
    0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7,
    0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};

/* ---- Zigzag ---- */
static const uint8_t ZZ[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
                               12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                               35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
                               58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

/* ---- Bit writer ---- */
typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t pos;
    uint8_t acc;
    uint8_t bits;
    bool overflow;
} bitwriter_t;

static void bw_init(bitwriter_t *w, uint8_t *buf, size_t cap) {
    w->buf = buf;
    w->cap = cap;
    w->pos = 0;
    w->acc = 0;
    w->bits = 0;
    w->overflow = false;
}

static void bw_write_byte(bitwriter_t *w, uint8_t v) {
    if (w->pos >= w->cap) {
        w->overflow = true;
        return;
    }
    w->buf[w->pos++] = v;
}

static void bw_write_u16be(bitwriter_t *w, uint16_t v) {
    bw_write_byte(w, (uint8_t)(v >> 8));
    bw_write_byte(w, (uint8_t)(v & 0xFF));
}

static void bw_bits(bitwriter_t *w, uint32_t code, uint8_t len) {
    uint8_t i;
    for (i = 0; i < len; i++) {
        w->acc = (uint8_t)((w->acc << 1) | ((code >> (len - 1 - i)) & 1));
        w->bits++;
        if (w->bits == 8) {
            bw_write_byte(w, w->acc);
            if (w->acc == 0xFF)
                bw_write_byte(w, 0x00);
            w->acc = 0;
            w->bits = 0;
        }
    }
}

static void bw_flush(bitwriter_t *w) {
    if (w->bits > 0) {
        w->acc = (uint8_t)(w->acc << (8 - w->bits));
        bw_write_byte(w, w->acc);
        w->acc = 0;
        w->bits = 0;
    }
}

/* ---- Build Huffman table for encoding ---- */

typedef struct {
    uint8_t counts[16]; /* #codes per bit length */
    uint8_t symbols[256];
    uint16_t codes[256]; /* canonical codes */
    uint8_t nsyms;
    uint8_t maxbits;
} enc_huff_t;

static void enc_huff_build(enc_huff_t *h, const uint8_t *dc_counts, const uint8_t *dc_syms,
                           int nsyms) {
    uint16_t code = 0;
    uint16_t si = 0;
    uint8_t i;
    memcpy(h->counts, dc_counts, 16);
    memcpy(h->symbols, dc_syms, (size_t)nsyms);
    h->nsyms = (uint8_t)nsyms;
    h->maxbits = 0;
    for (i = 0; i < 16; i++) {
        uint8_t j;
        if (dc_counts[i] && (i + 1) > h->maxbits)
            h->maxbits = (uint8_t)(i + 1);
        for (j = 0; j < dc_counts[i]; j++) {
            h->codes[si] = code;
            code++;
            si++;
        }
        code = (uint16_t)(code << 1);
    }
}

/* Find symbol index for a value. */
static int enc_huff_find(const enc_huff_t *h, uint8_t sym) {
    uint8_t i;
    for (i = 0; i < h->nsyms; i++) {
        if (h->symbols[i] == sym)
            return i;
    }
    return -1;
}

/* ---- DCT (integer) ---- */

/* Forward DCT, 8×8 block. Input: int16_t[64], output: int16_t[64]. */
/* Canonical Loeffler 8×8 FDCT (libjpeg jfdctint.c, DCT_ISLOW). Output is
 * 8× the true DCT (the factor is removed by quantization, matching the
 * decoder IDCT's final /8). Verified against the reference. */

#define FDCT_CONST_BITS 13
#define FDCT_PASS1_BITS 2

#define FIX_F_0_298631336 2446
#define FIX_F_0_390180644 3196
#define FIX_F_0_541196100 4433
#define FIX_F_0_765366865 6270
#define FIX_F_0_899976223 7373
#define FIX_F_1_175875602 9633
#define FIX_F_1_501321110 12299
#define FIX_F_1_847759065 15137
#define FIX_F_1_961570560 16069
#define FIX_F_2_053119869 16819
#define FIX_F_2_562915447 20995
#define FIX_F_3_072711026 25172

static void fdct8(const int16_t in[64], int16_t out[64]) {
    int32_t data[64];
    int ctr, i;

    for (i = 0; i < 64; i++)
        data[i] = (int32_t)in[i];

    /* Pass 1: process rows. */
    for (ctr = 0; ctr < 8; ctr++) {
        int32_t *dp = data + ctr * 8;
        int32_t tmp0, tmp1, tmp2, tmp3, tmp4, tmp5, tmp6, tmp7;
        int32_t tmp10, tmp11, tmp12, tmp13;
        int32_t z1, z2, z3, z4, z5;

        tmp0 = dp[0] + dp[7];
        tmp7 = dp[0] - dp[7];
        tmp1 = dp[1] + dp[6];
        tmp6 = dp[1] - dp[6];
        tmp2 = dp[2] + dp[5];
        tmp5 = dp[2] - dp[5];
        tmp3 = dp[3] + dp[4];
        tmp4 = dp[3] - dp[4];

        /* Even part */
        tmp10 = tmp0 + tmp3;
        tmp13 = tmp0 - tmp3;
        tmp11 = tmp1 + tmp2;
        tmp12 = tmp1 - tmp2;

        dp[0] = (int32_t)((uint32_t)(tmp10 + tmp11) << FDCT_PASS1_BITS);
        dp[4] = (int32_t)((uint32_t)(tmp10 - tmp11) << FDCT_PASS1_BITS);

        z1 = (tmp12 + tmp13) * FIX_F_0_541196100;
        dp[2] = (z1 + tmp13 * FIX_F_0_765366865 + (1 << (FDCT_CONST_BITS - FDCT_PASS1_BITS - 1))) >>
                (FDCT_CONST_BITS - FDCT_PASS1_BITS);
        dp[6] =
            (z1 + tmp12 * (-FIX_F_1_847759065) + (1 << (FDCT_CONST_BITS - FDCT_PASS1_BITS - 1))) >>
            (FDCT_CONST_BITS - FDCT_PASS1_BITS);

        /* Odd part */
        z1 = tmp4 + tmp7;
        z2 = tmp5 + tmp6;
        z3 = tmp4 + tmp6;
        z4 = tmp5 + tmp7;
        z5 = (z3 + z4) * FIX_F_1_175875602;

        tmp4 = tmp4 * FIX_F_0_298631336;
        tmp5 = tmp5 * FIX_F_2_053119869;
        tmp6 = tmp6 * FIX_F_3_072711026;
        tmp7 = tmp7 * FIX_F_1_501321110;
        z1 = z1 * (-FIX_F_0_899976223);
        z2 = z2 * (-FIX_F_2_562915447);
        z3 = z3 * (-FIX_F_1_961570560);
        z4 = z4 * (-FIX_F_0_390180644);

        z3 += z5;
        z4 += z5;

        dp[7] = (tmp4 + z1 + z3 + (1 << (FDCT_CONST_BITS - FDCT_PASS1_BITS - 1))) >>
                (FDCT_CONST_BITS - FDCT_PASS1_BITS);
        dp[5] = (tmp5 + z2 + z4 + (1 << (FDCT_CONST_BITS - FDCT_PASS1_BITS - 1))) >>
                (FDCT_CONST_BITS - FDCT_PASS1_BITS);
        dp[3] = (tmp6 + z2 + z3 + (1 << (FDCT_CONST_BITS - FDCT_PASS1_BITS - 1))) >>
                (FDCT_CONST_BITS - FDCT_PASS1_BITS);
        dp[1] = (tmp7 + z1 + z4 + (1 << (FDCT_CONST_BITS - FDCT_PASS1_BITS - 1))) >>
                (FDCT_CONST_BITS - FDCT_PASS1_BITS);
    }

    /* Pass 2: process columns, remove PASS1_BITS, leave 8× overall. */
    for (ctr = 0; ctr < 8; ctr++) {
        int32_t tmp0, tmp1, tmp2, tmp3, tmp4, tmp5, tmp6, tmp7;
        int32_t tmp10, tmp11, tmp12, tmp13;
        int32_t z1, z2, z3, z4, z5;

        tmp0 = data[ctr + 0] + data[ctr + 56];
        tmp7 = data[ctr + 0] - data[ctr + 56];
        tmp1 = data[ctr + 8] + data[ctr + 48];
        tmp6 = data[ctr + 8] - data[ctr + 48];
        tmp2 = data[ctr + 16] + data[ctr + 40];
        tmp5 = data[ctr + 16] - data[ctr + 40];
        tmp3 = data[ctr + 24] + data[ctr + 32];
        tmp4 = data[ctr + 24] - data[ctr + 32];

        tmp10 = tmp0 + tmp3;
        tmp13 = tmp0 - tmp3;
        tmp11 = tmp1 + tmp2;
        tmp12 = tmp1 - tmp2;

        /* All outputs: divide by 8. The pass-2 sums carry an extra 8×
         * factor (8 rows × 8 columns); the decoder IDCT expects coefficients
         * at 8× the true DCT, so we divide the 64× pass-2 result by 8. */
        out[ctr + 0] =
            (int16_t)((tmp10 + tmp11 + (1 << (FDCT_PASS1_BITS + 2))) >> (FDCT_PASS1_BITS + 3));
        out[ctr + 32] =
            (int16_t)((tmp10 - tmp11 + (1 << (FDCT_PASS1_BITS + 2))) >> (FDCT_PASS1_BITS + 3));

        z1 = (tmp12 + tmp13) * FIX_F_0_541196100;
        out[ctr + 16] = (int16_t)((z1 + tmp13 * FIX_F_0_765366865 +
                                   (1 << (FDCT_CONST_BITS + FDCT_PASS1_BITS + 2))) >>
                                  (FDCT_CONST_BITS + FDCT_PASS1_BITS + 3));
        out[ctr + 48] = (int16_t)((z1 + tmp12 * (-FIX_F_1_847759065) +
                                   (1 << (FDCT_CONST_BITS + FDCT_PASS1_BITS + 2))) >>
                                  (FDCT_CONST_BITS + FDCT_PASS1_BITS + 3));

        z1 = tmp4 + tmp7;
        z2 = tmp5 + tmp6;
        z3 = tmp4 + tmp6;
        z4 = tmp5 + tmp7;
        z5 = (z3 + z4) * FIX_F_1_175875602;

        tmp4 = tmp4 * FIX_F_0_298631336;
        tmp5 = tmp5 * FIX_F_2_053119869;
        tmp6 = tmp6 * FIX_F_3_072711026;
        tmp7 = tmp7 * FIX_F_1_501321110;
        z1 = z1 * (-FIX_F_0_899976223);
        z2 = z2 * (-FIX_F_2_562915447);
        z3 = z3 * (-FIX_F_1_961570560);
        z4 = z4 * (-FIX_F_0_390180644);

        z3 += z5;
        z4 += z5;

        out[ctr + 56] =
            (int16_t)((tmp4 + z1 + z3 + (1 << (FDCT_CONST_BITS + FDCT_PASS1_BITS + 2))) >>
                      (FDCT_CONST_BITS + FDCT_PASS1_BITS + 3));
        out[ctr + 40] =
            (int16_t)((tmp5 + z2 + z4 + (1 << (FDCT_CONST_BITS + FDCT_PASS1_BITS + 2))) >>
                      (FDCT_CONST_BITS + FDCT_PASS1_BITS + 3));
        out[ctr + 24] =
            (int16_t)((tmp6 + z2 + z3 + (1 << (FDCT_CONST_BITS + FDCT_PASS1_BITS + 2))) >>
                      (FDCT_CONST_BITS + FDCT_PASS1_BITS + 3));
        out[ctr + 8] =
            (int16_t)((tmp7 + z1 + z4 + (1 << (FDCT_CONST_BITS + FDCT_PASS1_BITS + 2))) >>
                      (FDCT_CONST_BITS + FDCT_PASS1_BITS + 3));
    }
}

/* ---- Quantize ---- */
/* The FDCT output is 8× the true DCT (libjpeg convention); the standard
 * quantizer tables apply directly. Output is written in ZIGZAG order:
 * out[zz] holds the quantized coefficient of natural position ZZ[zz],
 * which is the order the AC entropy coder consumes. */
static void quantize(const int16_t dct[64], const uint8_t qt[64], int16_t out[64]) {
    uint8_t zz;
    for (zz = 0; zz < 64; zz++) {
        uint8_t n = ZZ[zz]; /* natural position of zigzag zz */
        int32_t v = (int32_t)dct[n];
        int32_t q = (int32_t)qt[n];
        if (v >= 0)
            out[zz] = (int16_t)((v + q / 2) / q);
        else
            out[zz] = (int16_t)((v - q / 2) / q);
    }
}

/* ---- RGB565 → YCbCr ---- */
static inline void rgb565_to_ycbcr(uint16_t px, int *y, int *cb, int *cr) {
    int r = (px >> 11) & 0x1F;
    int g = (px >> 5) & 0x3F;
    int b = px & 0x1F;
    /* Scale 5/6/5 to 8-bit. */
    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    *y = ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16;
    *cb = ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128;
    *cr = ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128;
}

/* ---- Quality → scaled quantization tables ---- */
static void scale_qt(const uint8_t base[64], uint8_t quality, uint8_t out[64]) {
    int q = (quality < 1) ? 1 : (quality > 100 ? 100 : quality);
    int s = (q < 50) ? (5000 / q) : (200 - 2 * q);
    uint8_t i;
    for (i = 0; i < 64; i++) {
        int v = (base[i] * s + 50) / 100;
        if (v < 1)
            v = 1;
        if (v > 255)
            v = 255;
        out[i] = (uint8_t)v;
    }
}

/* ---- JPEG marker writing ---- */
static void write_soi(bitwriter_t *w) {
    bw_write_u16be(w, 0xFFD8);
}

static void write_app0(bitwriter_t *w) {
    bw_write_u16be(w, 0xFFE0);
    bw_write_u16be(w, 16);
    bw_write_byte(w, 'J');
    bw_write_byte(w, 'F');
    bw_write_byte(w, 'I');
    bw_write_byte(w, 'F');
    bw_write_byte(w, 0);
    bw_write_byte(w, 1);
    bw_write_byte(w, 1);
    bw_write_byte(w, 0);
    bw_write_byte(w, 0);
    bw_write_byte(w, 1);
    bw_write_byte(w, 0);
    bw_write_byte(w, 1);
    bw_write_byte(w, 0);
    bw_write_byte(w, 0);
}

static void write_dqt(bitwriter_t *w, uint8_t id, const uint8_t qt[64]) {
    uint8_t i;
    bw_write_u16be(w, 0xFFDB);
    bw_write_u16be(w, 67);
    bw_write_byte(w, id);
    /* JPEG stores quantization tables in zigzag order. */
    for (i = 0; i < 64; i++)
        bw_write_byte(w, qt[ZZ[i]]);
}

static void write_sof0(bitwriter_t *w, uint16_t width, uint16_t height) {
    bw_write_u16be(w, 0xFFC0);
    bw_write_u16be(w, 17); /* 2 + 1 + 2 + 2 + 1 + 3×3 (3 components) */
    bw_write_byte(w, 8);   /* precision */
    bw_write_u16be(w, height);
    bw_write_u16be(w, width);
    bw_write_byte(w, 3); /* 3 components */
    /* Component 1: Y, 2×2 sampling, QT 0 */
    bw_write_byte(w, 1);
    bw_write_byte(w, 0x22);
    bw_write_byte(w, 0);
    /* Component 2: Cb, 1×1 sampling, QT 1 */
    bw_write_byte(w, 2);
    bw_write_byte(w, 0x11);
    bw_write_byte(w, 1);
    /* Component 3: Cr, 1×1 sampling, QT 1 */
    bw_write_byte(w, 3);
    bw_write_byte(w, 0x11);
    bw_write_byte(w, 1);
}

static void write_dht(bitwriter_t *w, uint8_t tc_th, const uint8_t counts[16], const uint8_t *syms,
                      uint8_t nsyms) {
    uint8_t i;
    bw_write_u16be(w, 0xFFC4);
    bw_write_u16be(w, (uint16_t)(2 + 1 + 16 + nsyms)); /* L: hdr + TcTh + counts + syms */
    bw_write_byte(w, tc_th);
    for (i = 0; i < 16; i++)
        bw_write_byte(w, counts[i]);
    for (i = 0; i < nsyms; i++)
        bw_write_byte(w, syms[i]);
}

static void write_sos(bitwriter_t *w) {
    bw_write_u16be(w, 0xFFDA);
    bw_write_u16be(w, 12); /* 2 + 1(Ns) + 3*2(comps) + Ss + Se + AhAl */
    bw_write_byte(w, 3);   /* 3 components */
    bw_write_byte(w, 1);
    bw_write_byte(w, 0x00); /* Y: DC=0, AC=0 */
    bw_write_byte(w, 2);
    bw_write_byte(w, 0x11); /* Cb: DC=1, AC=1 */
    bw_write_byte(w, 3);
    bw_write_byte(w, 0x11); /* Cr: DC=1, AC=1 */
    bw_write_byte(w, 0);    /* Ss */
    bw_write_byte(w, 63);   /* Se */
    bw_write_byte(w, 0);    /* Ah/Al */
}

static void write_eoi(bitwriter_t *w) {
    bw_write_u16be(w, 0xFFD9);
}

/* ---- Encode one block ---- */
static void encode_dc_block(bitwriter_t *w, int16_t val, int *prev_dc, const enc_huff_t *huff) {
    int diff = val - *prev_dc;
    *prev_dc = val;
    uint16_t absdiff;
    uint8_t size;
    int idx;

    if (diff == 0) {
        /* Emit DC symbol 0 (size 0). */
        idx = enc_huff_find(huff, 0);
        if (idx >= 0) {
            uint8_t blen = 0;
            uint16_t si = 0;
            uint8_t k, j;
            for (k = 0; k < 16; k++) {
                for (j = 0; j < huff->counts[k]; j++) {
                    if (si == (uint16_t)idx) {
                        blen = k + 1;
                        goto dc_zero;
                    }
                    si++;
                }
            }
        dc_zero:
            if (blen > 0)
                bw_bits(w, huff->codes[idx], blen);
        }
        return;
    }

    absdiff = diff < 0 ? -diff : diff;
    /* Determine bit length. */
    size = 0;
    {
        uint16_t v = (uint16_t)absdiff;
        while (v) {
            size++;
            v >>= 1;
        }
    }

    /* Find Huffman code for this size category. If the difference exceeds
     * the largest encodable category (size=11, absdiff=2047), clamp it so
     * the bitstream stays aligned. A silently-dropped DC would make the
     * decoder read the next block's bits as this block's. */
    if (size > 11) {
        diff = (diff >= 0) ? 2047 : -2047;
        absdiff = 2047;
        size = 11;
    }
    idx = enc_huff_find(huff, size);
    if (idx < 0)
        return;
    /* Reconstruct bit length for this symbol. */
    {
        uint32_t code = huff->codes[idx];
        uint8_t blen = 0;
        uint8_t k;
        uint16_t si = 0;
        for (k = 0; k < 16; k++) {
            uint8_t j;
            for (j = 0; j < huff->counts[k]; j++) {
                if (si == (uint16_t)idx) {
                    blen = k + 1;
                    goto found;
                }
                si++;
            }
        }
    found:
        if (blen == 0)
            return;
        bw_bits(w, code, blen);
    }

    /* Write additional bits. */
    if (diff >= 0) {
        bw_bits(w, (uint32_t)diff, size);
    } else {
        bw_bits(w, (uint32_t)((1 << size) - 1 + diff), size);
    }
}

static void encode_ac_block(bitwriter_t *w, const int16_t coeffs[64], const enc_huff_t *ac_huff) {
    int last_nonzero = -1;
    int i;
    uint8_t k;

    for (i = 63; i > 0; i--) {
        if (coeffs[i] != 0) {
            last_nonzero = i;
            break;
        }
    }
    if (last_nonzero < 0) {
        /* EOB */
        int idx = enc_huff_find(ac_huff, 0x00);
        if (idx >= 0) {
            uint8_t blen = 0;
            uint16_t si = 0;
            uint8_t m;
            for (m = 0; m < 16; m++) {
                uint8_t j;
                for (j = 0; j < ac_huff->counts[m]; j++) {
                    if (si == (uint16_t)idx) {
                        blen = m + 1;
                        goto eob_found;
                    }
                    si++;
                }
            }
        eob_found:
            if (blen > 0)
                bw_bits(w, ac_huff->codes[idx], blen);
        }
        return;
    }

    i = 1;
    while (i <= last_nonzero) {
        int val = coeffs[i];
        uint8_t run = 0;
        uint8_t sz;
        int absval;
        int sym_idx;
        uint8_t blen;
        uint16_t si;

        while (val == 0 && i <= last_nonzero) {
            run++;
            i++;
            if (i <= last_nonzero)
                val = coeffs[i];
        }
        if (i > last_nonzero)
            break;
        if (run > 15) {
            /* Emit ZRL codes (0xF0) for each group of 16 zeros. */
            while (run > 15) {
                sym_idx = enc_huff_find(ac_huff, 0xF0);
                if (sym_idx >= 0) {
                    blen = 0;
                    si = 0;
                    for (k = 0; k < 16; k++) {
                        uint8_t j;
                        for (j = 0; j < ac_huff->counts[k]; j++) {
                            if (si == (uint16_t)sym_idx) {
                                blen = k + 1;
                                goto zrl;
                            }
                            si++;
                        }
                    }
                zrl:
                    if (blen > 0)
                        bw_bits(w, ac_huff->codes[sym_idx], blen);
                }
                run -= 16;
            }
            /* Fall through: emit the coefficient with remaining run. */
        }

        absval = val < 0 ? -val : val;
        sz = 0;
        {
            uint16_t v = (uint16_t)absval;
            while (v) {
                sz++;
                v >>= 1;
            }
        }

        /* Encode run/size symbol. If the coefficient magnitude exceeds the
         * largest encodable category (sz=10, absval=1023), clamp it. JPEG
         * quantization makes this rare, but a clamped coefficient keeps the
         * bitstream valid where a skipped one would corrupt run-length
         * alignment (the decoder would read the wrong position). */
        {
            uint8_t sym = (uint8_t)((run << 4) | sz);
            sym_idx = enc_huff_find(ac_huff, sym);
        }
        if (sym_idx < 0) {
            /* Clamp to the largest representable magnitude (sz=10). */
            if (absval > 1023) {
                val = (val >= 0) ? 1023 : -1023;
                absval = 1023;
                sz = 10;
                sym_idx = enc_huff_find(ac_huff, (uint8_t)((run << 4) | sz));
            }
            if (sym_idx < 0) {
                i++;
                continue;
            }
        }

        blen = 0;
        si = 0;
        for (k = 0; k < 16; k++) {
            uint8_t j;
            for (j = 0; j < ac_huff->counts[k]; j++) {
                if (si == (uint16_t)sym_idx) {
                    blen = k + 1;
                    goto ac_found;
                }
                si++;
            }
        }
    ac_found:
        if (blen > 0)
            bw_bits(w, ac_huff->codes[sym_idx], blen);

        /* Additional bits. */
        if (val >= 0)
            bw_bits(w, (uint32_t)val, sz);
        else
            bw_bits(w, (uint32_t)((1 << sz) - 1 + val), sz);

        i++;
    }

    /* EOB if not all trailing zeros were consumed. */
    if (last_nonzero < 63) {
        int idx = enc_huff_find(ac_huff, 0x00);
        if (idx >= 0) {
            uint8_t blen = 0;
            uint16_t si = 0;
            for (k = 0; k < 16; k++) {
                uint8_t j;
                for (j = 0; j < ac_huff->counts[k]; j++) {
                    if (si == (uint16_t)idx) {
                        blen = k + 1;
                        goto eob2;
                    }
                    si++;
                }
            }
        eob2:
            if (blen > 0)
                bw_bits(w, ac_huff->codes[idx], blen);
        }
    }
}

/* ---- Public API ---- */

size_t kdp_jpeg_encode_max_size(uint16_t w, uint16_t h, uint8_t quality) {
    (void)quality;
    /* Worst case: every pixel is a non-zero coefficient. */
    return (size_t)w * (size_t)h * 3 + 1024;
}

bool kdp_jpeg_encode(const uint16_t *rgb565, uint16_t w, uint16_t h, uint8_t quality, uint8_t *out,
                     size_t cap, size_t *out_size) {
    bitwriter_t bw;
    uint8_t luma_qt[64], chroma_qt[64];
    enc_huff_t luma_dc, luma_ac, chroma_dc, chroma_ac;
    int prev_y_dc = 0, prev_cb_dc = 0, prev_cr_dc = 0;
    uint16_t mcu_cols, mcu_rows;
    uint16_t mx, my;

    if (!rgb565 || !out || cap < 256 || !out_size)
        return false;
    /* w/h are uint16_t by contract, so the only invalid dimension is 0. */
    if (w == 0 || h == 0)
        return false;

    bw_init(&bw, out, cap);

    /* Scale quantization tables. */
    scale_qt(std_luma_qt, quality, luma_qt);
    scale_qt(std_chroma_qt, quality, chroma_qt);

    /* Build Huffman tables. */
    enc_huff_build(&luma_dc, std_luma_dc_counts, std_luma_dc_syms, 12);
    enc_huff_build(&luma_ac, std_luma_ac_counts, std_luma_ac_syms, 162);
    enc_huff_build(&chroma_dc, std_chroma_dc_counts, std_chroma_dc_syms, 12);
    enc_huff_build(&chroma_ac, std_chroma_ac_counts, std_chroma_ac_syms, 162);

    /* Write headers. */
    write_soi(&bw);
    write_app0(&bw);
    write_dqt(&bw, 0, luma_qt);
    write_dqt(&bw, 1, chroma_qt);
    write_sof0(&bw, w, h);
    write_dht(&bw, 0x00, std_luma_dc_counts, std_luma_dc_syms, 12);
    write_dht(&bw, 0x10, std_luma_ac_counts, std_luma_ac_syms, 162);
    write_dht(&bw, 0x01, std_chroma_dc_counts, std_chroma_dc_syms, 12);
    write_dht(&bw, 0x11, std_chroma_ac_counts, std_chroma_ac_syms, 162);
    write_sos(&bw);

    /* MCU: 16×16 for 4:2:0. */
    mcu_cols = (w + 15) / 16;
    mcu_rows = (h + 15) / 16;

    for (my = 0; my < mcu_rows; my++) {
        for (mx = 0; mx < mcu_cols; mx++) {
            int yblock, cbcr;
            int16_t y_dct[4][64], cb_dct[64], cr_dct[64];
            int16_t y_q[4][64], cb_q[64], cr_q[64];

            for (yblock = 0; yblock < 4; yblock++) {
                int by = yblock / 2;
                int bx = yblock % 2;
                int16_t block[64];

                /* Extract 8×8 block from RGB565, convert to Y. */
                for (int py = 0; py < 8; py++) {
                    for (int px = 0; px < 8; px++) {
                        int src_x = (int)mx * 16 + bx * 8 + px;
                        int src_y = (int)my * 16 + by * 8 + py;
                        int y, cb, cr;
                        if (src_x >= (int)w)
                            src_x = (int)w - 1;
                        if (src_y >= (int)h)
                            src_y = (int)h - 1;
                        rgb565_to_ycbcr(rgb565[src_y * w + src_x], &y, &cb, &cr);
                        block[py * 8 + px] = (int16_t)(y - 128);
                    }
                }
                fdct8(block, y_dct[yblock]);
                quantize(y_dct[yblock], luma_qt, y_q[yblock]);
            }

            /* Extract 8×8 Cb/Cr blocks (averaging 2×2 luma samples). */
            for (cbcr = 0; cbcr < 2; cbcr++) {
                int16_t block[64];
                for (int py = 0; py < 8; py++) {
                    for (int px = 0; px < 8; px++) {
                        int sum = 0, cnt = 0;
                        for (int dy = 0; dy < 2; dy++) {
                            for (int dx = 0; dx < 2; dx++) {
                                int src_x = (int)mx * 16 + px * 2 + dx;
                                int src_y = (int)my * 16 + py * 2 + dy;
                                int y, cb, cr;
                                if (src_x >= (int)w)
                                    src_x = (int)w - 1;
                                if (src_y >= (int)h)
                                    src_y = (int)h - 1;
                                rgb565_to_ycbcr(rgb565[src_y * w + src_x], &y, &cb, &cr);
                                sum += cbcr == 0 ? cb : cr;
                                cnt++;
                            }
                        }
                        block[py * 8 + px] = (int16_t)((sum / cnt) - 128);
                    }
                }
                if (cbcr == 0) {
                    fdct8(block, cb_dct);
                    quantize(cb_dct, chroma_qt, cb_q);
                } else {
                    fdct8(block, cr_dct);
                    quantize(cr_dct, chroma_qt, cr_q);
                }
            }

            /* Encode Y blocks. */
            for (yblock = 0; yblock < 4; yblock++) {
                encode_dc_block(&bw, y_q[yblock][0], &prev_y_dc, &luma_dc);
                encode_ac_block(&bw, y_q[yblock], &luma_ac);
            }
            /* Encode Cb, Cr. */
            encode_dc_block(&bw, cb_q[0], &prev_cb_dc, &chroma_dc);
            encode_ac_block(&bw, cb_q, &chroma_ac);
            encode_dc_block(&bw, cr_q[0], &prev_cr_dc, &chroma_dc);
            encode_ac_block(&bw, cr_q, &chroma_ac);

            if (bw.overflow)
                return false;
        }
    }

    bw_flush(&bw);
    write_eoi(&bw);

    *out_size = bw.pos;
    return !bw.overflow;
}
